#include "session/session_monitor.hpp"
#include "session/protected_input.hpp"
#include "session_fixture.hpp"
#include <fcitx-utils/event.h>
#include <chrono>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace {
using namespace fcitx;

void Require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

// Runs each step once its condition holds; a condition that never holds fails.
struct Step { const char* name; std::function<bool()> ready; std::function<void()> run; };
int RunSteps(EventLoop& loop, std::vector<Step> steps, const char* passed) {
    size_t index = 0; int result = 1;
    auto entered = now(CLOCK_MONOTONIC);
    auto timer = loop.addTimeEvent(CLOCK_MONOTONIC, entered + 20000, 0, [&](EventSourceTime* source, uint64_t) {
        const auto current = now(CLOCK_MONOTONIC);
        try {
            auto& step = steps[index];
            if (step.ready()) {
                step.run(); entered = current;
                if (++index == steps.size()) { std::cout << passed << '\n'; result = 0; loop.exit(); return true; }
            } else Require(current - entered < 5000000, step.name);
        } catch (const std::exception& error) {
            std::cerr << "step " << index << " (" << steps[index].name << "): " << error.what() << '\n'; loop.exit(); return true;
        }
        source->setTime(current + 10000); source->setOneShot(); return true;
    });
    loop.exec(); return result;
}

// Linux Mint 22: csd-screensaver-proxy owns org.freedesktop.ScreenSaver without
// implementing GetActive, and cinnamon-screensaver reports the lock.
int CinnamonSession(const char* error) {
    EventLoop loop;
    SessionFixture fixture(loop);
    CinnamonSaverFixture cinnamon(loop);
    fixture.saverError = error; cinnamon.Start();
    std::vector<bool> changes;
    SessionMonitor monitor(loop, [&](bool value) { changes.push_back(value); });
    const auto open = [&] { return !monitor.protectedSession(); };
    const auto closed = [&] { return monitor.protectedSession(); };
    uint64_t mark = 0; unsigned reads = 0; size_t seen = 0;
    const auto settled = [&] { return now(CLOCK_MONOTONIC) - mark > 150000; };
    const auto stamp = [&] { mark = now(CLOCK_MONOTONIC); seen = changes.size(); reads = cinnamon.reads; };
    Require(closed(), "startup was not shielded");
    return RunSteps(loop, {
        {"typing never started on Cinnamon", open, [&] { cinnamon.Active(true); }},
        {"Cinnamon lock was ignored", closed, [&] { cinnamon.Active(false); }},
        {"Cinnamon unlock was ignored", open, [&] { cinnamon.Exit(); stamp(); }},
        {"idle exit", settled, [&] {
            Require(open() && changes.size() == seen, "idle exit of cinnamon-screensaver stopped typing");
            cinnamon.Start(); }},
        {"restarted saver was not read", [&] { return cinnamon.reads > reads; }, [&] { stamp(); }},
        {"restart", settled, [&] {
            Require(open() && changes.size() == seen, "restart of cinnamon-screensaver interrupted typing");
            cinnamon.Active(true); }},
        {"lock after restart was ignored", closed, [&] { cinnamon.Exit(); stamp(); }},
        {"crash while locked", settled, [&] {
            Require(closed(), "losing a locked saver exposed input");
            cinnamon.active = false; cinnamon.Start(); }},
        {"restarted unlocked saver did not release", open, [&] { fixture.LoginLock(); }},
        {"logind Lock was ignored", closed, [&] { cinnamon.Active(true); stamp(); }},
        {"logind lock", settled, [&] { Require(closed(), "lock was lost"); cinnamon.Active(false); }},
        {"Cinnamon unlock left the logind Lock signal in force", open, [&] {
            fixture.Property("LockedHint", true); }},
        {"LockedHint was ignored", closed, [&] { cinnamon.Active(true); cinnamon.Active(false); stamp(); }},
        {"hint", settled, [&] {
            Require(closed(), "saver unlock cleared a LockedHint that is still set");
            fixture.Property("LockedHint", false); }},
        {"unlock", open, [&] { fixture.Sleep(true); }},
        {"sleep was ignored", closed, [&] { fixture.Sleep(false); }},
        {"typing did not return after wake", open, [&] {
            fixture.bus.releaseName(SessionFixture::saver); fixture.bus.flush(); stamp(); }},
        {"proxy exit", settled, [&] { Require(open(), "losing a proxy without a lock state stopped typing"); }},
    }, "Cinnamon D-Bus: inhibit-only proxy, lock, idle exit, crash while locked and logind Lock passed");
}

// Any other error is no answer: stay protected, ask again, then follow it.
int UnansweredSaver(const char* error) {
    EventLoop loop;
    SessionFixture fixture(loop);
    fixture.saverError = error;
    SessionMonitor monitor(loop, [](bool) {});
    return RunSteps(loop, {
        {"no second question after an error", [&] { return fixture.saverErrors >= 2; }, [&] {
            Require(monitor.protectedSession(), "an unanswered query exposed input");
            fixture.saverActive = true; fixture.saverError.clear(); fixture.reads = 0; }},
        {"no question after recovery", [&] { return fixture.reads > 0; }, [&] {
            Require(monitor.protectedSession(), "a locked answer exposed input"); fixture.Saver(false); }},
        {"a real unlock was ignored", [&] { return !monitor.protectedSession(); }, [] {}},
    }, "Unanswered saver: protected until a real answer");
}

