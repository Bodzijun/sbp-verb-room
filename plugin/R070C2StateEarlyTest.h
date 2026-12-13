#pragma once

#include "state_early_fixture.hpp"

namespace r070c2test {

static std::vector<float> earlyImpulse(VerbProcessor& p) {
    constexpr int size = 128;
    juce::AudioBuffer<float> buffer(2, size);
    juce::MidiBuffer midi;
    for (int i = 0; i < 400; ++i) {
        buffer.clear();
        stage2Process(p, buffer, midi);
    }
    std::vector<float> result;
    result.reserve(2 * 64 * size);
    for (int i = 0; i < 64; ++i) {
        buffer.clear();
        if (i == 0) buffer.setSample(0, 0, 1.f);
        stage2Process(p, buffer, midi);
        for (int r = 0; r < 2; ++r) {
            const auto* channel = buffer.getReadPointer(r);
            result.insert(result.end(), channel, channel + size);
        }
    }
    return result;
}

static double energy(const std::vector<float>& data) {
    double result = 0.;
    for (float f : data) result += double(f) * f;
    return result;
}

static int run() {
    const int failuresBefore = fails;
    E12PlayHead head;
    VerbProcessor p;
    r070c1test::prepare(p);
    p.loadSceneText(verb::test::stateDoorRoom, "R070-C2 Studio Door", true);
    check(waitReady(p, 90), "C2 processor loads the two rooms");
    const auto ready = [](const VerbProcessor& proc) {
        const auto status = proc.sceneStateTailStatus();
        return status.keyCount == 2 && status.phase == verb::StateTailPhase::Ready;
    };
    check(r070c1test::waitFor(p, [&] { return ready(p); }, 40.), "C2 processor publishes joint key readiness");
    if (!ready(p)) return 1;
    setP(p, "mode", 1.);
    setP(p, "mix", 100.);
    setP(p, "soloDirect", 1.);
    setP(p, "soloEarly", 1.);
    p.sceneStateParameter(0)->setValue(0.f);
    const auto closed = earlyImpulse(p);
    p.sceneStateParameter(0)->setValue(1.f);
    const auto open = earlyImpulse(p);
    const double change = 10. * std::log10(energy(open) / energy(closed));
    std::printf("C2 native aperture ER change_dB=%.6f\n", change);
    check(change > 6., "C2 native automation opens the direct and reflected sound");

    const auto source = p.getDisplayScene().sources.front().pos;
    verbp::MovementPath path;
    path.points = {{{source.x, source.y, source.z}}, {{source.x + .001, source.y, source.z}}};
    path.lfo.enabled = true;
    path.lfo.rateHz = 8.;
    path.lfo.depth = .42;
    check(p.setMovementPath(0, path), "C2 native Path LFO at 8 Hz");
    setP(p, "s1path", .5);
    p.sceneStateParameter(0)->setValue(0.f);
    auto route = r070c3atest::makeConstStateRoute(0.);
    route.driver = verbp::ModDriver::PathPosition;
    route.curve.inputMax = route.curve.outputMax = 1.;
    check(p.setModulationRoutes({route}), "C2 Path Position route drives Scene State");
    p.setPlayHead(&head);
    head.playing = true;

    constexpr int size = 128;
    juce::AudioBuffer<float> buffer(2, size);
    juce::MidiBuffer midi;
    const auto process = [&] {
        buffer.clear();
        for (int i = 0; i < size; ++i) {
            const auto n = head.samples + i;
            const auto tone = .05 * std::sin(2. * verb::kPi * (n % 48) / 48.)
                + .012 * std::sin(2. * verb::kPi * (n % 8) / 8.);
            buffer.setSample(0, i, (float)tone);
        }
        stage2Process(p, buffer, midi);
        head.samples += size;
    };
    for (int i = 0; i < 400; ++i) process();
    for (bool step : {false, true}) {
        if (step) {
            p.setModulationRoutes({});
            path.lfo.enabled = false;
            p.setMovementPath(0, path);
            for (int i = 0; i < 80; ++i) process();
        }
        std::vector<float> samples;
        samples.reserve(900 * size);
        int silent = 0;
        double xMin = 1., xMax = 0.;
        float peakMin = 1.f, peakMax = 0.f;
        const auto allocBefore = stage2AudioAllocations;
        for (int block = 0; block < 900; ++block) {
            if (step && block % 64 == 0) p.sceneStateParameter(0)->setValue((float)((block / 64) % 2));
            process();
            const double x = p.effectiveSceneState();
            xMin = std::min(xMin, x);
            xMax = std::max(xMax, x);
            const float peak = buffer.getMagnitude(0, 0, size);
            peakMin = std::min(peakMin, peak);
            peakMax = std::max(peakMax, peak);
            silent += peak < 1e-8f;
            const auto* channel = buffer.getReadPointer(0);
            samples.insert(samples.end(), channel, channel + size);
        }
        const auto allocations = stage2AudioAllocations - allocBefore;
        const double hf = r070c1btest::worstHighBandWindow(samples);
        std::printf("C2 native %s x=%.6f..%.6f peak=%.6g..%.6g HF_4_8k_dB=%.6f silent=%d alloc=%zu\n",
                    step ? "step" : "Path LFO", xMin, xMax, peakMin, peakMax, hf, silent, allocations);
        check(xMin < .3 && xMax > .7 && peakMax > 1.3f * peakMin,
              step ? "C2 stepped host x changes the early signal" : "C2 Path LFO x changes the early signal");
        check(silent == 0 && hf <= 4.827 && allocations == 0,
              step ? "C2 native steps stay audible and allocation-free" : "C2 native LFO stays audible and allocation-free");
    }
    p.setPlayHead(nullptr);
    p.sceneStateParameter(0)->setValue(.63f);
    const auto before = earlyImpulse(p);
    const auto preset = p.getRoomPresetText();
    VerbProcessor q;
    r070c1test::prepare(q);
    q.setKeepRoutingEnabled(false);
    juce::String error;
    const bool loaded = q.loadRoomPresetText(preset, error) && waitReady(q, 90)
        && r070c1test::waitFor(q, [&] { return ready(q); }, 40.);
    check(loaded, "C2 .verbroom reload prepares both early keys");
    if (loaded) {
        const auto after = earlyImpulse(q);
        const double delta = p4test::maxDiff(before, after);
        std::printf("C2 .verbroom x=%.6f max_error_FS=%.9g\n", q.effectiveSceneState(), delta);
        check(std::abs(q.effectiveSceneState() - .63) < 1e-5 && delta <= 1e-6 && energy(after) > 1e-8,
              "C2 .verbroom reproduces the mixed early impulse");
    }
    return fails != failuresBefore;
}
} // namespace r070c2test
