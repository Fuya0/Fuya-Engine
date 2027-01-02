#include "fuya/core.hpp"

#include <cmath>
#include <chrono>
#include <string_view>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace fuya;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool near(double a, double b) {
    return std::abs(a - b) < 1e-6;
}

void testPassGraph() {
    enum class Pass { Output, Surface, Shadow, Diagnostic, Other };
    PassGraph<Pass,4> graph;
    // Deliberately insert the consumer before both producers.
    graph.add(Pass::Output,4,8);
    graph.add(Pass::Surface,1|2,4);
    graph.add(Pass::Diagnostic,32,16);
    graph.add(Pass::Shadow,1,2);
    auto plan=graph.compile(8,1);
    check(plan.count==3 && plan.order[0]==Pass::Shadow && plan.order[1]==Pass::Surface &&
          plan.order[2]==Pass::Output, "stable dependency order, unused diagnostic culled");
    check(graph.compile(1,1).passes().empty(), "external output");
    auto rejects=[](auto&& action){
        try {action();} catch(const std::logic_error&){return true;}
        return false;
    };
    check(rejects([&]{graph.compile(16,1);}),"missing input");
    check(rejects([&]{graph.compile(8,3);}),"multiple input owners");
    check(rejects([&]{graph.add(Pass::Other,4,8);}),"duplicate writer");
    check(rejects([&]{graph.add(Pass::Other,4,64);}),"bounded graph");
    PassGraph<Pass> loop;
    loop.add(Pass::Surface,2,1);
    loop.add(Pass::Shadow,1,2);
    check(rejects([&]{loop.compile(1);}), "cyclic schedule");
}

void testViewport() {
    Vec2 v{3, 4};
    check(near(length(v), 5), "vector length");
    v += {1, 2};
    v -= {2, 3};
    v *= 2;
    check(v.x == 4 && v.y == 6, "vector updates");
    check(near(length(lerp({}, v, 0.5f) - v / 2), 0), "interpolation");

    const auto wide = Viewport::fit(1920, 1080, 800, 600);
    check(near(wide.scale, 1.8) && wide.dx == 240 && wide.dy == 0, "wide aspect");
    check(!wide.contains(wide.toWorld({239, 540})), "left bar");
    check(wide.contains(wide.toWorld({240, 0})), "top left corner");
    check(!wide.contains(wide.toWorld({1680, 540})), "right bar");

    // A rounded float scale must not move the top or left input boundary.
    const auto fractional = Viewport::fit(800, 504, 800, 600);
    check(fractional.dx == 64 && fractional.dy == 0 &&
          fractional.contains(fractional.toWorld({64, 0})), "fractional height fit");
    const auto rotated = Viewport::fit(504, 800, 600, 800);
    check(rotated.dx == 0 && rotated.dy == 64 &&
          rotated.contains(rotated.toWorld({0, 64})), "fractional width fit");
    check(!Viewport::fit(800, 600, std::numeric_limits<float>::infinity(), 600).contains({}),
          "reject infinite canvas");
    const auto tall = Viewport::fit(800, 900, 800, 600);
    check(tall.dx == 0 && tall.dy == 150, "tall aspect");
    check(!tall.contains(tall.toWorld({400, 750})), "bottom bar");
    const Vec2 point{12.5f, 250.25f};
    const auto resized = Viewport::fit(991, 515, 800, 600);
    check(length(resized.toWorld(resized.toPixel(point)) - point) < 1e-4f, "round trip");

    for (const auto invalid : {Viewport::fit(0, 0, 800, 600), Viewport::fit(800, 600, 0, 600)}) {
        check(!invalid.contains({}) && std::isfinite(invalid.toWorld(point).x), "zero size");
    }
}