int ProtectionStates() {
    EventLoop loop;
    SessionFixture fixture(loop, true);
    fixture.locked = true; fixture.saverActive = true;
    std::vector<bool> changes;
    SessionMonitor monitor(loop, [&](bool value) { changes.push_back(value); });
    dbus::Bus attacker(dbus::BusType::Session);
    int step = 0, result = 1;
    const auto started = now(CLOCK_MONOTONIC);
    uint64_t checkpoint = started;
    auto timer = loop.addTimeEvent(CLOCK_MONOTONIC, started + 50000, 0,
        [&](EventSourceTime* source, uint64_t) {
            try {
                auto require = [](bool value, const char* message) { if (!value) throw std::runtime_error(message); };
                const auto current = now(CLOCK_MONOTONIC);
                require(current - started < 5000000, "session test deadline");
                if (current - checkpoint < 50000) {
                    source->setTime(current + 10000); source->setOneShot(); return true;
                }
                if (step == 0 && fixture.reads >= 4) {
                    require(monitor.protectedSession(), "initial locked session exposed");
                    fixture.Saver(false); ++step;
                } else if (step == 1) {
                    require(monitor.protectedSession(), "saver unlock cleared login lock");
                    fixture.Properties({{"LockedHint", false}, {"Active", false}}); ++step;
                } else if (step == 2) {
                    require(monitor.protectedSession(), "session inactive was ignored");
                    fixture.Sleep(true); fixture.Property("Active", true); ++step;
                } else if (step == 3) {
                    require(monitor.protectedSession(), "session activation cleared sleep");
                    fixture.Property("LockedHint", true); fixture.Sleep(false); ++step;
                } else if (step == 4) {
                    require(monitor.protectedSession(), "wake cleared a locked session");
                    require(changes.size() == 1, "overlapping transitions briefly exposed plaintext");
                    fixture.Property("LockedHint", false); ++step;
                } else if (step == 5) {
                    require(!monitor.protectedSession(), "all reasons released but stayed locked");
                    auto spoof = attacker.createSignal(SessionFixture::saverPath, SessionFixture::saver, "ActiveChanged");
                    spoof << true; spoof.send(); attacker.flush(); ++step;
                } else if (step == 6) {
                    require(!monitor.protectedSession(), "unowned signal changed protection");
                    auto malformed = fixture.bus.createSignal(SessionFixture::saverPath, SessionFixture::saver, "ActiveChanged");
                    malformed << std::string("false"); malformed.send(); fixture.bus.flush(); ++step;
                } else if (step == 7) {
                    require(!monitor.protectedSession(), "malformed signal changed protection");
                    fixture.bus.releaseName(SessionFixture::saver); ++step;
                } else if (step == 8) {
                    require(monitor.protectedSession(), "provider loss silently unprotected");
                    fixture.deferSaver = true;
                    fixture.bus.requestName(SessionFixture::saver, dbus::RequestNameFlag::None); ++step;
                } else if (step == 9 && fixture.deferred) {
                    require(monitor.protectedSession(), "provider restart reused stale state");
                    fixture.Saver(true); ++step;
                } else if (step == 10) {
                    *fixture.deferred << false; fixture.deferred->send(); fixture.bus.flush(); fixture.deferred.reset(); ++step;
                } else if (step == 11) {
                    require(monitor.protectedSession(), "late initial reply overrode newer lock signal");
                    fixture.Saver(false); ++step;
                } else if (step == 12) {
                    require(!monitor.protectedSession(), "fresh unlock did not release protection");
                    require(ProtectedInput(CapabilityFlag::Password) && ProtectedInput(CapabilityFlag::Sensitive) &&
                        ProtectedInput(CapabilityFlag::Disable) && !ProtectedInput(CapabilityFlag::Preedit), "capability mask incorrect");
                    require(changes.front() && !changes.back(), "initial/final callback incorrect");
                    std::cout << "Session D-Bus: startup, overlap, wake, owner loss/restart, spoof rejection, stale query and sensitive flags passed\n";
                    result = 0; loop.exit(); return true;
                }
                checkpoint = current;
                source->setTime(current + 10000); source->setOneShot();
            } catch (const std::exception& error) { std::cerr << error.what() << '\n'; loop.exit(); }
            return true;
        });
    loop.exec(); return result;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string scenario = argc > 1 ? argv[1] : "states";
    try {
        if (scenario == "states") return ProtectionStates();
        if (scenario == "cinnamon" && argc == 3) return CinnamonSession(argv[2]);
        if (scenario == "unanswered" && argc == 3) return UnansweredSaver(argv[2]);
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; }
    return 1;
}
