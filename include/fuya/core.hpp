#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <memory_resource>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>
#include <condition_variable>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>

namespace fuya {

// Requested bytes on the CPU. Device memory, pool capacity and OS commit
// are separate quantities. A snapshot is exact at quiescence, approximate
// while other threads allocate. No logging or allocation in these hooks.
struct MemoryTotals {
    std::uint64_t live{}, peak{}, traffic{}, allocations{}, frees{}, failures{};
};
class MemoryLedger {
    using Counter=std::atomic<std::uint64_t>;
    Counter live_{},peak_{},traffic_{},allocations_{},frees_{},failures_{};
    static constexpr auto order=std::memory_order_relaxed;
    void grow(std::size_t n) noexcept {
        traffic_.fetch_add(n,order);
        auto now=live_.fetch_add(n,order)+n,top=peak_.load(order);
        while(now>top&&!peak_.compare_exchange_weak(top,now,order)){}
    }
public:
    void acquire(std::size_t bytes) noexcept { allocations_.fetch_add(1,order);grow(bytes); }
    void release(std::size_t bytes) noexcept { live_.fetch_sub(bytes,order);frees_.fetch_add(1,order); }
    // A failed realloc leaves ownership and the previous size unchanged.
    void resize(std::size_t oldSize,std::size_t newSize) noexcept {
        if(oldSize==newSize)return;
        if(!oldSize)acquire(newSize);
        else if(!newSize)release(oldSize);
        else if(newSize>oldSize)grow(newSize-oldSize);
        else live_.fetch_sub(oldSize-newSize,order);
    }
    void fail() noexcept { failures_.fetch_add(1,order); }
    MemoryTotals snapshot() const noexcept {
        return {live_.load(order),peak_.load(order),traffic_.load(order),
                allocations_.load(order),frees_.load(order),failures_.load(order)};
    }
};

// Use one ledger per pool. Resource and upstream outlive the containers.
// Attribution follows the original owner even on a different release thread.
class TrackedResource final : public std::pmr::memory_resource {
    MemoryLedger& owner_;
    std::pmr::memory_resource* upstream_;
    void* do_allocate(std::size_t n,std::size_t alignment) override {
        try{
            void* p=upstream_->allocate(n,alignment);
            owner_.acquire(n);
            return p;
        }catch(...){owner_.fail();throw;}
    }
    void do_deallocate(void* p,std::size_t n,std::size_t alignment) override {
        upstream_->deallocate(p,n,alignment);
        owner_.release(n);
    }
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
        return this==&other;
    }
public:
    explicit TrackedResource(MemoryLedger& owner,
            std::pmr::memory_resource* upstream=std::pmr::get_default_resource()) :
        owner_(owner),upstream_(upstream){
        if(!upstream)throw std::invalid_argument("Null memory resource");
    }
};

enum class MemoryTag : unsigned { General, Scene, Game, Physics, Script, Streaming, Graphics, Telemetry, Count };
inline constinit std::array<MemoryLedger,static_cast<unsigned>(MemoryTag::Count)> memoryByTag{};
class MemoryScope {
    inline static thread_local MemoryTag active_=MemoryTag::General;
    MemoryTag previous_;
public:
    static MemoryTag current() noexcept { return active_; }
    static MemoryLedger& ledger(MemoryTag tag) noexcept {
        const auto i=static_cast<unsigned>(tag);
        return memoryByTag[i<memoryByTag.size()?i:0];
    }
    explicit MemoryScope(MemoryTag tag) noexcept : previous_(active_){active_=tag;}
    ~MemoryScope(){active_=previous_;}
    MemoryScope(const MemoryScope&)=delete;
    MemoryScope& operator=(const MemoryScope&)=delete;
};

// Render work is latency-sensitive. Background requests are speculative and
// may opt out under back pressure. Tasks within a priority are started FIFO
// by the queue; completion order across workers is deliberately unspecified.
enum class TaskPriority : std::size_t { Render, Normal, Background };

struct TaskStats {
    std::size_t workers{}, capacity{}, queued{}, running{}, peakQueued{};
    std::uint64_t submitted{}, completed{}, inlined{}, failed{}, rejected{};
    std::array<std::uint64_t, 3> byPriority{};
    // helpers counts admitted jobs until completion, including dispatch.
    std::size_t helperLimit{}, helpers{}, peakHelpers{};
    std::uint64_t assists{}, assistDenied{}, assistYields{}, assistedLocally{};
};