void testMemoryAccounting() {
    MemoryLedger account;
    TrackedResource pool(account);
    void* block = pool.allocate(123, 64);
    auto s = account.snapshot();
    check(reinterpret_cast<std::uintptr_t>(block) % 64 == 0 &&
          s.live == 123 && s.peak == 123 && s.allocations == 1, "aligned allocation counted once");
    TaskPool workers(2);
    {
        MemoryScope stream(MemoryTag::Streaming);
        auto release = workers.submit([&] {
            auto owner = MemoryScope::current();
            MemoryScope draw(MemoryTag::Graphics);
            pool.deallocate(block, 123, 64);
            return owner;
        });
        check(release.get() == MemoryTag::Streaming &&
              MemoryScope::current() == MemoryTag::Streaming, "cross-thread owner preserved");
    }
    check(workers.submit([] { return MemoryScope::current(); }).get() == MemoryTag::General,
          "allocation tag must not escape a worker task");
    s = account.snapshot();
    check(!s.live && s.peak == 123 && s.frees == 1, "cross-thread release charged to owner");
    TrackedResource failing(account, std::pmr::null_memory_resource());
    try {
        (void)failing.allocate(4096);
        check(false, "upstream failure propagated");
    } catch (const std::bad_alloc&) {}
    check(!account.snapshot().live && account.snapshot().failures == 1, "failed allocations are not live");
    workers.parallelFor(8192, 64, [&](std::size_t i, std::size_t end) {
      for (;i<end;++i) {
        auto n = i % 79 + 1;
        auto* p = pool.allocate(n);
        pool.deallocate(p,n);
      }
    });
    s = account.snapshot();
    check(!s.live && s.allocations==8193 && s.frees==8193 && s.traffic>8192,"concurrent balance");
    account.resize(0, 200);
    account.resize(200, 15);
    account.resize(15, 0);
    s=account.snapshot();
    check(!s.live && s.peak>=200 && s.allocations==8194 && s.frees==8194, "resize ownership");
}

