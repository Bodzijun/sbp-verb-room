#pragma once

namespace r070c1btest {

static double worstHighBandWindow(const std::vector<float>& samples) {
    constexpr int window = 240; // 5 ms at 48 kHz
    std::vector<double> energy;
    for (size_t start = 0; start + window <= samples.size(); start += window) {
        double sum = 0.;
        for (int bin = 20; bin <= 40; ++bin) {
            double re = 0., im = 0.;
            for (int i = 0; i < window; ++i) {
                const double phase = 2. * verb::kPi * bin * i / window;
                const double hann = .5 - .5 * std::cos(2. * verb::kPi * i / window);
                const double v = samples[start + i] * hann;
                re += v * std::cos(phase);
                im += v * std::sin(phase);
            }
            sum += re * re + im * im;
        }
        energy.push_back(sum);
    }
    double worst = 1.;
    for (size_t i = 1; i + 1 < energy.size(); ++i)
        worst = std::max(worst, energy[i] / std::max({energy[i - 1], energy[i + 1], 1e-28}));
    return 10. * std::log10(worst);
}

static int run() {
    const int failuresBefore = fails;
    E12PlayHead head;
    VerbProcessor p;
    r070c1test::prepare(p);
    p.loadSceneText(p4test::kScene, "R070-C1b corridor", true);
    check(waitReady(p, 90), "C1b processor loads the reference room");
    check(p.editScene([](verb::Scene& scene) {
        r070c1test::addStates(scene);
        const auto& original = scene.mats[(size_t)scene.walls.front().mat];
        auto& alternate = scene.mats.back();
        for (size_t i = 0; i < alternate.alpha.size(); ++i) alternate.alpha[i] = original.alpha[i] + .08;
        scene.stateAxes.front().minMs = 0.;
    }), "C1b processor installs a two-key state axis");
    setP(p, "mode", 1.0);
    setP(p, "mix", 100.0);
    setP(p, "soloTail", 1.0);
    setP(p, "s1path", .50);
    const auto source = p.getDisplayScene().sources.front().pos;
    verbp::MovementPath path;
    path.points = {{{source.x, source.y, source.z}}, {{source.x + .001, source.y, source.z}}};
    path.lfo.enabled = true;
    path.lfo.rateHz = 8.;
    path.lfo.depth = .35;
    check(p.setMovementPath(0, path), "C1b 8-Hz Path LFO on a 1-mm path");
    auto route = r070c3atest::makeConstStateRoute(0.);
    route.driver = verbp::ModDriver::PathPosition;
    route.curve.inputMax = route.curve.outputMax = 1.;
    check(p.setModulationRoutes({route}), "C1b routes LFO-driven Path Position to Scene State 1");
    const auto ready = [&] { return p.sceneStateTailStatus().phase == verb::StateTailPhase::Ready; };
    check(r070c1test::waitFor(p, ready, 30.), "C1b processor state bank ready");
    const auto engine = E9bAccess::engine(p);
    if (!engine) return 1;
    p.setPlayHead(&head);
    head.playing = true;

    constexpr int blockSize = 128;
    juce::AudioBuffer<float> buffer(2, blockSize);
    juce::MidiBuffer midi;
    const auto process = [&] {
        buffer.clear();
        for (int i = 0; i < blockSize; ++i) buffer.setSample(0, i, .05f * (float)std::sin(verb::kPi * i / 4.));
        stage2Process(p, buffer, midi);
        head.samples += blockSize;
    };
    for (int i = 0; i < 400; ++i) process();
    const auto measure = [&](bool step) {
        std::vector<float> output;
        output.reserve(900 * blockSize);
        double minX = 1., maxX = 0.;
        int mixBlocks = 0, silent = 0;
        const auto allocBefore = stage2AudioAllocations;
        for (int n = 0; n < 900; ++n) {
            if (step && n % 64 == 0) p.sceneStateParameter(0)->setValue((n / 64) % 2 ? 0.f : 1.f);
            process();
            const double x = p.effectiveSceneState();
            minX = std::min(minX, x); maxX = std::max(maxX, x);
            mixBlocks += engine->stateTailRender() == verb::StateTailRender::Mix;
            silent += buffer.getMagnitude(0, 0, blockSize) <= 1e-8f;
            const auto* channel = buffer.getReadPointer(0);
            output.insert(output.end(), channel, channel + blockSize);
        }
        const auto allocations = stage2AudioAllocations - allocBefore;
        const double hf = worstHighBandWindow(output);
        std::printf("C1b %s: x %.4f..%.4f mixed_host_blocks=%d silence=%d HF_4_8k_dB=%.4f allocations=%zu\n",
                    step ? "step" : "LFO", minX, maxX, mixBlocks, silent, hf, allocations);
        check(minX < .30 && maxX > .70 && mixBlocks > 10, step ? "C1b host steps reach both keys through mix" : "C1b LFO controls the live mix");
        check(allocations == 0 && silent == 0 && hf <= 6.02, step ? "C1b step stays audible and click-free with zero allocations"
                                                                : "C1b LFO stays audible and click-free with zero allocations");
    };
    measure(false);
    p.setModulationRoutes({});
    for (int i = 0; i < 40; ++i) process();
    measure(true);
    p.setPlayHead(nullptr);
    return fails != failuresBefore;
}

} // namespace r070c1btest
