#include "state_test_support.hpp"

namespace {
constexpr double maxMixError = 1e-5; // -100 dBFS

void tone(Audio& audio, double level = .035) {
    for (size_t s = 0; s < audio.in.size(); ++s)
        for (size_t i = 0; i < audio.in[s].size(); ++i)
            audio.in[s][i] = (float)(level * std::sin((kPi / 4.) * i + .31 * s));
}

bool audible(const Audio& audio) {
    return std::any_of(audio.out[0].begin(), audio.out[0].end(), [](float v) { return std::abs(v) > 1e-8f; });
}

double impulseCorrelation(const std::vector<float>& a, const std::vector<float>& b) {
    double aa = 0., bb = 0., ab = 0.;
    for (size_t i = 0; i < a.size(); ++i) {
        aa += double(a[i]) * a[i]; bb += double(b[i]) * b[i]; ab += double(a[i]) * b[i];
    }
    return std::clamp(ab / std::sqrt(aa * bb), 0., 1.);
}

void t0Mix() {
    for (const std::string name : {"S1", "S2", "S4"}) {
        std::vector<Scene> refs;
        const auto scene = loadT0States(name, refs);
        const auto cfg = config(false, scene.rays);
        Engine engine(scene, cfg);
        drain(engine);
        check(engine.stateTailStatus().phase == StateTailPhase::Ready, "T0 pair spectra ready");
        std::vector<std::unique_ptr<Engine>> reference;
        double length = engine.tailSeconds();
        for (const auto& sceneRef : refs) {
            reference.push_back(std::make_unique<Engine>(sceneRef, cfg));
            length = std::max(length, reference.back()->tailSeconds());
        }
        const int blocks = (int)std::ceil((length + .30) * scene.sr / block);
        std::vector<std::vector<float>> gold;
        for (auto& key : reference) gold.push_back(impulse(*key, 4, blocks));
        for (double x : {.25, .50, .75}) {
            const auto pair = evaluateStateAxis(scene.stateAxes.front(), x);
            const auto& a = gold[(size_t)pair.keyA];
            const auto& b = gold[(size_t)pair.keyB];
            const double rho = impulseCorrelation(a, b);
            const double wA = pair.weightA, wB = pair.weightB;
            const double norm = std::sqrt(wA * wA + wB * wB + 2. * rho * wA * wB);
            engine.setSceneState(x);
            const auto actual = impulse(engine, 4, blocks);
            double worst = 0.;
            for (size_t i = 0; i < actual.size(); ++i)
                worst = std::max(worst, std::abs(actual[i] - (wA * a[i] + wB * b[i]) / norm));
            std::printf("%s x=%.2f rho=%.6f mix_max_FS=%.9g\n", name.c_str(), x, rho, worst);
            const bool endpoint = pair.weightA == 0. || pair.weightB == 0.;
            const auto expected = endpoint ? StateTailRender::Key : StateTailRender::Mix;
            check(worst <= maxMixError && engine.stateTailRender() == expected, "T0 output matches independent time-domain mix");
        }
    }
}

void collapse(bool shared) {
    auto scene = smallRoom(shared ? 5 : 1);
    auto cfg = config(shared);
    if (shared) { cfg.groups = 2; cfg.sourceGroups = {0, 1, 0, 1, 0}; }
    Engine test(scene, cfg), dual(scene, cfg);
    for (auto* engine : {&test, &dual}) { engine->setSoloMask(4); engine->setSceneState(.63); drain(*engine); }

    Audio a(test), b(dual);
    tone(a); tone(b);
    a.tick(test, 6); b.tick(dual, 6);
    const double originalMemory = test.stateTailStatus().extraMemoryMB;
    const int traces = test.tailRefreshCount();
    test.runWorkerStep(); // under 100 ms of unchanged audio weights
    a.tick(test); b.tick(dual);
    check(test.stateTailRender() == StateTailRender::Mix && test.stateTailStatus().extraMemoryMB == originalMemory,
          "no collapse within the first 100 ms");
    a.tick(test, 16); b.tick(dual, 16);
    test.runWorkerStep();
    check(test.stateTailStatus().phase == StateTailPhase::Ready && test.tailRefreshCount() == traces,
          "collapsed spectrum is built without tracing or changing readiness");
    double error = 0.;
    for (int step = 0; step < 64; ++step) {
        a.tick(test); b.tick(dual);
        for (size_t r = 0; r < a.out.size(); ++r)
            for (int i = 0; i < block; ++i)
                error = std::max(error, std::abs(double(a.out[r][(size_t)i]) - b.out[r][(size_t)i]));
    }
    const auto bytes = test.stateTailStatus().extraMemoryMB;
    std::printf("collapse shared=%d max_FS=%.9g peak_dBFS=%.3f extra_MiB=%.4f bank_MiB=%.4f\n",
                shared, error, 20. * std::log10(std::max(1e-30, error)), bytes, originalMemory);
    check(test.stateTailRender() == StateTailRender::Collapsed && dual.stateTailRender() == StateTailRender::Mix
          && error <= maxMixError && bytes > originalMemory && bytes < 256., "collapsed and dual convolution agree");

    if (shared) {
        double maxBytes[2]{};
        bool streaming = true;
        for (int step = 0; step < 100; ++step) {
            const int side = step % 2;
            test.setSceneState(side ? .63 : .18);
            a.tick(test, 3);
            streaming &= test.stateTailRender() == StateTailRender::Mix && audible(a);
            test.runWorkerStep();
            a.tick(test, 13);
            test.runWorkerStep();
            a.tick(test, 2);
            streaming &= test.stateTailRender() == StateTailRender::Collapsed && audible(a);
            const double resident = test.stateTailStatus().extraMemoryMB;
            if (step < 2) maxBytes[side] = resident;
            streaming &= resident == maxBytes[side] && resident <= 256.;
        }
        std::printf("50 collapse cycles: bank_MiB=%.4f pair1_MiB=%.4f pair2_MiB=%.4f\n", originalMemory, maxBytes[0], maxBytes[1]);
        check(streaming, "50 collapse and uncollapse cycles preserve output and bound memory");

        test.setSceneState(.18);
        a.tick(test, 16);
        test.runWorkerStep(); // queue collapse, then edit before the audio thread takes it
        removeStateKey(scene, 1, 4);
        check(test.setScene(scene), "remove a key while a collapsed spectrum is pending");
        a.tick(test, 4);
        drain(test);
        a.tick(test, 4);
        check(test.stateTailStatus().keyCount == 2 && audible(a), "replacement bank survives old collapse retirement");
        scene.stateAxes.clear();
        check(test.setScene(scene), "remove axis during the live mix");
        a.tick(test, 4);
        test.runWorkerStep();
        a.tick(test, 4);
        check(test.stateTailStatus().keyCount == 0 && audible(a), "axis removed without muting the tail");
    }
}

void continuity() {
    auto scene = smallRoom(5);
    Engine engine(scene, config(true));
    engine.setSoloMask(4);
    drain(engine);
    Audio a(engine);
    tone(a);
    a.tick(engine, 190);
    auto previous = a.out[0];
    double worst = 0.;
    bool streaming = true;
    for (int i = 0; i <= 320; ++i) {
        engine.setSceneState((i <= 160 ? i : 320 - i) / 160.);
        a.tick(engine);
        for (int j = 0; j < block; ++j)
            worst = std::max(worst, std::abs(double(a.out[0][(size_t)j]) - previous[(size_t)j]));
        std::copy(a.out[0].begin(), a.out[0].end(), previous.begin());
        streaming &= audible(a);
    }
    std::printf("slow sweep: peak block delta=%.9g FS (-50 dBFS limit)\n", worst);
    check(streaming && worst <= std::pow(10., -50. / 20.), "slow sweep traverses both pairs without a block jump");
}

void handovers(bool shared) {
    auto scene = smallRoom(shared ? 5 : 1);
    auto cfg = config(shared);
    cfg.motionMode = 2;
    cfg.motionSettleSec = .02;
    cfg.motionFadeSec = .025;
    Engine engine(scene, cfg);
    engine.setSoloMask(4);
    engine.setSceneState(.72);
    drain(engine);
    Audio a(engine);
    tone(a);
    a.tick(engine, 12);
    check(engine.stateTailRender() == StateTailRender::Mix, "a pair is active before regular tail publications");
    const auto initial = engine.motionStats();
    engine.setDecayMultipliers(.98, .98, .98);
    engine.runWorkerStep();
    bool noSilence = true, noMixDuringFade = true;
    for (int i = 0; i < 9; ++i) {
        const auto before = engine.motionStats().legacySwaps;
        engine.setSceneState(i % 2 ? .72 : .78);
        a.tick(engine);
        if (engine.motionStats().legacySwaps != before)
            noMixDuringFade &= engine.stateTailRender() == StateTailRender::Transition;
        noSilence &= audible(a);
        engine.runWorkerStep();
    }
    check(noMixDuringFade && engine.motionStats().legacySwaps > initial.legacySwaps, "legacy and pre-sliced pending swaps run without mix");
    drain(engine);
    a.tick(engine, 6);
    engine.setSourcePosition(0, scene.sources[0].pos.x + .12, scene.sources[0].pos.y, scene.sources[0].pos.z);
    a.tick(engine, 2);
    engine.runWorkerStep();
    a.tick(engine, 4);
    engine.runWorkerStep();
    const auto threshold = engine.motionStats().transitionsStarted;
    bool seen = false, blocked = true;
    for (int i = 0; i < 220; ++i) {
        engine.setSceneState(i % 2 ? .67 : .82);
        a.tick(engine);
        const auto s = engine.motionStats();
        noSilence &= audible(a);
        if (s.transitionsStarted > initial.transitionsStarted && s.transitionsDone < s.transitionsStarted) {
            seen = true;
            blocked &= engine.stateTailRender() == StateTailRender::Transition;
        }
        if (seen && s.transitionsDone >= s.transitionsStarted) break;
        if (i % 4 == 0) engine.runWorkerStep();
    }
    const auto last = engine.motionStats();
    std::printf("handover shared=%d entry=%llu start=%llu done=%llu legacy=%llu\n", shared, threshold,
                last.transitionsStarted, last.transitionsDone, last.legacySwaps);
    check(seen && blocked && last.transitionsDone >= last.transitionsStarted && noSilence, "moving x through causal settle leaves only the base transition");
    drain(engine);
    a.tick(engine, 5);
    check(engine.stateTailRender() == StateTailRender::Mix, "mix resumes after settle");
    engine.setMotionTail(true);
    drainMotion(engine);
    engine.setSceneState(.77);
    a.tick(engine, 4);
    const auto status = engine.stateTailStatus();
    check(!status.tailFixedInMotion && status.selectedKey != 0 && status.phase == StateTailPhase::Ready
          && engine.stateTailRender() == StateTailRender::Mix,
          "Motion mixes the ready key photos after the Physics handover");
}

void collapseBudget() {
    auto scene = smallRoom(64, 16);
    scene.sr = 96000.;
    scene.length = 9.;
    Engine engine(scene, config(true));
    engine.setSceneState(.75);
    drain(engine);
    Audio a(engine);
    a.tick(engine, 28);
    const auto before = engine.stateTailStatus().extraMemoryMB;
    engine.runWorkerStep();
    a.tick(engine, 3);
    const auto status = engine.stateTailStatus();
    std::printf("budget ready_pair_MiB=%.4f after_attempt_MiB=%.4f\n", before, status.extraMemoryMB);
    check(status.phase == StateTailPhase::Ready && engine.stateTailRender() == StateTailRender::Mix
          && status.extraMemoryMB == before && before < 256., "collapse refuses to exceed the bank budget");
}

void cpu(int sources, int receivers, double sr, int size) {
    auto scene = smallRoom(sources, receivers);
    scene.sr = sr;
    const auto cfg = config(true);
    Engine single(buildStateKeyScene(scene, 1, 7), cfg), dual(scene, cfg), collapsed(scene, cfg);
    for (auto* e : {&dual, &collapsed}) { e->setSceneState(.72); drain(*e); }
    Audio a(single, size), b(dual, size), c(collapsed, size);
    tone(a); tone(b); tone(c);
    const auto warm = (int)std::ceil(2. * sr / size);
    a.tick(single, warm); b.tick(dual, warm); c.tick(collapsed, warm);
    collapsed.runWorkerStep();
    c.tick(collapsed, 8);
    const std::array<Engine*, 3> engines{{&single, &dual, &collapsed}};
    const std::array<Audio*, 3> audio{{&a, &b, &c}};
    std::array<std::vector<double>, 3> times;
    for (auto* e : engines) e->resetTailWorkStats();
    for (int i = 0; i < 500; ++i) for (int j = 0; j < 3; ++j) {
        const int k = (i + j) % 3;
        const auto begin = Clock::now();
        audio[(size_t)k]->tick(*engines[(size_t)k]);
        times[(size_t)k].push_back(std::chrono::duration<double, std::micro>(Clock::now() - begin).count());
    }
    std::printf("CPU S=%d R=%d sr=%.0f block=%d budget_us=%.2f", sources, receivers, sr, size, 1e6 * size / sr);
    for (size_t i = 0; i < engines.size(); ++i) {
        auto& ts = times[i];
        double sum = 0.;
        for (double t : ts) sum += t;
        std::sort(ts.begin(), ts.end());
        std::printf(" %s mean_us=%.2f p99_us=%.2f MAC=%llu", i == 0 ? "static" : i == 1 ? "dual" : "collapsed",
                    sum / ts.size(), ts[ts.size() * 99 / 100], (unsigned long long)engines[i]->tailWorkStats().totalParts);
    }
    std::printf("\n");
    const auto one = single.tailWorkStats().totalParts, two = dual.tailWorkStats().totalParts, merged = collapsed.tailWorkStats().totalParts;
    check(dual.stateTailRender() == StateTailRender::Mix && collapsed.stateTailRender() == StateTailRender::Collapsed
          && merged == one && two > merged && two <= 2 * merged, "two convolutions before collapse, one after");
}
} // namespace

int main(int argc, char** argv) try {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--t0") t0Mix();
    else if (mode == "--wide") collapseBudget();
    else if (mode == "--cpu") {
        cpu(16, 2, 48000., 128);
        cpu(64, 2, 48000., 512);
        cpu(64, 16, 96000., 128);
    } else {
        collapse(false);
        collapse(true);
        continuity();
        handovers(false);
        handovers(true);
    }
    check(audioAllocations == 0, "zero audio-thread allocations");
    std::printf("state_mix %d/%d passed\n", checks - failures, checks);
    return failures ? 1 : 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "state_mix: %s\n", e.what());
    return 1;
}