void testTasks() {
    using Priority = TaskPriority;
    const auto caller = std::this_thread::get_id();
    try {
        TaskPool bad(0, 0);
        check(false, "zero queue accepted");
    } catch (const std::invalid_argument&) {}

    TaskPool serial(0);
    check(serial.submit([]{ return std::this_thread::get_id(); }).get() == caller,
          "zero-worker fallback");
    check(!serial.trySubmit([]{ throw std::runtime_error("speculative inline"); }),
          "speculative work refused without a worker");
    check(serial.stats().inlined == 1 && serial.stats().rejected == 1, "serial task counters");

    TaskPool one(1, 4);
    check(one.workerCount() == 1, "worker created");
    // Occupy the worker before checking order and queue saturation. No sleeps
    // or assumptions about the speed of the machine are needed.
    std::promise<void> started, release;
    auto gate = release.get_future().share();
    auto blocker = one.submit([gate, &started]{
        started.set_value();
        gate.wait();
    });
    started.get_future().get();
    std::vector<int> order;
    auto background = one.trySubmit([&]{ order.push_back(4); });
    auto normal = one.submit([&]{ order.push_back(3); });
    auto render1 = one.submit([&]{ order.push_back(1); }, Priority::Render);
    auto render2 = one.submit([&]{ order.push_back(2); }, Priority::Render);
    auto overflow = one.trySubmit([]{ return 42; });
    auto required = one.submit([]{ return std::this_thread::get_id(); });
    const auto peak = one.stats();
    release.set_value();
    blocker.get();
    check(background && !overflow && required.get() == caller, "queue pressure policy");
    normal.get(); render1.get(); render2.get(); background->get();
    one.waitIdle();
    check(order == std::vector<int>{1, 2, 3, 4}, "priority and FIFO");
    check(peak.queued == 4 && peak.peakQueued == peak.capacity && peak.rejected == 1 &&
          peak.inlined == 1 && peak.running == 1, "bounded queue counters");
    check(one.stats().byPriority == std::array<std::uint64_t, 3>{2, 3, 1}, "task class counters");

    auto nested = one.submit([&]{
        check(!one.trySubmit([]{}), "avoid nested speculative wait");
        try {
            one.waitIdle();
            check(false, "self drain accepted");
        } catch (const std::logic_error&) {}
        auto inner = one.submit([n = std::make_unique<int>(41)]{ return *n; });
        int result = inner.get();
        one.parallelFor(1, 1, [&](std::size_t, std::size_t){ ++result; });
        return result;
    });
    check(nested.get() == 42, "nested single-worker wait and move-only function");
    auto failure = one.submit([]{ throw std::runtime_error("task failure"); });
    bool caught = false;
    try { failure.get(); } catch (const std::runtime_error&) { caught = true; }
    auto result = one.submit([]{ return std::make_unique<int>(7); });
    check(caught && *result.get() == 7, "worker survives exception and moves result");
    one.waitIdle();
    const auto totals = one.stats();
    check(totals.failed == 1 && totals.submitted == totals.completed &&
          !totals.running && !totals.queued, "drain and exception counters");

    TaskPool pool(2, 8);
    check(pool.workerCount() == 2, "multiple workers");
    // Results may be retained for many frames. Completion releases inputs
    // even if a client has not consumed the value or exception yet.
    for(bool fail:{false,true}){
        auto input=std::make_shared<std::vector<unsigned char>>(1024*1024,static_cast<unsigned char>(7));
        std::weak_ptr<std::vector<unsigned char>> owner=input;
        auto future=pool.submit([asset=std::move(input),fail]{
            if(fail)throw std::runtime_error("asset import");
            return asset->at(0);
        });
        future.wait();
        pool.waitIdle();
        check(owner.expired(),"completed task pins input until future destruction");
        bool caughtFailure=false;
        try{check(future.get()==7,"retained result");}
        catch(const std::runtime_error&){caughtFailure=true;}
        check(caughtFailure==fail,"deferred exception lost");
    }
    std::array<std::thread::id, 3> lanes;
    pool.parallelFor(3, 1, [&](std::size_t i, std::size_t){ lanes[i] = std::this_thread::get_id(); });
    check(lanes[0] == caller && lanes[1] != caller && lanes[2] != caller, "caller shares the work");
    std::array<unsigned, 4099> values{};
    for (int pass = 0; pass < 64; ++pass) {
        pool.parallelFor(values.size(), 47, [&](std::size_t first, std::size_t last){
            check(first % 47 == 0 && last == (std::min)(values.size(), first + 47),
                  "fixed range boundaries");
            for (auto i = first; i < last; ++i) ++values[i];
        });
    }
    check(std::all_of(values.begin(), values.end(), [](unsigned n){ return n == 64; }),
          "parallel coverage and stable tail");
    bool called = false;
    pool.parallelFor(0, 1, [&](auto, auto){ called = true; });
    check(!called, "empty parallel range");
    try {
        pool.parallelFor(12, 0, [](auto, auto){});
        check(false, "zero grain accepted");
    } catch (const std::invalid_argument&) {}
    const auto limit = (std::numeric_limits<std::size_t>::max)();
    std::array<std::size_t, 2> ends{};
    pool.parallelFor(limit, limit / 2 + 1, [&](std::size_t begin, std::size_t end){
        ends[begin != 0] = end;
    });
    check(ends[0] == limit / 2 + 1 && ends[1] == limit, "oversized range does not overflow");
    pool.waitIdle();
    bool joined = false;
    caught = false;
    try {
        pool.parallelFor(3, 1, [&](std::size_t begin, std::size_t){
            if (begin == 1) throw std::range_error("render task failed");
            if (begin == 2) joined = true;
        });
    } catch (const std::range_error&) { caught = true; }
    check(caught && joined, "all helpers joined before range exception is rethrown");

    std::future<int> finalResult;
    {
        TaskPool closing(1);
        finalResult = closing.submit([]{ return 29; });
        closing.close();
        closing.close();
        check(!closing.trySubmit([]{}), "closed pool rejects prefetch");
        try {
            closing.submit([]{});
            check(false, "closed pool accepts work");
        } catch (const std::logic_error&) {}
    }
    check(finalResult.get() == 29, "pool destruction drains accepted tasks");
    // A helper may borrow a worker for several barriers. Once demand
    // reaches that worker, a parked helper must yield even without a
    // subsequent barrier. No pool lock may be held during a callback.
    {
        TaskPool limited(2);
        auto lease=std::make_shared<AssistGroup>();
        std::promise<void> helperStarted,keepBusy;
        auto busy=keepBusy.get_future().share();
        auto assist=limited.tryAssist([lease,&helperStarted]{
            helperStarted.set_value();
            lease->wait(0);
            return lease->stopped();
        },Priority::Normal,lease);
        check(assist.has_value(),"idle lease rejected");
        helperStarted.get_future().get();
        auto second=limited.tryAssist([]{},Priority::Normal,std::make_shared<AssistGroup>());
        std::promise<void> occupying;
        auto heldLane=limited.submit([busy,&occupying]{occupying.set_value();busy.wait();});
        occupying.get_future().get();
        auto render=limited.submit([]{return 7;},Priority::Render);
        // Submitting the waiting client synchronously signals the group.
        // The worker may be descheduled for an arbitrary time afterwards.
        const bool signalled=lease->stopped();
        keepBusy.set_value();
        lease->stop();
        auto interrupted=assist->get();
        heldLane.get();
        limited.waitIdle();
        const auto st=limited.stats();
        check(!second&&signalled&&render.get()==7&&interrupted&&st.assists==1&&st.assistDenied==1&&
              st.assistYields==1&&!st.helpers&&st.peakHelpers==1&&st.submitted==st.completed,
              "leased workers must leave a free lane and return under pressure");
    }
    {
        TaskPool limited(2);
        limited.setHelperLimit(0);
        check(!limited.tryAssist([]{}),"disabled helper accepted");
        std::size_t chunks{};
        limited.parallelFor(127,3,[&](auto,auto){
            check(std::this_thread::get_id()==caller,"disabled helper ran on worker");
            ++chunks;
        });
        check(chunks==43&&limited.stats().assistedLocally==2&&
              limited.submit([]{return 7;}).get()==7,"required jobs survive helper ceiling");
        // A future can become ready before its worker returns the slot.
        limited.waitIdle();
        limited.setHelperLimit(42);
        auto lease=std::make_shared<AssistGroup>();
        auto task=limited.tryAssist([lease]{
            lease->wait(0);
            return lease->stopped();
        },Priority::Normal,lease);
        limited.setHelperLimit(0);
        const bool signalled=lease->stopped();
        lease->stop(); // also release the callback on a failed assertion
        check(task&&signalled&&task->get(),
              "changing the limit did not interrupt a parked helper");
        limited.waitIdle();
        check(!limited.stats().helpers&&limited.stats().helperLimit==0,
              "lowering the limit left stale permits");
    }
    {
        TaskPool limited(1);
        auto lease=std::make_shared<AssistGroup>();
        auto task=limited.tryAssist([lease]{lease->wait(0);},Priority::Normal,lease);
        limited.close();
        check(task&&lease->stopped(),"close must wake a pending or running lease");
        task->get();
        limited.waitIdle();
        check(!limited.stats().helpers,"helper count leaked on close");
    }
    {
        // Keep both queues nonempty before releasing the single worker.
        TaskPool fair(1,64);
        std::promise<void> startedFair, releaseFair;
        auto gateFair=releaseFair.get_future().share();
        auto hold=fair.submit([gateFair,&startedFair]{startedFair.set_value();gateFair.wait();});
        startedFair.get_future().get();
        int executed=0;
        auto bg=fair.submit([&]{return executed;},Priority::Background);
        auto normalJob=fair.submit([&]{return executed;},Priority::Normal);
        for(int i=0;i<40;++i)fair.submit([&]{++executed;},Priority::Render);
        releaseFair.set_value();hold.get();
        fair.waitIdle();
        check(bg.get()<=16&&normalJob.get()<=8&&executed==40,"background starvation");
    }
    // The initiating thread executes a lane too. Nested required work
    // must not queue behind a helper waiting on that same lane.
    {
        TaskPool ranges(1);
        std::promise<void> releaseLane;
        auto gateLane=releaseLane.get_future().share();
        bool local=false;
        ranges.parallelFor(2,1,[&](std::size_t first,std::size_t){
            if(first){gateLane.wait_for(std::chrono::seconds(4));return;}
            auto nestedLane=ranges.submit([]{return std::this_thread::get_id();});
            auto status=nestedLane.wait_for(std::chrono::seconds(1));
            releaseLane.set_value();
            local=status==std::future_status::ready&&nestedLane.get()==caller;
        });
        ranges.waitIdle();
        check(local&&ranges.stats().inlined==1,"parallel caller queued behind its own helper");
    }
    {
        // A spare slot still permits speculative async work. Neither
        // throwing from the range nor cancelling it leaves a stale scope.
        TaskPool ranges(2);
        bool asyncChild=false,blockedDrain=false;
        try{
            ranges.parallelFor(1,1,[&](auto first,auto){
                auto child=ranges.trySubmit([]{return std::this_thread::get_id();});
                asyncChild=child&&child->get()!=caller;
                try{ranges.waitIdle();}catch(const std::logic_error&){blockedDrain=true;}
                if(!first)throw std::range_error("owner lane failed");
            });
        }catch(const std::range_error&){}
        ranges.waitIdle();
        check(asyncChild&&blockedDrain&&ranges.submit([]{return std::this_thread::get_id();}).get()!=caller,
              "asynchronous child refused despite spare capacity or range context leaked");
    }
    // Shared ranges can finish on the caller while helpers are starved.
    // Every borrowed callback must be finished before the input is released.
    for(unsigned helpers:{0u,1u,3u}){
        TaskPool shared(helpers);
        std::array<std::atomic<unsigned>,259> calls{};
        for(int pass=0;pass<180;++pass){
            auto input=std::make_unique<unsigned>(1u);
            shared.parallelForShared(calls.size(),7,[&](size_t lo,size_t hi){
                check(lo%7==0&&lo<hi&&hi<=lo+7,"shared chunk shape");
                for(auto i=lo;i<hi;++i)calls[i].fetch_add(*input);
                if(lo==7)shared.parallelForShared(5,2,[](auto,auto){});
            });
            input.reset();
        }
        shared.waitIdle();
        for(auto& c:calls)check(c==180,"shared ranges duplicated or missing");
        bool thrown=false;
        try{shared.parallelForShared(500,1,[](auto lo,auto){if(lo==33)throw std::logic_error("job");});}
        catch(const std::logic_error&){thrown=true;}
        check(thrown,"shared range lost exception");
        shared.setHelperLimit(0);
        size_t last=0;
        shared.parallelForShared((std::numeric_limits<size_t>::max)(),
            (std::numeric_limits<size_t>::max)()/2+1,[&](auto,auto end){last=end;});
        check(last==(std::numeric_limits<size_t>::max)(),"shared range overflow");
        shared.close();
        thrown=false;
        try{shared.parallelForShared(3,1,[](auto,auto){});}
        catch(const std::logic_error&){thrown=true;}
        check(thrown,"closed range accepted");
    }
    check(&taskPool() == &taskPool(), "shared scheduler identity");
}

