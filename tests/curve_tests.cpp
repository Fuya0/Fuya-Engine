#include "fuya/curve.hpp"

#include <windows.h>

#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace fuya;
namespace fs = std::filesystem;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool at(Vec2 p, float x, float y) { return p.x == x && p.y == y; }

Curve sample() {
    Curve c{{0, 0}, {180, 60}, 72.125f, {}};
    c.turns.push_back({Vec2{30, 10}, Vec2{60, 10}, Vec2{90, 0}});
    c.turns.push_back({Vec2{120, -10}, Vec2{150, -10}, Vec2{180, 0}});
    return c;
}

void testGrab() {
    CurveEditor editor;
    editor.reset(sample());
    check(!editor.drag({20,20}) && !editor.grab({-100,0}), "miss");
    check(!editor.grab({0,0}, -5), "negative tolerance");
    check(editor.grab({4,0}) && editor.drag({9,8}), "move start with click offset");
    editor.release();
    const auto& c = editor.value();
    check(at(c.start, 5, 8) && at(c.turns[0][0], 35, 18), "start and first handle");
    check(at(c.turns[0][1], 60, 10), "unrelated handle moved");
    check(editor.grab({90, 0}, 0), "exact anchor");
    for (int n = 1; n <= 100; ++n) check(editor.drag({90.f + n, 25}), "anchor drag");
    editor.release();
    check(at(c.turns[0][1],160,35) && at(c.turns[0][2],190,25) &&
          at(c.turns[1][0],220,15), "anchor and both tangent handles");
    check(editor.undo() && at(c.turns[0][2],90,0), "entire gesture undone");
    check(editor.undo() && at(c.start,0,0) && !editor.undo(), "two gestures, two undo steps");
    check(editor.redo() && editor.redo() && !editor.redo(), "redo both gestures");

    editor.reset(sample());
    check(editor.grab({60,10}) && editor.drag({58,21}), "incoming handle");
    check(editor.grab({119,-10}) && editor.drag({139,-5}), "outgoing handle");
    editor.release();
    check(at(c.turns[0][1],58,21) && at(c.turns[1][0],140,-5) && at(c.turns[0][2],90,0),
          "handles are independent");
    check(editor.grab({180,0}) && editor.drag({190,-20}), "last anchor");
    editor.release();
    check(at(c.turns[1][1],160,-30), "last incoming handle");
    check(editor.grab({178,58},100) && editor.drag({179,56}), "nearest marker");
    editor.release();
    check(at(c.marker,181,58) && at(c.turns[1][2],190,-20), "marker only");
}

void testHistory() {
    CurveEditor editor;
    editor.reset(sample());
    check(editor.grab({0,0}) && editor.drag({5,6}) && editor.drag({0,0}), "round trip");
    editor.release();
    editor.setSpeed(editor.value().speed);
    editor.setSpeed(std::numeric_limits<float>::infinity());
    check(!editor.undo(), "unchanged gestures must not consume history");
    for (int i = 1; i <= 70; ++i) editor.setSpeed(static_cast<float>(i));
    for (int i = 0; i < 64; ++i) check(editor.undo(), "history capacity");
    check(!editor.undo() && editor.value().speed == 6, "oldest six changes evicted");
    for (int i = 0; i < 64; ++i) check(editor.redo(), "redo capacity");
    check(!editor.redo() && editor.value().speed == 70, "redo final value");
    check(editor.undo(), "branch");
    editor.setSpeed(17);
    check(!editor.redo(), "new edit discards future");
    editor.reset({});
    check(!editor.undo() && !editor.redo(), "reset clears history");
    check(editor.grab({0,0}) && editor.drag({4,5}) && editor.undo(), "point-only draft");
}

void testFile(const fs::path& file) {
    Curve c = sample();
    c.turns[1][1].x = 1.f / 7.f;
    check(!Curve::load(file) && c.save(file), "initial save");
    auto loaded = Curve::load(file);
    check(loaded && loaded->speed == c.speed && loaded->turns.size() == 2 &&
          loaded->turns[1][1].x == c.turns[1][1].x && at(loaded->marker,180,60), "float round trip");

    c.speed = 10;
    check(c.save(file), "atomic replacement");
    HANDLE lock = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    check(lock != INVALID_HANDLE_VALUE, "open test lock");
    c.speed = 100;
    const bool updated = c.save(file);
    CloseHandle(lock);
    check(!updated, "locked destination must not be overwritten");
    c.turns[0][2].x = std::numeric_limits<float>::quiet_NaN();
    check(!c.save(file), "non-finite point");
    c = sample();
    c.turns.resize(4097);
    check(!c.save(file), "segment limit");
    loaded = Curve::load(file);
    check(loaded && loaded->speed == 10, "failed save corrupted old file");
    for (const auto& item : fs::directory_iterator(file.parent_path())) {
        check(item.path() == file, "orphaned temporary file");
    }

    const std::string header = "FUYA_CURVE 1\nstart 0 0\nmarker 0 0\nspeed 1\nturns ";
    auto invalid = [&](const std::string& text) {
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
        check(!Curve::load(file), "malformed curve accepted");
    };
    invalid("FUYA_CURVE 2\nstart 0 0 marker 0 0 speed 1 turns 0");
    invalid(header + "-1");
    invalid(header + "4097");
    invalid(header + "1\n0 1 2");
    invalid(header + "1\n0 0 0 0 0 1e100");
    invalid(header + "1\n0 0 0 0 nan 0");
    invalid(header + "0 extra");
    invalid(header + "0" + std::string(1024 * 1024, ' '));
}
} // namespace

int main() {
    try {
        testGrab();
        testHistory();
        const auto root = fs::absolute(u8"" __FILE__).parent_path().parent_path();
        const auto dir = root / ".codex" / "gfx" / ("curve-test-" + std::to_string(GetCurrentProcessId()));
        check(fs::create_directories(dir), "test directory");
        const auto file = dir / L"轨迹.fcurve";
        testFile(file);
        fs::remove(file);
        fs::remove(dir);
        std::cout << "Curve editing and persistence passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