// Reusable rendezvous for a finite series of parallel phases. The producer
// owns its phase data. Stop interrupts sleeping helpers, but cannot withdraw
// a callback already in progress. Always join entered callbacks before reuse.
class AssistGroup {
    static constexpr unsigned closed=1u<<31;
    std::atomic<unsigned> phase_{};
public:
    unsigned phase()const noexcept{return phase_.load(std::memory_order_acquire);}
    static constexpr bool stopped(unsigned value)noexcept{return (value&closed)!=0;}
    bool stopped()const noexcept{return stopped(phase());}
    void wait(unsigned seen)const noexcept{
        if(!stopped(seen))phase_.wait(seen,std::memory_order_acquire);
    }
    bool advance()noexcept{
        auto current=phase();
        if(stopped(current))return false;
        // A concurrent stop wins. A phase is never republished after stop.
        if(!phase_.compare_exchange_strong(current,current+1,std::memory_order_release,
                                          std::memory_order_relaxed))return false;
        phase_.notify_all();
        return !stopped(current+1);
    }
    bool stop()noexcept{
        if(stopped(phase_.fetch_or(closed,std::memory_order_acq_rel)))return false;
        phase_.notify_all();
        return true;
    }
};

// Portable CPU-only scheduler. No graphics context or thread-affine API is
// propagated to a worker. Transfer ownership of inputs or join before reuse.
class TaskPool {
    using Job = std::function<void()>;
    struct AssistJob {
        Job job;
        std::shared_ptr<AssistGroup> group;
    };
    std::array<std::deque<Job>, 3> queues_;
    std::deque<AssistJob> helpers_;
    // Protected by mutex_. The worker retains a strong reference until
    // deregistration so a group can never be destroyed inside the lock.
    std::vector<AssistGroup*> parked_;
    std::vector<std::thread> threads_;
    mutable std::mutex mutex_;
    std::condition_variable ready_, idle_;
    TaskStats stats_;
    std::size_t renderRun_{}, foregroundRun_{};
    bool closed_{};
    inline static thread_local TaskPool* current_{};
    inline static thread_local bool inRange_{};
    struct RangeScope {
        bool previous{inRange_};
        RangeScope(){inRange_=true;}
        ~RangeScope(){inRange_=previous;}
    };

    void withdrawLocked(){
        auto interrupt=[this](AssistGroup* group){
            if(group&&group->stop())++stats_.assistYields;
        };
        for(auto* group:parked_)interrupt(group);
        for(auto& task:helpers_)interrupt(task.group.get());
    }
    bool availableLocked(bool resident)const{
        // A grant consumes an idle worker, not a place behind unrelated jobs.
        // Keep one lane available for rendering/import if helpers can park.
        const auto reserve=std::size_t(resident&&stats_.workers>1);
        return stats_.helpers<stats_.helperLimit&&stats_.queued==helpers_.size()&&
               stats_.running+stats_.queued+reserve<stats_.workers;
    }

    Job takeLocked() {
        // Reserve service for waiting lower priorities even during a long
        // render backlog. These counters are scoped to the whole pool.
        const bool serveBackground = !queues_[2].empty() && foregroundRun_ >= 16;
        const bool serveNormal = !queues_[1].empty() && renderRun_ >= 8;
        const std::size_t slot = serveBackground ? 2 : serveNormal ? 1 :
            !queues_[0].empty() ? 0 : !queues_[1].empty() ? 1 : 2;
        renderRun_ = slot == 0 && !queues_[1].empty() ? renderRun_ + 1 : 0;
        foregroundRun_ = slot != 2 && !queues_[2].empty() ? foregroundRun_ + 1 : 0;
        Job job = std::move(queues_[slot].front());
        queues_[slot].pop_front();
        --stats_.queued;
        ++stats_.running;
        return job;
    }

    void run(Job job, std::size_t helper = (std::numeric_limits<std::size_t>::max)()) {
        auto* previous = current_;
        current_ = this;
        job(); // packaged_task forwards user exceptions to its future
        job = {}; // allow captured owners to release outside the queue lock
        current_ = previous;
        std::lock_guard lock(mutex_);
        if(helper<parked_.size()){
            parked_[helper]=nullptr;
            --stats_.helpers;
        }
        ++stats_.completed;
        --stats_.running;
        if (!stats_.running && !stats_.queued) idle_.notify_all();
    }