void testFrameStats() {
    const auto empty = summarizeFrames({});
    check(!empty.count && !empty.invalid && !empty.mean && !empty.p99, "empty frame window");
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto inf = std::numeric_limits<double>::infinity();
    std::array rejected{nan, inf, -inf, 0., -1.};
    const auto bad = summarizeFrames(rejected);
    check(!bad.count && bad.invalid == rejected.size() && !bad.peak, "reject missing frame times");

    std::array mixed{nan, 50., 10., 49.99, 10.01, -1., inf, 0.};
    const auto filtered = summarizeFrames(mixed, 10., 50.);
    check(filtered.count == 4 && filtered.invalid == 4 && filtered.overBudget == 3 &&
          filtered.hitches == 1 && near(filtered.mean, 30.) && near(filtered.p50, 10.01) &&
          filtered.p95 == 50 && filtered.p99 == 50, "threshold ties and filtered ranks");
    std::array bursts{17.,18.,19.,nan,20.,17.,10.,21.};
    const auto series=summarizeFrames(bursts);
    check(series.bursts==2&&series.longest==3&&near(series.lowFps,1000./21.),
          "missing samples break streaks and singleton outliers count in the low");
    std::array<double,101> boundary{};
    boundary.fill(10.);
    boundary[0]=30.;boundary[65]=50.;
    const auto tail=summarizeFrames(boundary);
    check(tail.bursts==0&&tail.longest==1&&near(tail.lowFps,25.),
          "slowest one percent rounds up and averages time before conversion");
    std::array<double, 100> times;
    for (std::size_t i = 0; i < times.size(); ++i) times[i] = 100. - static_cast<double>(i);
    const auto range = summarizeFrames(times);
    check(near(range.mean, 50.5) && range.p50 == 50 && range.p95 == 95 &&
          range.p99 == 99 && range.peak == 100 && range.hitches == 51 &&
          range.overBudget == 84, "nearest rank percentiles and default thresholds");
    const auto singleton = summarizeFrames(std::span<double>(times).first(1));
    check(singleton.count == 1 && singleton.mean == 1 && singleton.p99 == 1, "one measurement");
    std::array extremes{(std::numeric_limits<double>::max)(), (std::numeric_limits<double>::max)()};
    check(std::isfinite(summarizeFrames(extremes).mean), "no overflowing frame sum");
    for (double invalid : {0., nan, -1., inf}) {
        try {
            summarizeFrames(times, invalid);
            check(false, "invalid budget accepted");
        } catch (const std::invalid_argument&) {}
        try {
            summarizeFrames(times, 10., invalid);
            check(false, "invalid hitch threshold accepted");
        } catch (const std::invalid_argument&) {}
    }

    FrameSerials<4> ids;
    check(!ids.accept(0) && ids.accept(4) && ids.accept(1) && ids.accept(3), "async window");
    check(!ids.accept(1) && !ids.accept(4) && ids.accept(5) && !ids.accept(1) && !ids.accept(5),
          "duplicate, expired and reused slots");
    check(ids.accept((std::numeric_limits<std::uint64_t>::max)()) && !ids.accept(4),
          "serial arithmetic does not wrap");
    ids.reset();
    check(ids.accept(1) && !ids.accept(1), "device reset");
}

