#include "fuya/effects.hpp"

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace fuya;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Silent PCM fixtures. No hardware, game assets or working-directory assumptions.
std::wstring fixture(int channels, int frames) {
    const auto root = std::filesystem::absolute(__FILE__).parent_path().parent_path();
    const auto dir = root / ".codex" / "fx";
    std::filesystem::create_directories(dir);
    const auto file = dir / (channels == 1 ? L"单声道.wav" : L"双声道.wav");
    std::ofstream out(file, std::ios::binary);
    const auto little = [&](int value, int bytes) {
        for (int i = 0; i < bytes; ++i) out.put(static_cast<char>((value >> (8 * i)) & 255));
    };
    const int bytes = 2 * channels * frames;
    out.write("RIFF", 4);
    little(36 + bytes, 4);
    out.write("WAVEfmt ", 8);
    little(16, 4);
    little(1, 2);
    little(channels, 2);
    little(24000, 4);
    little(24000 * channels * 2, 4);
    little(channels * 2, 2);
    little(16, 2);
    out.write("data", 4);
    little(bytes, 4);
    out << std::string(bytes, '\0');
    out.close();
    check(out.good(), "write WAV fixture");
    return file.wstring();
}

void testAudio() {
    SoundBank bank;
    check(!SDL_WasInit(SDL_INIT_AUDIO) && !bank.available(), "lazy device acquisition");
    const auto mono = fixture(1, 48000);
    const auto stereo = fixture(2, 480);
    check(!bank.load("", mono) && !bank.load("no-file", mono + L".missing"), "bad asset");
    check(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "fuya_no_driver", SDL_HINT_OVERRIDE),
          "set unavailable backend");
    check(!bank.load("hit", mono) && !bank.available(), "no-device fallback");
    bank.play("hit");
    bank.loop("hit");
    bank.stopLoop();
    bank.close();

    check(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE),
          "set virtual backend");
    check(bank.load("hit", mono) && bank.load("bed", stereo) && bank.available(), "load WAVs");
    bank.play("unknown");
    bank.play("hit", 0.f);
    bank.play("hit", 1.f, std::numeric_limits<float>::quiet_NaN());
    check(!bank.activeVoices(), "no spurious sounds");

    bank.loop("bed", .4f);
    bank.play("hit", .3f, .8f);
    bank.play("hit", .7f, 1.2f);
    check(bank.activeVoices() == 2 && bank.looping(), "independent concurrent voices");
    SDL_Delay(70); // Longer than the stereo loop.
    bank.loop("bed", .2f);
    check(bank.load("bed", mono) && bank.load("hit", mono), "replace in-flight sources");
    bank.loop("bed", .1f);
    for (int i = 0; i < 40; ++i) bank.play("hit");
    check(bank.activeVoices() == 16, "bounded voice pool");
    bank.mute(true);
    bank.play("hit");
    check(!bank.activeVoices() && bank.looping(), "mute leaves loop running");
    bank.mute(false);
    bank.play("hit");
    bank.stopLoop();
    check(!bank.looping() && bank.activeVoices() == 1, "loop stop leaves shots running");

    SoundBank other;
    check(other.load("hit", mono), "second bank");
    bank.close();
    bank.close();
    check(!bank.available() && other.available(), "independent lifetimes");
    other.close();
    check(!SDL_WasInit(SDL_INIT_AUDIO), "subsystem balanced");
    check(bank.load("bed", stereo), "reopen after close");
    bank.loop("bed");
    SDL_Quit();
    bank.close();
    check(!bank.available(), "safe teardown after host quit");
}

void testParticles() {
    Particles particles;
    const Color cyan{.2f, .9f, 1.f};
    particles.burst({}, cyan);
    check(particles.size() == 16, "default burst");
    particles.burst({}, cyan, -1);
    particles.burst({}, cyan, 4, 0);
    particles.update(-1);
    particles.update(std::numeric_limits<float>::quiet_NaN());
    check(particles.size() == 16, "invalid emissions or time");
    for (int i = 0; i < 80; ++i) particles.burst({}, cyan);
    check(particles.size() == Particles::capacity, "pool cap");
    particles.update(.2f);
    check(particles.size() > 0 && particles.size() < Particles::capacity, "staggered lifetimes");
    particles.burst({}, cyan, (std::numeric_limits<int>::max)());
    check(particles.size() == Particles::capacity, "oversized burst");
    for (int i = 0; i < 60; ++i) particles.update(1.f / 120);
    check(!particles.size(), "recycle expired particles");
    particles.burst({}, cyan, 5);
    particles.clear();
    check(!particles.size(), "clear live pool");
}
} // namespace

int main() {
    try {
        testParticles();
        testAudio();
        std::cout << "Fuya effects passed: particles, concurrent WAVs, loop, mute, shutdown\n";
    } catch (const std::exception& e) {
        std::cerr << "Fuya effects failed: " << e.what() << '\n';
        SDL_Quit();
        return 1;
    }
}