    void worker(std::size_t id) {
        for (;;) {
            std::unique_lock lock(mutex_);
            ready_.wait(lock, [this]{ return closed_ || stats_.queued; });
            if (!stats_.queued) return;
            // Accepted helpers were granted real idle slots. Run them
            // before later arrivals. While clients queue, further grants
            // are disabled, bounding overtakes by the worker count.
            if(!helpers_.empty()){
                auto item=std::move(helpers_.front());
                helpers_.pop_front();
                parked_[id]=item.group.get();
                --stats_.queued;
                ++stats_.running;
                lock.unlock();
                run(std::move(item.job),id);
                continue;
            }
            Job job = takeLocked();
            lock.unlock();
            run(std::move(job));
        }
    }

    template<class F>
    using Result = std::invoke_result_t<std::decay_t<F>&>;

    template<class F>
    auto dispatch(F&& fn, TaskPriority priority, bool allowInline,
                  bool helper=false, std::shared_ptr<AssistGroup> group={})
        -> std::optional<std::future<Result<F>>> {
        const auto slot = static_cast<std::size_t>(priority);
        if (slot >= queues_.size()) throw std::invalid_argument("Invalid task priority");
        auto task = std::make_shared<std::packaged_task<Result<F>()>>(
            [this, ownerTag=MemoryScope::current(), held=std::optional<std::decay_t<F>>(std::in_place,std::forward<F>(fn))]() mutable -> Result<F> {
                MemoryScope context(ownerTag);
                // Some standard libraries keep packaged_task's callable alive
                // in the future's shared state. Drop its captures before the
                // ready notification, on both normal and exceptional return.
                struct Release {
                    std::optional<std::decay_t<F>>& owner;
                    ~Release(){owner.reset();}
                } release{held};
                try {
                    return std::invoke(*held);
                } catch (...) {
                    std::lock_guard lock(mutex_);
                    ++stats_.failed;
                    throw;
                }
            });
        auto result = task->get_future();
        Job job = [task = std::move(task)]{ (*task)(); };
        std::unique_lock lock(mutex_);
        // An executing task must not enqueue work behind itself then block
        // waiting for it. This includes a chain through another pool.
        // The initiating lane is also part of the join. Required child
        // work must run inline in case every helper is waiting for it.
        // Independent speculative children can still use an idle slot,
        // but must never wait in the queue behind a member of this range.
        if(inRange_&&!current_&&!allowInline)helper=true;
        const bool immediate = current_ || (inRange_&&allowInline) ||
                               !stats_.workers || stats_.queued >= stats_.capacity;
        if(helper&&(closed_||immediate||!availableLocked(bool(group))||(group&&group->stopped()))){
            ++stats_.assistDenied;
            return std::nullopt;
        }
        if (closed_ || (immediate && !allowInline)) {
            ++stats_.rejected;
            if (allowInline) throw std::logic_error("Task pool closed");
            return std::nullopt;
        }
        if(helper){
            // Allocate before moving captured state: an allocation failure
            // must not destroy arbitrary captures while holding mutex_.
            helpers_.emplace_back();
            helpers_.back()={std::move(job),std::move(group)};
            ++stats_.assists;
            ++stats_.helpers;
            stats_.peakHelpers=(std::max)(stats_.helpers,stats_.peakHelpers);
        }else{
            if(!immediate)queues_[slot].push_back(std::move(job));
            if(stats_.helpers&&stats_.running+stats_.queued>=stats_.workers)withdrawLocked();
        }
        ++stats_.byPriority[slot];
        ++stats_.submitted;
        if (immediate) {
            ++stats_.running;
            ++stats_.inlined;
            lock.unlock();
            run(std::move(job));
        } else {
            ++stats_.queued;
            stats_.peakQueued = (std::max)(stats_.peakQueued, stats_.queued);
            lock.unlock();
            ready_.notify_one();
        }
        return result;
    }

public:
    static std::size_t defaultWorkers() noexcept {
        const auto n = std::thread::hardware_concurrency();
        return (std::min)(6u, n > 2 ? n - 2 : n > 1 ? 1u : 0u);
    }

    explicit TaskPool(std::size_t workers = defaultWorkers(), std::size_t capacity = 256) {
        if (!capacity) throw std::invalid_argument("Empty task queue");
        stats_.capacity = capacity;
        parked_.resize(workers);
        threads_.reserve(workers);
        for (std::size_t i = 0; i < workers; ++i) {
            try {
                threads_.emplace_back([this,i]{ worker(i); });
            } catch (const std::system_error&) {
                // Keep any workers already started. A pool with none can
                // still execute required submissions on the calling thread.
                break;
            } catch (...) {
                close();
                for (auto& thread : threads_) thread.join();
                throw;
            }
        }
        stats_.helperLimit = stats_.workers = threads_.size();
    }
    TaskPool(const TaskPool&) = delete;
    TaskPool& operator=(const TaskPool&) = delete;