void testClock() {
    for (int fps : {30, 60, 75, 90, 120, 144, 165, 240}) {
        FixedClock clock;
        int ticks = 0;
        double simulated = 0;
        for (int frame = 0; frame < fps; ++frame) {
            clock.advance(1.0 / fps, [&](float dt) {
                ++ticks;
                simulated += dt;
            });
            check(clock.alpha() >= 0 && clock.alpha() < 1, "interpolation bounds");
        }
        check(ticks == 120 && near(simulated, 1), "frame rate independence");
        check(clock.dropped() == 0 && near(clock.alpha(), 0), "no drift");
    }

    // A costly step may defer one tick. Pending work cannot be forgiven
    // by the next frame, even if it arrives at the normal catch-up cap.
    {
        FixedClock elastic(100,3);
        unsigned steps=0;
        auto run=[&](float dt){check(near(dt,.01),"fixed step changed");++steps;};
        auto slow=[](int n){return n==1;};
        check(elastic.advanceBudgeted(.025,run,slow)==1&&elastic.pending()==1&&
              near(elastic.alpha(),.5),"defer without losing fractional time");
        check(elastic.advanceBudgeted(.030,run,slow)==3&&elastic.pending()==1&&
              elastic.dropped()==0,"saturated frame keeps its single debt");
        check(elastic.advanceBudgeted(.01,run,slow)==2&&elastic.pending()==0&&
              steps==6,"pay outstanding tick before another deferral");
        check(elastic.advanceBudgeted(.02,run,slow)==1,"second deferral");
        check(elastic.advance(.001,run)==1&&steps==8&&elastic.pending()==0,"drain on fast frame");
        check(elastic.advanceBudgeted(.04,run,slow)==3&&near(elastic.dropped(),.01),"respect cap");
        elastic.advanceBudgeted(.02,run,slow);
        elastic.reset();
        check(!elastic.pending()&&!elastic.dropped()&&!elastic.alpha(),"clock reset clears debt");
        // Account for each delivered tick independently of scheduling.
        for(unsigned i=0;i<2000;++i){
            const auto elapsed=(i*17%37+1)/1000.;
            unsigned atStart=steps;
            double balance=elastic.pending()+elastic.alpha()+100*elapsed;
            double loss=elastic.dropped();
            elastic.advanceBudgeted(elapsed,run,slow);
            check(near(balance,(steps-atStart)+elastic.alpha()+elastic.pending()+
                       (elastic.dropped()-loss)*100)&&elastic.pending()<=1&&steps-atStart<=3,"tick conservation");
        }
    }
    // A slow render followed by a slow simulation step should not force
    // three updates into the next frame. Keep exactly two accepted ticks.
    {
        FixedClock budget(100,4);
        constexpr auto pair=FixedClock::Carry::Two;
        unsigned steps=0;
        auto run=[&](float dt){check(near(dt,.01),"fixed step duration");++steps;};
        auto slow=[](int done){check(done>0,"must advance before deferral");return true;};
        check(budget.advanceBudgeted(.035,run,slow,pair)==1&&budget.pending()==2&&
              near(budget.alpha(),.5),"carry two ticks after slow frame");
        check(budget.advanceBudgeted(.010,run,slow,pair)==1&&budget.pending()==2,
              "advance oldest tick under sustained load");
        check(budget.advanceBudgeted(.060,run,slow,pair)==4&&budget.pending()==2&&
              near(budget.dropped(),.02),"saturation never evicts a pending tick");
        check(budget.advance(.001,run)==2&&budget.pending()==0&&steps==8&&
              near(budget.alpha(),.6),"drain debt on a fractional frame");
        for(unsigned i=0;i<4096;++i){
            const auto elapsed=(i*23%67+1)/1000.;
            const double expected=budget.pending()+budget.alpha()+100*elapsed;
            const auto loss=budget.dropped();
            int n=budget.advanceBudgeted(elapsed,run,slow,pair);
            check(near(expected,n+budget.pending()+budget.alpha()+100*(budget.dropped()-loss))&&
                  n<=4&&budget.pending()<=2&&(!budget.pending()||n>0),"two-tick conservation");
        }
        budget.reset();
        check(!budget.pending()&&!budget.dropped()&&!budget.alpha(),"clear two-tick backlog");
    }
    FixedClock clock(100, 3);
    int calls = 0;
    const auto count = [&](float) { ++calls; };
    check(clock.advance(0.005, count) == 0 && near(clock.alpha(), 0.5), "partial tick");
    check(clock.advance(0.1, count) == 3 && calls == 3, "bounded catch-up");
    check(near(clock.dropped(), 0.07) && near(clock.alpha(), 0.5), "preserve remainder");
    check(clock.advance(0.055, count) == 3 && near(clock.dropped(), 0.1), "cumulative loss");
    for (double dt : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                      std::numeric_limits<double>::infinity()}) {
        check(clock.advance(dt, count) == 0, "bad timer sample");
    }
    check(clock.advance(1e12, count) == 3 && calls == 9, "long suspend");
    clock.reset();
    check(clock.dropped() == 0 && clock.alpha() == 0, "clock reset");
    try {
        FixedClock invalid(0);
        check(false, "invalid frequency accepted");
    } catch (const std::invalid_argument&) {
    }
}

