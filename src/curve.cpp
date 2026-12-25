#include "fuya/curve.hpp"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <utility>

namespace fuya {
namespace {

constexpr std::size_t maxTurns = 4096;
constexpr std::size_t maxFileBytes = 1024 * 1024;
constexpr std::size_t maxHistory = 64;

bool finitePoint(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y);
}

bool same(Vec2 a, Vec2 b) {
    return a.x == b.x && a.y == b.y;
}

bool valid(const Curve& curve) {
    if (!finitePoint(curve.start) || !finitePoint(curve.marker) || !std::isfinite(curve.speed) ||
        curve.turns.size() > maxTurns) return false;
    for (const auto& segment : curve.turns) {
        for (Vec2 p : segment) if (!finitePoint(p)) return false;
    }
    return true;
}

// Keep the temporary file on the destination volume. CREATE_NEW ensures a
// concurrent writer or a stale file from a crash cannot be overwritten.
bool replaceFile(const std::filesystem::path& file, const std::string& contents) {
    static std::atomic<unsigned long> counter{};
    for (int attempt = 0; attempt < 16; ++attempt) {
        auto temp = file;
        temp += L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
                std::to_wstring(counter++) + L".tmp";
        HANDLE handle = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            if (GetLastError() == ERROR_FILE_EXISTS) continue;
            return false;
        }
        DWORD written = 0;
        const bool complete = WriteFile(handle, contents.data(), static_cast<DWORD>(contents.size()),
                                        &written, nullptr) && written == contents.size() &&
                              FlushFileBuffers(handle);
        const bool closed = CloseHandle(handle) != FALSE;
        if (complete && closed && MoveFileExW(temp.c_str(), file.c_str(),
                                              MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        DeleteFileW(temp.c_str());
        return false;
    }
    return false;
}

bool validFileName(const std::filesystem::path& file) {
    return file.has_filename() && file.native().find(L'\0') == std::wstring::npos;
}

} // namespace

bool Curve::save(const std::filesystem::path& file) const {
    if (!valid(*this) || !validFileName(file)) return false;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<float>::max_digits10)
        << "FUYA_CURVE 1\nstart " << start.x << ' ' << start.y
        << "\nmarker " << marker.x << ' ' << marker.y
        << "\nspeed " << speed << "\nturns " << turns.size() << '\n';
    for (const auto& t : turns) {
        out << t[0].x << ' ' << t[0].y << ' ' << t[1].x << ' ' << t[1].y
            << ' ' << t[2].x << ' ' << t[2].y << '\n';
    }
    return out.good() && replaceFile(file, out.str());
}

std::optional<Curve> Curve::load(const std::filesystem::path& file) {
    if (!validFileName(file)) return std::nullopt;
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    if (!input) return std::nullopt;
    const std::streamoff size = input.tellg();
    if (size <= 0 || size > static_cast<std::streamoff>(maxFileBytes)) return std::nullopt;
    std::string contents(static_cast<std::size_t>(size), '\0');
    if (!input.seekg(0) || !input.read(contents.data(), size)) return std::nullopt;

    std::istringstream in(std::move(contents));
    in.imbue(std::locale::classic());
    auto expect = [&](const char* token) {
        std::string word;
        return (in >> word) && word == token;
    };
    Curve result;
    int count = 0;
    if (!expect("FUYA_CURVE") || !expect("1") ||
        !expect("start") || !(in >> result.start.x >> result.start.y) ||
        !expect("marker") || !(in >> result.marker.x >> result.marker.y) ||
        !expect("speed") || !(in >> result.speed) ||
        !expect("turns") || !(in >> count) || count < 0 ||
        static_cast<std::size_t>(count) > maxTurns) return std::nullopt;
    result.turns.resize(static_cast<std::size_t>(count));
    for (auto& segment : result.turns) {
        for (auto& p : segment) if (!(in >> p.x >> p.y)) return std::nullopt;
    }
    in >> std::ws;
    if (!in.eof() || !valid(result)) return std::nullopt;
    return result;
}