    // The owning thread closes and drains before releasing worker state.
    // Do not destroy the pool from a callback running on that same pool.
    ~TaskPool() {
        close();
        for (auto& thread : threads_) thread.join();
    }

    std::size_t workerCount() const noexcept { return stats_.workers; }
    TaskStats stats() const {
        std::lock_guard lock(mutex_);
        return stats_;
    }

    template<class F>
    auto submit(F&& fn, TaskPriority priority = TaskPriority::Normal) -> std::future<Result<F>> {
        return std::move(*dispatch(std::forward<F>(fn), priority, true));
    }

    // A refused submission never runs the callable, including on the caller.
    // As for submit(), ownership of an rvalue callable may be consumed.
    template<class F>
    auto trySubmit(F&& fn, TaskPriority priority = TaskPriority::Background)
        -> std::optional<std::future<Result<F>>> {
        return dispatch(std::forward<F>(fn), priority, false);
    }

    // Atomic admission for short, parallel work. A refusal never invokes
    // the callable. Pass a group only when the callback cooperatively parks
    // between phases and exits after a stop notification.
    template<class F>
    auto tryAssist(F&& fn,TaskPriority priority=TaskPriority::Render,
                   std::shared_ptr<AssistGroup> group={})
        -> std::optional<std::future<Result<F>>> {
        return dispatch(std::forward<F>(fn),priority,false,true,std::move(group));
    }
    // Applies to future grants. Existing tasks finish their current
    // callback. Mandatory work always remains available.
    void setHelperLimit(std::size_t limit){
        std::lock_guard lock(mutex_);
        stats_.helperLimit=(std::min)(limit,stats_.workers);
        if(stats_.helperLimit<stats_.helpers)withdrawLocked();
    }

    // fn(first, last) may run concurrently on disjoint half-open chunks.
    // Launch at most one helper per worker; the caller handles a share. Join
    // even on failure so a borrowed input is always safe to reuse on return.
    template<class F>
    void parallelFor(std::size_t count, std::size_t grain, F&& fn,
                     TaskPriority priority = TaskPriority::Render) {
        if (!grain) throw std::invalid_argument("Zero task grain");
        if (!count) return;
        const std::size_t chunks = 1 + (count - 1) / grain;
        std::size_t helpers = 0;
        {
            std::lock_guard lock(mutex_);
            if (closed_) throw std::logic_error("Task pool closed");
            const auto desired=(std::min)(chunks-1,stats_.workers);
            if(!current_&&!inRange_&&availableLocked(false))
                helpers=(std::min)({desired,stats_.workers-stats_.running-stats_.queued,
                                    stats_.helperLimit-stats_.helpers});
            stats_.assistedLocally+=desired-helpers;
        }
        const auto lanes = helpers + 1;
        auto process = [&](std::size_t lane) {
            RangeScope scope;
            for (auto chunk = lane; chunk < chunks;) {
                const auto begin = chunk * grain;
                std::invoke(fn, begin, begin + (std::min)(grain, count - begin));
                if (chunks - chunk <= lanes) break;
                chunk += lanes;
            }
        };
        std::vector<std::future<void>> pending;
        pending.reserve(helpers);
        std::exception_ptr error;
        try {
            for (std::size_t i = 1; i < lanes; ++i){
                // A competing producer may have occupied an idle worker
                // since planning. Complete the same lane on this thread.
                auto task=tryAssist([&,i]{ process(i); },priority);
                if(task)pending.push_back(std::move(*task));
                else{
                    {std::lock_guard lock(mutex_);++stats_.assistedLocally;}
                    process(i);
                }
            }
            process(0);
        } catch (...) {
            error = std::current_exception();
        }
        for (auto& task : pending) {
            try { task.get(); }
            catch (...) { if (!error) error = std::current_exception(); }
        }
        if (error) std::rethrow_exception(error);
    }