void testInput() {
    FixedClock clock;
    Input input;
    input.push(Key::Primary, true, {2, 5});
    input.push(Key::Primary, true, {60, 80}); // OS key repeat
    check(input.held(Key::Primary), "immediate button state");
    int events = 0;
    const auto update = [&](float) {
        const auto edges = input.consume();
        if (edges.empty()) return;
        check(edges.size() == 3 && edges[0].down && edges[0].pos.x == 2
              && edges[1].key == Key::Left && !edges[2].down && edges[2].pos.y == 7,
              "tap ordering and pointer positions");
        ++events;
    };
    clock.advance(1.0 / 240, update);
    input.push(Key::Left, true);
    input.push(Key::Primary, false, {4, 7});
    input.push(Key::Primary, false);
    check(clock.advance(1.0 / 30, update) == 4 && events == 1, "single delivery on catch-up");
    check(!input.held(Key::Primary) && input.held(Key::Left), "held survives consumption");

    for (int i = 0; i < 1024; ++i)
        input.push(Key::Action, i % 2 == 0, {static_cast<float>(i), 0});
    const auto backlog = input.consume();
    check(backlog.size() == 256 && backlog.front().pos.x == 768 && backlog.back().pos.x == 1023,
          "retain latest transitions");
    input.push(Key::Secondary, true);
    input.clear();
    input.push(Key::Count, true);
    check(!input.held(Key::Left) && !input.held(Key::Secondary) && input.consume().empty(),
          "focus loss and ignored sentinel");
}