void CurveEditor::reset(Curve curve) {
    value_ = std::move(curve);
    before_.reset();
    undo_.clear();
    redo_.clear();
}

bool CurveEditor::grab(Vec2 p, float radius) {
    release();
    if (!finitePoint(p) || !std::isfinite(radius) || radius < 0) return false;
    bool found = false;
    auto consider = [&](Vec2 point, Part part, std::size_t index) {
        const float distance = length(point - p);
        if (distance < radius || (!found && distance == radius)) {
            found = true;
            radius = distance;
            selected_ = part;
            turn_ = index;
        }
    };
    // Prefer endpoints over handles when both occupy the same pixel.
    consider(value_.start, Part::Start, 0);
    consider(value_.marker, Part::Marker, 0);
    for (std::size_t i = 0; i < value_.turns.size(); ++i) {
        consider(value_.turns[i][2], Part::Anchor, i);
    }
    for (std::size_t i = 0; i < value_.turns.size(); ++i) {
        consider(value_.turns[i][0], Part::Outgoing, i);
        consider(value_.turns[i][1], Part::Incoming, i);
    }
    if (found) {
        before_ = value_;
        origin_ = p;
    }
    return found;
}

std::array<Vec2*, 3> CurveEditor::linked(Curve& curve) const {
    auto& turns = curve.turns;
    switch (selected_) {
    case Part::Start:
        return {&curve.start, turns.empty() ? nullptr : &turns.front()[0], nullptr};
    case Part::Marker:
        return {&curve.marker};
    case Part::Outgoing:
        return {&turns[turn_][0]};
    case Part::Incoming:
        return {&turns[turn_][1]};
    case Part::Anchor:
        return {&turns[turn_][2], &turns[turn_][1],
                turn_ + 1 < turns.size() ? &turns[turn_ + 1][0] : nullptr};
    }
    return {};
}

bool CurveEditor::drag(Vec2 p) {
    if (!before_ || !finitePoint(p)) return false;
    const auto original = linked(*before_);
    const auto current = linked(value_);
    const Vec2 delta = p - origin_;
    // Always derive positions from the original gesture, avoiding cumulative
    // rounding errors and ensuring a drag back to its origin is a true no-op.
    bool moved = false;
    for (std::size_t i = 0; i < current.size() && current[i]; ++i) {
        const auto next = *original[i] + delta;
        if (!finitePoint(next)) return false;
        moved |= !same(*current[i], next);
    }
    if (!moved) return false;
    for (std::size_t i = 0; i < current.size() && current[i]; ++i) {
        *current[i] = *original[i] + delta;
    }
    return true;
}

void CurveEditor::remember(Curve previous) {
    undo_.push_back(std::move(previous));
    if (undo_.size() > maxHistory) undo_.pop_front();
    redo_.clear();
}

void CurveEditor::release() {
    if (!before_) return;
    const auto original = linked(*before_);
    const auto current = linked(value_);
    for (std::size_t i = 0; i < current.size() && current[i]; ++i) {
        if (!same(*original[i], *current[i])) {
            remember(std::move(*before_));
            break;
        }
    }
    before_.reset();
}

void CurveEditor::setSpeed(float speed) {
    if (!std::isfinite(speed) || speed == value_.speed) return;
    release();
    remember(value_);
    value_.speed = speed;
}

bool CurveEditor::undo() {
    release();
    if (undo_.empty()) return false;
    redo_.push_back(std::move(value_));
    value_ = std::move(undo_.back());
    undo_.pop_back();
    return true;
}

bool CurveEditor::redo() {
    release();
    if (redo_.empty()) return false;
    undo_.push_back(std::move(value_));
    value_ = std::move(redo_.back());
    redo_.pop_back();
    return true;
}

} // namespace fuya