    // Dynamic, unordered ownership for independent chunks (e.g. visibility).
    // Keep parallelFor's fixed lanes for order-sensitive clients. Workers
    // which have not started by the time the owner finishes need not wake up
    // before the caller can reuse the range. They retain only a closed gate.
    template<class F>
    void parallelForShared(std::size_t count, std::size_t grain, F&& fn,
                           TaskPriority priority = TaskPriority::Render) {
        if(!grain)throw std::invalid_argument("Zero task grain");
        if(!count)return;
        const std::size_t chunks=1+(count-1)/grain;
        constexpr std::uint64_t sealed=std::uint64_t{1}<<63;
        std::size_t helpers=0;
        {
            std::lock_guard lock(mutex_);
            if(closed_)throw std::logic_error("Task pool closed");
            // Amortize dispatch over at least four chunks per lane.
            if(!current_&&!inRange_&&availableLocked(false))
                helpers=(std::min)({(chunks-1)/4,std::size_t{63},
                    stats_.workers-stats_.running-stats_.queued,stats_.helperLimit-stats_.helpers});
        }
        if(!helpers){
            RangeScope scope;
            for(std::size_t lo=0;lo<count;){
                const auto hi=lo+(std::min)(count-lo,grain);
                std::invoke(fn,lo,hi);
                lo=hi;
            }
            return;
        }
        struct Work {
            std::atomic<std::size_t> next{};
            std::atomic<std::uint64_t> gate{};
        };
        auto state=std::make_shared<Work>();
        auto consume=[state,grain,count,chunks,work=std::addressof(fn)]{
            RangeScope scope;
            auto& cursor=state->next;
            auto i=cursor.load(std::memory_order_relaxed);
            while(i<chunks){
                if(!cursor.compare_exchange_weak(i,i+1,std::memory_order_relaxed))continue;
                const auto lo=i*grain;
                std::invoke(*work,lo,lo+(std::min)(count-lo,grain));
                i=cursor.load(std::memory_order_relaxed);
            }
        };
        std::vector<std::future<void>> running;
        running.reserve(helpers);
        std::exception_ptr error;
        try {
            for(std::size_t i=0;i<helpers;++i){
                if(state->next.load(std::memory_order_relaxed)>=chunks)break;
                const auto bit=std::uint64_t{1}<<i;
                auto task=tryAssist([state,consume,bit]{
                    if(!(state->gate.fetch_or(bit,std::memory_order_acq_rel)&sealed))consume();
                },priority);
                if(!task)break;
                running.emplace_back(std::move(*task));
            }
            consume();
        }catch(...){error=std::current_exception();}
        // Atomic order guarantees that each worker either sees 'sealed'
        // before dereferencing fn or is joined here, including on failure.
        const auto started=state->gate.fetch_or(sealed,std::memory_order_acq_rel);
        for(std::size_t i=0;i<running.size();++i)if(started&(std::uint64_t{1}<<i)){
            try{running[i].get();}
            catch(...){if(!error)error=std::current_exception();}
        }
        if(error)std::rethrow_exception(error);
    }

    void close() {
        std::lock_guard lock(mutex_);
        closed_ = true;
        withdrawLocked();
        ready_.notify_all();
    }

    void waitIdle() {
        if (current_||inRange_) throw std::logic_error("Cannot drain a pool from a task");
        std::unique_lock lock(mutex_);
        idle_.wait(lock, [this]{ return !stats_.queued && !stats_.running; });
    }
};

// A small, allocation-free dependency graph. A resource bit names one
// version, with exactly one writer (or one external input). Reads select
// live producers by walking backwards from the requested outputs. This
// makes pass removal safe even when some render features are disabled.
template<class Pass, std::size_t Capacity = 16>
class PassGraph {
public:
    using Mask = std::uint64_t;
    struct Node { Pass pass; Mask reads, writes; };
    struct Plan {
        std::array<Pass,Capacity> order{};
        std::size_t count{};
        std::span<const Pass> passes() const { return {order.data(),count}; }
    };
    void add(Pass pass, Mask reads, Mask writes) {
        if (!writes || (writes & produced_)) throw std::invalid_argument("Missing or duplicate graph output");
        if (size_ == Capacity) throw std::length_error("Too many passes");
        nodes_[size_++] = {pass,reads,writes};
        produced_ |= writes;
    }
    Plan compile(Mask outputs, Mask external = 0) const {
        if (external & produced_) throw std::invalid_argument("External graph input has a writer");
        Mask need = outputs;
        for (;;) {
            const auto previous = need;
            for (auto i=size_; i; --i) {
                const auto& node=nodes_[i-1];
                if (node.writes & need) need |= node.reads;
            }
            if (need == previous) break;
        }
        if (need & ~(external | produced_)) throw std::invalid_argument("Missing graph input");
        Mask ready = external;
        Plan result;
        while (need & ~ready) {
            const auto previous = ready;
            for (std::size_t i=0;i<size_;++i) {
                const auto& node=nodes_[i];
                if (!(node.writes & need & ~ready) || (node.reads & ~ready)) continue;
                result.order[result.count++] = node.pass;
                ready |= node.writes;
            }
            if (previous == ready) throw std::logic_error("Cycle in pass graph");
        }
        return result;
    }
private:
    std::array<Node,Capacity> nodes_{};
    std::size_t size_{};
    Mask produced_{};
};