void testSweep() {
    const auto hit = sweepCircle({0, 0}, {1000, 0}, {500, 0}, 10);
    check(hit && near(*hit, 0.49), "first hit across target");
    const auto tangent = sweepCircle({-2, 1}, {2, 1}, {}, 1);
    check(tangent && near(*tangent, 0.5), "tangent");
    check(sweepCircle({0, 2}, {0, 1}, {}, 1) == 1.0f, "endpoint");
    check(sweepCircle({}, {}, {}, 1) == 0.0f, "initial overlap");
    check(!sweepCircle({2, 0}, {2, 0}, {}, 1), "stationary miss");
    check(!sweepCircle({2, 0}, {4, 0}, {}, 1), "moving away");
    check(!sweepCircle({2, 0}, {1.1f, 0}, {}, 1), "beyond segment");
    check(!sweepCircle({-1e8f, 1.01f}, {1e8f, 1.01f}, {}, 1), "long near miss");
    check(!sweepCircle({}, {}, {}, -1), "negative radius");
}
} // namespace

// A deterministic broad-phase workload shared by hosted CI and developer
// machines. Report measurements independently of renderer acceptance.
void benchmarkHardware() {
    using namespace fuya;
#if defined(_WIN32)
    constexpr auto platform="windows";
#elif defined(__linux__)
    constexpr auto platform="linux";
#elif defined(__APPLE__)
    constexpr auto platform="macos";
#else
    constexpr auto platform="other";
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
    constexpr auto arch="arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    constexpr auto arch="x64";
#else
    constexpr auto arch="other";
#endif
    constexpr std::size_t count=65536, rounds=120;
    std::vector<unsigned> hits(count), reference(count);
    auto advance=[](std::size_t id){
        // All positions are bounded integers, independent of FP contraction.
        int x=int(id%256)*32-4096,z=int(id/256)*32-4096;
        int vx=int(id%37)-18,vz=int(id%43)-21,r=int(id%17)+1;
        unsigned visible=0;
        for(int tick=0;tick<16;++tick){
            x+=vx;z+=vz;
            if(x+r>=4096||x-r<=-4096)vx=-vx;
            if(z+r>=4096||z-r<=-4096)vz=-vz;
            visible+=z+r>0&&z-r<3072&&x-r<z&&x+r>-z;
        }
        return visible;
    };
    std::uint64_t expected=0;
    for(std::size_t i=0;i<count;++i)expected+=(reference[i]=advance(i));
    if(expected!=149455u)throw std::runtime_error("Incorrect reference culling");
    std::cout<<"schema,platform,arch,logical,mode,workers,items,rounds,visible,median_ms,p95_ms,p99_ms,max_ms,submitted,inlined\n";
    for(unsigned mode=0;mode<3;++mode){
        const auto workers=mode<2?std::size_t(mode):TaskPool::defaultWorkers();
        TaskPool pool(workers);
        std::array<double,rounds> sample{};
        for(std::size_t n=0;n<rounds+10;++n){
            std::fill(hits.begin(),hits.end(),~0u);
            auto start=std::chrono::steady_clock::now();
            pool.parallelForShared(count,1024,[&](std::size_t a,std::size_t b){
                for(auto i=a;i<b;++i)hits[i]=advance(i);
            });
            auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            if(n>=10)sample[n-10]=ms;
            if(hits!=reference)throw std::runtime_error("Hardware sweep changed the simulation");
        }
        const auto timings=summarizeFrames(sample);
        auto state=pool.stats();
        if(timings.count!=rounds||state.failed||state.workers!=workers)
            throw std::runtime_error("Hardware sweep incomplete");
        std::cout<<"1,"<<platform<<','<<arch<<','<<std::thread::hardware_concurrency()<<','
                 <<(mode==0?"serial":mode==1?"one":"auto")<<','<<state.workers<<','<<count<<','
                 <<rounds<<','<<expected<<','<<timings.p50<<','<<timings.p95<<','<<timings.p99
                 <<','<<timings.peak<<','<<state.submitted<<','<<state.inlined<<'\n';
    }
}

