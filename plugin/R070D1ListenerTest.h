#pragma once

#include "state_listener_fixture.hpp"

namespace r070d1test {

static int runMotionPreset(bool tail) {
    const int previousFailures = fails;
    const auto previousAllocations = stage2AudioAllocations;
    E12PlayHead clock;
    VerbProcessor source;
    r070c1test::prepare(source);
    source.setMotionTailEnabled(true);
    source.loadSceneText(verb::test::stateWallRoom, "R070-D1 treated walls", true);
    check(waitReady(source, 90), "D1 native Motion room loads");
    setP(source, "mode", 1.);
    setP(source, "mix", 100.);
    setP(source, "soloEarly", tail ? 0. : 1.);
    setP(source, "soloDirect", tail ? 0. : 1.);
    setP(source, "soloTail", tail ? 1. : 0.);
    const auto scene = source.getDisplayScene();
    verbp::PathShapeParams shape;
    shape.kind = verbp::PathShapeKind::Circle;
    shape.cx = scene.listenerPos.x - .8;
    shape.cy = scene.listenerPos.y;
    shape.z = scene.listenerPos.z;
    shape.radiusX = .8;
    shape.nodes = 16;
    auto path = verbp::generatePathShapeForRoom(shape, &scene, true).path;
    path.endless = true;
    path.endlessPeriodS = 1.25;
    check(source.setMovementPath(verbp::kListener, path), "D1 native Endless circle belongs to the listener");

    const auto render = [&](VerbProcessor& p, float x) {
        p.sceneStateParameter(0)->setValue(x);
        clock.samples = 0;
        clock.playing = true;
        p.setPlayHead(&clock);
        juce::AudioBuffer<float> buffer(2, 128);
        juce::MidiBuffer midi;
        for (int i = 0; i < 1000; ++i) {
            buffer.clear();
            stage2Process(p, buffer, midi);
            clock.samples += 128;
            if (i < 300 && i % 8 == 0) juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
        }
        const auto start = E9bAccess::hermiteEnd(p, verbp::kListener);
        std::vector<float> output;
        const int captureBlocks = tail ? 384 : 64;
        output.reserve(2u * 128 * captureBlocks);
        for (int i = 0; i < captureBlocks; ++i) {
            buffer.clear();
            if (i == 0) buffer.setSample(0, 0, 1.f);
            stage2Process(p, buffer, midi);
            for (int r = 0; r < 2; ++r) {
                const auto* samples = buffer.getReadPointer(r);
                output.insert(output.end(), samples, samples + 128);
            }
            clock.samples += 128;
        }
        const auto end = E9bAccess::hermiteEnd(p, verbp::kListener);
        const double traveled = std::hypot(start[0] - end[0], start[1] - end[1]);
        std::printf("D1 native listener displacement %.6f m with x=%.6f\n", traveled, p.effectiveSceneState());
        check(traveled > .2 && std::abs(p.effectiveSceneState() - x) < 1e-5,
              "D1 native impulse uses the moving listener and the requested x");
        p.setPlayHead(nullptr);
        return output;
    };
    auto warmedMotion = [](VerbProcessor& p) {
        return r070c1test::waitFor(p, [&] {
            const auto e = E9bAccess::engine(p);
            return e && e->motionStats().transitionsDone > 0
                && e->stateTailStatus().phase == verb::StateTailPhase::Ready;
        }, 30.);
    };
    check(warmedMotion(source), "D1 native Motion tail starts");
    const auto bright = render(source, 0.f), treated = render(source, 1.f);
    const double difference = p4test::maxDiff(bright, treated);
    std::printf("D1 native Motion wall IR endpoint peak difference %.9g FS\n", difference);
    check(difference > .001, tail ? "D3 native host parameter changes the moving room's tail"
                                  : "D1 native host parameter changes the moving room's early sound");

    constexpr float savedX = .73f;
    const auto before = render(source, savedX);
    const auto presetFile = juce::File::createTempFile(".verbroom");
    const bool saved = presetFile.replaceWithText(source.getRoomPresetText());
    VerbProcessor restored;
    r070c1test::prepare(restored);
    restored.setKeepRoutingEnabled(false);
    juce::String error;
    const bool loaded = saved && restored.loadRoomPresetText(presetFile.loadFileAsString(), error)
        && waitReady(restored, 90) && warmedMotion(restored);
    presetFile.deleteFile();
    const auto restoredScene = restored.getDisplayScene();
    check(loaded && restored.motionTailEnabled() && restored.getMovementPath(verbp::kListener) == path
          && restoredScene.stateAxes.size() == 1 && restoredScene.stateAxes.front().keys.size() == 3
          && restoredScene.stateAxes.front().keys.back().overrides.size() == 2
          && std::abs(restored.sceneStateParameter(0)->getValue() - savedX) < 1e-5,
          "D1 .verbroom reload keeps Motion, Endless, both targets and nonzero x");
    if (loaded) {
        const auto after = render(restored, savedX);
        const double errorFS = p4test::maxDiff(before, after);
        std::printf("D1 .verbroom moving impulse peak error %.9g FS\n", errorFS);
        check(std::isfinite(errorFS) && errorFS < 1e-5 && r070c2test::energy(after) > 1e-6,
              tail ? "D3 .verbroom reload reproduces the moving tail impulse"
                   : "D1 .verbroom reload reproduces the moving early impulse");
    }
    if (tail) {
        const auto allocations = stage2AudioAllocations - previousAllocations;
        std::printf("D3 native processBlock allocations=%zu\n", allocations);
        check(allocations == 0, "D3 moving Motion key tails allocate zero times in processBlock");
    }
    return fails != previousFailures;
}

static int run() { return runMotionPreset(false); }
static int runTail() { return runMotionPreset(true); }

} // namespace r070d1test