inline TaskPool& taskPool() {
    static TaskPool shared;
    return shared;
}

struct Vec2 {
    float x = 0, y = 0;

    constexpr Vec2 operator+(Vec2 b) const { return {x + b.x, y + b.y}; }
    constexpr Vec2 operator-(Vec2 b) const { return {x - b.x, y - b.y}; }
    constexpr Vec2 operator-() const { return {-x, -y}; }
    constexpr Vec2 operator*(float s) const { return {x * s, y * s}; }
    constexpr Vec2 operator/(float s) const { return {x / s, y / s}; }
    constexpr Vec2& operator+=(Vec2 b) { return *this = *this + b; }
    constexpr Vec2& operator-=(Vec2 b) { return *this = *this - b; }
    constexpr Vec2& operator*=(float s) { return *this = *this * s; }
};

constexpr Vec2 operator*(float s, Vec2 v) { return v * s; }
inline float length(Vec2 v) { return std::hypot(v.x, v.y); }
inline Vec2 lerp(Vec2 a, Vec2 b, float alpha) {
    return {std::lerp(a.x, b.x, alpha), std::lerp(a.y, b.y, alpha)};
}

// The renderer and pointer hit tests share the same letterbox transform.
struct Viewport {
    float scale = 1, dx = 0, dy = 0;
    float width = 0, height = 0;

    static Viewport fit(int pixelWidth, int pixelHeight, float logicalWidth, float logicalHeight) {
        if (pixelWidth <= 0 || pixelHeight <= 0 || !(logicalWidth > 0) || !(logicalHeight > 0))
            return {};
        // Derive the inset from the aspect ratio before rounding the scale.
        // Otherwise a fused multiply-add can move the first input pixel outside.
        const double w = pixelWidth, h = pixelHeight, lw = logicalWidth, lh = logicalHeight;
        if (!std::isfinite(lw) || !std::isfinite(lh)) return {};
        const double gap = w * lh - h * lw;
        const double ratio = gap > 0 ? h / lh : w / lw;
        if (ratio > (std::numeric_limits<float>::max)()) return {};
        const float s = static_cast<float>(ratio);
        if (!(s > 0)) return {};
        return {s, gap > 0 ? static_cast<float>(0.5 * gap / lh) : 0.f,
                gap < 0 ? static_cast<float>(-0.5 * gap / lw) : 0.f, logicalWidth, logicalHeight};
    }

    Vec2 toWorld(Vec2 pixelPoint) const { return (pixelPoint - Vec2{dx, dy}) / scale; }
    Vec2 toPixel(Vec2 logical) const { return logical * scale + Vec2{dx, dy}; }
    bool contains(Vec2 logical) const {
        return logical.x >= 0 && logical.x < width && logical.y >= 0 && logical.y < height;
    }
};

// Durations in milliseconds. Only strictly positive, finite frame intervals
// are samples. A gap in the GPU query stream must not lower a percentile.
struct FrameTimeStats {
    std::size_t count{}, invalid{}, overBudget{}, hitches{};
    double mean{}, p50{}, p95{}, p99{}, peak{};
    std::size_t bursts{}, longest{};
    double lowFps{};
};