int main(int argc,char** argv) {
    try {
        if(argc==2&&std::string_view(argv[1])=="--benchmark"){benchmarkHardware();return 0;}
        using E=fuya::LifecycleEvent;
        std::vector<E> seen;
        auto capture=[&](E e){seen.push_back(e);return true;};
        fuya::Lifecycle life;
        check(life.sync(false,capture)&&seen.empty(),"dormant component");
        check(life.sync(true,capture)&&life.sync(true,capture)&&life.started(),"first activation");
        check(life.sync(false,capture)&&life.sync(true,capture),"resume");
        check(life.retire(capture)&&life.retire(capture)&&!life.sync(true,capture),"terminal transition");
        check(seen==std::vector<E>{E::Attach,E::Enable,E::Start,E::Disable,E::Enable,E::Disable,E::Destroy},
              "balanced, ordered component lifetime");
        fuya::Lifecycle broken;
        broken.sync(true,capture);
        check(!broken.retire([&](E e){seen.push_back(e);return e!=E::Disable;})&&seen.back()==E::Destroy,
              "cleanup survives a failed disable");
        fuya::Lifecycle throwing;
        throwing.sync(true,capture);
        int destroyed=0;
        bool caught=false;
        try{
            throwing.retire([&](E e){
                if(e==E::Disable)throw std::runtime_error("bad disable");
                if(e==E::Destroy)++destroyed;
                return true;
            });
        }catch(const std::runtime_error&){caught=true;}
        check(caught&&destroyed==1&&throwing.retire(capture)&&throwing.retired(),
              "throwing disable skipped destroy");
        testPassGraph();
        testViewport();
        testTasks();
        testMemoryAccounting();
        testFrameStats();
        testClock();
        testInput();
        testSweep();
        std::cout << "Fuya core passed: viewport, tasks, pass graph, frame statistics, fixed clock, input, circle sweep\n";
    } catch (const std::exception& e) {
        std::cerr << "Fuya core failed: " << e.what() << '\n';
        return 1;
    }
}
