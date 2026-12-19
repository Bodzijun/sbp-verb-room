#pragma once

// R080-D4: room defaults (source and listener positions written after a room load) reach the parameters on the message
// thread. A VST3 host is told about a parameter write from any other thread only at the end of the next process() call,
// so a state restored before that call was overwritten by the stale defaults (VerbWebVst3Smoke idle-restore).
//
// Deterministic: the test thread is the message thread and does not dispatch messages while the loader posts the
// defaults, so every step below happens in a fixed order regardless of timing:
//   1. loader claims the defaults -> roomDefaultsPending(), the parameters keep their old values, getLoadState() != 2;
//   2. the test acts (nothing / setStateInformation / a rebuild / destroys the processor);
//   3. the test dispatches messages -> the posted write runs (or is dropped) on the message thread.
// Included by PluginTest.cpp after check(), waitReady() and setP().

#include <array>
#include <cmath>
#include <cstdio>
#include <memory>

namespace r080d4test {

static constexpr const char* kIds[9] = {"s1x", "s1y", "s1z", "s1az", "s1g", "lx", "ly", "lz", "laz"};

static std::array<float, 9> readPose(VerbProcessor& p) {
    std::array<float, 9> v{};
    for (int i = 0; i < 9; ++i) {
        auto* raw = p.apvts.getRawParameterValue(kIds[i]);
        v[(size_t)i] = raw != nullptr ? raw->load() : std::nanf("");
    }
    return v;
}

static bool samePose(const std::array<float, 9>& a, const std::array<float, 9>& b, float tol = 1e-3f) {
    for (size_t i = 0; i < 9; ++i)
        if (!(std::abs(a[i] - b[i]) <= tol)) return false;
    return true;
}

static void printPose(const char* what, const std::array<float, 9>& v) {
    std::printf("    %-26s", what);
    for (int i = 0; i < 9; ++i) std::printf(" %s=%.4f", kIds[i], v[(size_t)i]);
    std::printf("\n");
}

// Waits WITHOUT dispatching messages until the loader has posted the defaults (or failed).
static bool waitPosted(VerbProcessor& p, double seconds = 120.0) {
    const auto until = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
    while (juce::Time::getMillisecondCounterHiRes() < until) {
        if (p.roomDefaultsPending()) return true;
        if (p.getLoadState() == 3) return false;
        juce::Thread::sleep(5);
    }
    return false;
}

static bool pumpUntilApplied(VerbProcessor& p, double seconds = 10.0) {
    const auto until = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
    while (juce::Time::getMillisecondCounterHiRes() < until) {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
        if (!p.roomDefaultsPending()) return true;
    }
    return !p.roomDefaultsPending();
}

static void processBlocks(VerbProcessor& p, int blocks) {
    juce::AudioBuffer<float> b(std::max(p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()), 256);
    juce::MidiBuffer m;
    for (int i = 0; i < blocks; ++i) { b.clear(); p.processBlock(b, m); }
}

// The demo room with source 1 and the listener moved, so its defaults differ from the current parameters.
static juce::String movedRoom(VerbProcessor& p, std::array<float, 9>& expect) {
    auto sc = p.getDisplayScene();
    sc.sources[0].pos = {5.5, 1.5, 1.2};
    sc.sources[0].azimuthDeg = 40.0;
    sc.hasListener = true;
    sc.listenerPos = {2.25, 4.0, 1.6};
    sc.listenerYaw = -30.0;
    expect = {5.5f, 1.5f, 1.2f, 40.f, 0.f, 2.25f, 4.f, 1.6f, -30.f};
    return juce::String(verb::serializeScene(sc));
}

static std::unique_ptr<VerbProcessor> makeReady() {
    auto p = std::make_unique<VerbProcessor>();
    p->setTailSettings({8000, false});
    p->setPlayConfigDetails(2, 2, 48000, 256);
    p->prepareToPlay(48000, 256);
    return p;
}

static int run() {
    const auto before = fails;
    std::printf("R080-D4 room defaults are written on the message thread\n");

    // A. The constructor's demo room: the loader posts, the message thread writes.
    {
        auto p = makeReady();
        check(waitPosted(*p), "D4-A constructor room: loader posts its defaults");
        check(p->getLoadState() != 2, "D4-A Ready is not reported while the defaults are pending");
        check(pumpUntilApplied(*p) && waitReady(*p, 90), "D4-A defaults written on the message thread, room Ready");
        double home[4] = {};
        const auto sc = p->getDisplayScene(home);
        const std::array<float, 9> expect = {(float)sc.sources[0].pos.x, (float)sc.sources[0].pos.y, (float)sc.sources[0].pos.z,
                                             (float)sc.sources[0].azimuthDeg, 0.f, (float)home[0], (float)home[1], (float)home[2], (float)home[3]};
        printPose("demo defaults", expect);
        printPose("parameters", readPose(*p));
        check(samePose(readPose(*p), expect), "D4-A parameters hold the demo room defaults");
    }

    // B. Normal room load: nothing is written on the loader thread; the message thread writes the new room's defaults.
    std::array<float, 9> moved{};
    juce::MemoryBlock savedState;  // a project state with Source 1 / listener at their own positions
    std::array<float, 9> savedPose{};
    {
        auto p = makeReady();
        check(waitReady(*p, 90), "D4-B processor ready");
        const auto text = movedRoom(*p, moved);
        const auto old = readPose(*p);
        p->loadSceneText(text, "D4 moved room", true);
        check(waitPosted(*p), "D4-B room load: loader posts its defaults");
        printPose("pending (old values)", readPose(*p));
        check(samePose(readPose(*p), old, 0.f), "D4-B loader thread wrote no parameter");
        check(!samePose(old, moved), "D4-B the new defaults differ from the old values (the check is not vacuous)");
        check(pumpUntilApplied(*p) && waitReady(*p, 90), "D4-B defaults written, room Ready");
        printPose("after dispatch", readPose(*p));
        check(samePose(readPose(*p), moved), "D4-B parameters hold the new room defaults");

        // The state to restore later: the moved room with Source 1 and listener elsewhere.
        setP(*p, "s1x", 1.25); setP(*p, "s1y", 2.75); setP(*p, "lx", 6.5); setP(*p, "laz", 75.0);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        savedPose = readPose(*p);
        p->getStateInformation(savedState);
        printPose("saved state", savedPose);
    }

    // C. A state restored after the defaults were posted (before the message thread ran them): the defaults are dropped.
    {
        auto p = makeReady();
        check(waitReady(*p, 90), "D4-C processor ready");
        std::array<float, 9> ignore{};
        p->loadSceneText(movedRoom(*p, ignore), "D4 moved room", true);
        check(waitPosted(*p), "D4-C loader posts defaults");
        p->setStateInformation(savedState.getData(), (int)savedState.getSize());
        check(pumpUntilApplied(*p), "D4-C posted defaults run on the message thread");
        printPose("after restore + dispatch", readPose(*p));
        check(samePose(readPose(*p), savedPose), "D4-C restored state survives the posted defaults");
        check(waitReady(*p, 90), "D4-C restored room Ready");
        processBlocks(*p, 16);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        processBlocks(*p, 16);
        printPose("after reload + 32 blocks", readPose(*p));
        check(samePose(readPose(*p), savedPose), "D4-C restored state survives the restored room's load and processing");
    }

    // C2. Several restores in a row while the defaults are pending: the last state wins.
    {
        auto p = makeReady();
        check(waitReady(*p, 90), "D4-C2 processor ready");
        std::array<float, 9> ignore{};
        p->loadSceneText(movedRoom(*p, ignore), "D4 moved room", true);
        check(waitPosted(*p), "D4-C2 loader posts defaults");
        p->setStateInformation(savedState.getData(), (int)savedState.getSize());
        p->setStateInformation(savedState.getData(), (int)savedState.getSize());
        p->setStateInformation(savedState.getData(), (int)savedState.getSize());
        check(pumpUntilApplied(*p) && waitReady(*p, 90), "D4-C2 three restores, room Ready");
        processBlocks(*p, 16);
        check(samePose(readPose(*p), savedPose), "D4-C2 restored state survives three restores in a row");
    }

    // D. A rebuild of the same room (new sample rate) while the defaults are pending keeps them (as before the change).
    {
        auto p = makeReady();
        check(waitReady(*p, 90), "D4-D processor ready");
        std::array<float, 9> expect{};
        p->loadSceneText(movedRoom(*p, expect), "D4 moved room", true);
        check(waitPosted(*p), "D4-D loader posts defaults");
        p->prepareToPlay(44100, 256);  // rebuild of the same room: a new request, the pending defaults stay valid
        check(pumpUntilApplied(*p) && waitReady(*p, 90), "D4-D rebuild finishes, room Ready");
        printPose("after rebuild", readPose(*p));
        check(samePose(readPose(*p), expect), "D4-D a rebuild does not drop the pending room defaults");
    }

    // E. The processor is destroyed while its defaults are pending: the posted write is dropped, nothing crashes.
    {
        auto p = makeReady();
        check(waitReady(*p, 90), "D4-E processor ready");
        std::array<float, 9> ignore{};
        p->loadSceneText(movedRoom(*p, ignore), "D4 moved room", true);
        check(waitPosted(*p), "D4-E loader posts defaults");
        p.reset();
        juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
        check(true, "D4-E destroying the processor with posted defaults is safe");
    }

    // F. RT60 target assistant (its own worker thread): Absorption and the result are published on the message thread.
    double solveMs = 0;
    {
        auto p = makeReady();
        check(waitReady(*p, 90), "D4-F processor ready");
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        p->startTargetRT60(1.2);
        const auto until = t0 + 300000.0;
        while (p->getTargetRT60State() == 1 && juce::Time::getMillisecondCounterHiRes() < until)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        solveMs = juce::Time::getMillisecondCounterHiRes() - t0;
        const int st = p->getTargetRT60State();
        const float absorption = p->apvts.getRawParameterValue("absorption")->load();
        std::printf("    RT60 target 1.2 s: state %d, achieved %.3f s, absorption %.4f, %.0f ms\n", st, p->getTargetRT60Achieved(), absorption, solveMs);
        check((st == 2 || st == 3) && absorption >= 0.3f && absorption <= 3.f && p->getTargetRT60Achieved() > 0,
              "D4-F worker solve publishes its result and writes Absorption via the message thread");
    }

    // F2. A state restored after the solve finished but before the message thread published it: the result is dropped.
    {
        auto p = makeReady();
        check(waitReady(*p, 90), "D4-F2 processor ready");
        setP(*p, "absorption", 1.7);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        juce::MemoryBlock withAbsorption;
        p->getStateInformation(withAbsorption);
        setP(*p, "absorption", 1.0);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        p->startTargetRT60(1.2);
        juce::Thread::sleep((int)std::max(10000.0, 3.0 * solveMs));  // the solve finishes; its result waits in the queue
        p->setStateInformation(withAbsorption.getData(), (int)withAbsorption.getSize());
        const auto until = juce::Time::getMillisecondCounterHiRes() + 60000.0;
        while (p->getTargetRT60State() == 1 && juce::Time::getMillisecondCounterHiRes() < until)
            juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        const int st = p->getTargetRT60State();
        const float absorption = p->apvts.getRawParameterValue("absorption")->load();
        std::printf("    restore after solve: state %d, absorption %.4f (restored 1.7)\n", st, absorption);
        check(st == 4 && std::abs(absorption - 1.7f) < 1e-3f, "D4-F2 restored Absorption survives a finished solve; the result is reported cancelled");
    }

    return fails == before ? 0 : 1;
}

}  // namespace r080d4test