// Sort a writable copy in place. The caller controls storage and can reuse a
// fixed array per viewport. Quantiles use the nearest-rank definition.
inline FrameTimeStats summarizeFrames(std::span<double> scratch, double budgetMs = 1000. / 60.,
                                  double hitchMs = 50.) {
    if (!(budgetMs > 0) || !std::isfinite(budgetMs) ||
        !(hitchMs > 0) || !std::isfinite(hitchMs))
        throw std::invalid_argument("Invalid frame timing thresholds");

    FrameTimeStats stats;
    std::size_t streak{};
    for (double ms : scratch) {
        if (!(ms > 0) || !std::isfinite(ms)) {
            ++stats.invalid;
            streak=0;
            continue;
        }
        scratch[stats.count++] = ms;
        stats.mean += (ms - stats.mean) / static_cast<double>(stats.count);
        stats.overBudget += ms > budgetMs;
        streak=ms>budgetMs?streak+1:0;
        stats.bursts+=streak==2;
        stats.longest=std::max(stats.longest,streak);
        stats.hitches += ms >= hitchMs;
    }
    if (!stats.count) return stats;
    auto valid = scratch.first(stats.count);
    std::sort(valid.begin(), valid.end());
    auto nearest = [&](std::size_t p) {
        const auto rank = stats.count / 100 * p + (stats.count % 100 * p + 99) / 100;
        return valid[rank - 1];
    };
    stats.p50 = nearest(50);
    stats.p95 = nearest(95);
    stats.p99 = nearest(99);
    stats.peak = valid.back();
    // Average frame durations in the slowest ceil(N/100) samples.
    const auto n=1+(stats.count-1)/100;
    double tail=0.;
    std::size_t i=0;
    for(double ms:valid.last(n))tail+=(ms-tail)/static_cast<double>(++i);
    stats.lowFps=1000./tail;
    return stats;
}

// A bounded deduplication window for asynchronous results from one device.
// Frame serials start at 1 and may arrive out of order. Reset on device change.
template<std::size_t Capacity>
class FrameSerials {
    static_assert(Capacity > 0);
    std::array<std::uint64_t, Capacity> seen_{};
    std::uint64_t newest_{};
public:
    bool accept(std::uint64_t frame) noexcept {
        if (!frame || (frame < newest_ && newest_ - frame >= Capacity)) return false;
        auto& slot = seen_[frame % Capacity];
        if (slot == frame) return false;
        slot = frame;
        newest_ = (std::max)(frame, newest_);
        return true;
    }
    void reset() noexcept { newest_ = 0; seen_.fill(0); }
};

class FixedClock {
public:
    explicit FixedClock(double hz = 120, int maxSteps = 12) : hz_(hz), maxSteps_(maxSteps) {
        if (!(hz > 0) || maxSteps < 1 || 1 / hz > (std::numeric_limits<float>::max)() ||
            1 / hz < std::numeric_limits<float>::denorm_min())
            throw std::invalid_argument("Invalid fixed-step rate or catch-up limit");
    }

    template<class Update>
    int advance(double elapsedSeconds, Update&& update) {
        return advanceBudgeted(elapsedSeconds,update,[](int){return false;});
    }

    // One always repays a previous deferral before deferring again.
    // Two permits consecutive deferrals, with at most two admitted ticks
    // outstanding. Never defer the first step or change the elapsed-time cap.
    enum class Carry { One, Two };
    template<class Update,class Defer>
    int advanceBudgeted(double elapsedSeconds, Update&& update, Defer&& defer,
                        Carry carry = Carry::One) {
        if (!(elapsedSeconds > 0) || !std::isfinite(elapsedSeconds)) return 0;

        // Work in ticks so that interpolation and the catch-up budget are independent.
        const double ticks = remainder_ + elapsedSeconds * hz_;
        double whole = 0;
        if (std::isfinite(ticks)) {
            remainder_ = std::modf(ticks, &whole);
            // A sequence of fractional frames can end just below a whole tick.
            if (1 - remainder_ < 1e-10) {
                ++whole;
                remainder_ = 0;
            }
            if (whole > maxSteps_) {
                dropped_ += (whole - maxSteps_) / hz_;
                whole = maxSteps_;
            }
        } else {
            // Finite seconds whose tick count exceeds the range of a double.
            dropped_ += elapsedSeconds - maxSteps_ / hz_;
            whole = maxSteps_;
        }

        // Ticks are interchangeable until update consumes them in order.
        // Charge only new time against the drop cap. At saturation reserve
        // space in the backlog for any work that won't fit in this frame.
        const int incoming = static_cast<int>(whole);
        const int backlog = pending_;
        const int extra = (std::min)(backlog, maxSteps_ - incoming);
        const int count = incoming + extra;
        pending_ -= extra;
        const int capacity = carry == Carry::Two ? 2 : (backlog ? 0 : 1);
        for (int i = 0; i < count; ++i) {
            const int left = count - i;
            if (i > 0 && left <= capacity - pending_ && defer(i)) {
                pending_ += left;
                return i;
            }
            update(static_cast<float>(1 / hz_));
        }
        return count;
    }

    float alpha() const {
        return (std::min)(static_cast<float>(remainder_), std::nextafter(1.0f, 0.0f));
    }
    double dropped() const { return dropped_; }
    int pending() const { return pending_; }
    void reset() { remainder_ = dropped_ = 0; pending_ = 0; }

private:
    double hz_;
    int maxSteps_;
    double remainder_ = 0;
    double dropped_ = 0;
    int pending_ = 0;
};

// State belongs to the instance, never to its serialized definition. The
// caller supplies the adapter and decides when a simulation step commits.
enum class LifecycleEvent { Attach, Enable, Start, Disable, Destroy };
class Lifecycle {
    bool attached_{},enabled_{},started_{},retired_{};
public:
    bool enabled() const noexcept {return enabled_;}
    bool started() const noexcept {return started_;}
    bool retired() const noexcept {return retired_;}

    template<class Dispatch>
    bool sync(bool requested,Dispatch&& emit){
        if(retired_)return false;
        if(!requested){
            if(!enabled_)return true;
            enabled_=false;
            return emit(LifecycleEvent::Disable);
        }
        if(!attached_){
            attached_=true;
            if(!emit(LifecycleEvent::Attach))return false;
        }
        if(!enabled_){
            enabled_=true;
            if(!emit(LifecycleEvent::Enable))return false;
        }
        if(!started_){
            started_=true;
            if(!emit(LifecycleEvent::Start))return false;
        }
        return true;
    }
    template<class Dispatch>
    bool retire(Dispatch&& emit){
        if(retired_)return true;
        retired_=true;
        const bool disable=enabled_;
        enabled_=false;
        bool ok=true;
        std::exception_ptr failure;
        auto cleanup=[&](LifecycleEvent e){
            try{if(!emit(e))ok=false;}
            catch(...){if(!failure)failure=std::current_exception();}
        };
        // Keep exactly-once teardown even when a native hook throws.
        if(disable)cleanup(LifecycleEvent::Disable);
        if(attached_)cleanup(LifecycleEvent::Destroy);
        if(failure)std::rethrow_exception(failure);
        return ok;
    }
};

enum class Key { Left, Right, Up, Down, Action, Primary, Secondary, Count };

struct Edge {
    Key key;
    bool down;
    Vec2 pos;
};

// Single-threaded. Poll held state at any time, consume edges once per simulation tick.
class Input {
public:
    void push(Key key, bool down, Vec2 pos = {}) {
        const auto i = static_cast<std::size_t>(key);
        if (i >= held_.size() || held_[i] == down) return;
        // Keep recent transitions if a stalled simulation falls behind the event pump.
        if (edges_.size() == 256) edges_.pop_front();
        edges_.push_back({key, down, pos});
        held_[i] = down;
    }

    bool held(Key key) const {
        const auto i = static_cast<std::size_t>(key);
        return i < held_.size() && held_[i];
    }

    std::vector<Edge> consume() {
        std::vector<Edge> result(edges_.begin(), edges_.end());
        edges_.clear();
        return result;
    }

    void clear() {
        held_.fill(false);
        edges_.clear();
    }

private:
    std::array<bool, static_cast<std::size_t>(Key::Count)> held_{};
    std::deque<Edge> edges_;
};

// First contact on the segment [start, end]. For two disks, pass their summed radius.
inline std::optional<float> sweepCircle(Vec2 start, Vec2 end, Vec2 center, float radius) {
    if (!(radius >= 0) || !std::isfinite(radius)) return std::nullopt;
    const double x = static_cast<double>(start.x) - center.x;
    const double y = static_cast<double>(start.y) - center.y;
    const double vx = static_cast<double>(end.x) - start.x;
    const double vy = static_cast<double>(end.y) - start.y;
    const double r2 = static_cast<double>(radius) * radius;
    const double c = x * x + y * y - r2;
    if (c <= 0) return 0.0f;
    const double approach = -(x * vx + y * vy);
    if (!(approach > 0)) return std::nullopt;
    const double cross = x * vy - y * vx;
    const double discriminant = (vx * vx + vy * vy) * r2 - cross * cross;
    if (discriminant < 0) return std::nullopt;
    // Rationalized smaller root avoids subtracting similar values near contact.
    const double t = c / (approach + std::sqrt(discriminant));
    if (!(t >= 0 && t <= 1)) return std::nullopt;
    return static_cast<float>(t);
}

} // namespace fuya
