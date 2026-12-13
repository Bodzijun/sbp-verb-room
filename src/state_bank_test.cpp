#include "state_test_support.hpp"

namespace {
void endpoints(const Scene& scene, const std::vector<Scene>& refs, EngineConfig cfg, const char* name) {
    const auto& keys = scene.stateAxes.front().keys;
    const auto start = Clock::now();
    Engine e(scene, cfg);
    const double baseMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    e.setSceneState(1.);
    e.runWorkerStep();
    const auto first = e.stateTailStatus();
    check(first.keys[0].ready && first.keys[keys.size() - 1].ready, "base and closest key ready first");
    if (keys.size() == 3)
        check(first.phase == StateTailPhase::Preparing && !first.keys[1].ready, "nearest unready key remains Preparing");
    const auto trace = Clock::now();
    drain(e);
    const auto status = e.stateTailStatus();
    const double totalMs = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    std::printf("%s base_ms=%.2f bank_ms=%.2f last_keys_ms=%.2f extra_MiB=%.4f\n", name, baseMs,
                totalMs - baseMs, std::chrono::duration<double, std::milli>(Clock::now() - trace).count(), status.extraMemoryMB);
    check(status.phase == StateTailPhase::Ready, name);

    for (size_t k = 0; k < keys.size(); ++k) {
        Engine reference(refs[k], cfg);
        const int blocks = (int)std::ceil((std::max(e.tailSeconds(), reference.tailSeconds()) + .25) * scene.sr / block);
        e.setSceneState(keys[k].pos);
        const auto model = impulse(e, 4, blocks);
        const auto golden = impulse(reference, 4, blocks);
        const bool audible = std::any_of(model.begin(), model.end(), [](float x) { return std::abs(x) > 1e-9f; });
        std::printf("%s key=%d x=%.2f tail_equal=%d hash=%016llx\n", name, keys[k].index, keys[k].pos,
                    byteEqual(model, golden), (unsigned long long)impulseHash(model));
        check(audible && byteEqual(model, golden), "key tail equals static impulse byte for byte");
        check(e.stateTailStatus().selectedKey == keys[k].index, "status uses authored key index");
        const auto early = impulse(e, 3, 25);
        const auto refEarly = impulse(reference, 3, 25);
        const Geo baseGeo(scene), refGeo(refs[k]);
        std::printf("%s key=%d early_equal=%d welds=%zu/%zu shells=%zu/%zu\n", name, keys[k].index,
                    byteEqual(early, refEarly), baseGeo.legWelds.size(), refGeo.legWelds.size(),
                    baseGeo.shells.size(), refGeo.shells.size());
        if (!k) {
            const auto a = e.tailDiagnostics(), b = reference.tailDiagnostics();
            check(a && b && a->rt60 == b->rt60 && a->physicalRT60 == b->physicalRT60, "diagnostics and Freeze RT60 from base only");
        }
        if (k + 1 < keys.size()) {
            Audio silence(e);
            silence.tick(e, blocks);
        }
    }
    const auto before = e.tailDiagnostics();
    e.runWorkerStep();
    check(e.tailDiagnostics() == before, "selecting non-base leaves base diagnostics publication alone");
}

void switches() {
    auto scene = smallRoom(5);
    Engine e(scene, config(true));
    e.setSoloMask(4);
    drain(e);
    Audio a(e);
    const auto bytes = e.stateTailStatus().extraMemoryMB;
    const int interval = 8 * block;
    std::vector<float> output;
    std::vector<int> swaps;
    unsigned rng = 54;
    bool audible = true;
    for (int b = 0; b < 8 * 103; ++b) {
        if (b >= 16 && b < 8 * 102 && b % 8 == 0) {
            const bool open = (b / 8 % 2) == 0;
            e.setSceneState(open ? 1. : 0.);
            swaps.push_back(b * block + block);
        }
        for (auto& row : a.in)
            for (auto& x : row) {
                rng = rng * 1664525u + 1013904223u;
                x = .06f * (float)(rng >> 16) / 65535.f - .03f;
            }
        a.tick(e);
        output.insert(output.end(), a.out[0].begin(), a.out[0].end());
        if (b >= 16)
            audible &= std::any_of(a.out[0].begin(), a.out[0].end(), [](float x) { return std::abs(x) > 1e-8f; });
    }
    double worst = 0.;
    for (int at : swaps) {
        const double before = bandEnergy(output, at - 240);
        const double after = bandEnergy(output, at + 512);
        for (int i : {0, 136, 272})
            worst = std::max(worst, bandEnergy(output, at + i) / std::max({before, after, 1e-28}));
    }
    std::printf("switches=%zu interval=%d HF_4_8k_worst_dB=%.3f allocations=%zu extra_MiB=%.4f\n",
                swaps.size(), interval, 10. * std::log10(worst), audioAllocations, bytes);
    check(swaps.size() == 100 && audible && worst < 4., "50 full cycles without silence or a >6 dB HF spike");
    check(e.stateTailStatus().extraMemoryMB == bytes && audioAllocations == 0, "constant bank memory and zero audio allocations");

    e.setSceneState(1.);
    a.tick(e, 3);
    e.setMotionTail(true);
    drainMotion(e);
    const auto motion = e.stateTailStatus();
    check(!motion.tailFixedInMotion && motion.selectedKey == 7 && motion.phase == StateTailPhase::Ready
          && motion.keys[0].ready && motion.keys[1].ready && motion.keys[2].ready,
          "Motion publishes all three photos and retains the selected key");
    for (auto& row : a.in) std::fill(row.begin(), row.end(), 0.f);
    a.tick(e, (int)std::ceil((e.tailSeconds() + .3) * scene.sr / block));
    e.setMotionTail(false);
    drain(e, 20);
    check(e.stateTailStatus().phase == StateTailPhase::Ready, "returning from Motion rebuilds the state bank");
    auto replacement = buildStateKeyScene(scene, 1, 0);
    check(e.setScene(replacement), "remove axis on the same engine");
    drain(e);
    a.tick(e, 4);
    e.runWorkerStep();
    check(e.stateTailStatus().keyCount == 0 && e.tailIsCurrent(), "axis removal retires the bank after the swap");
}

void bakePause() {
    const auto scene = smallRoom();
    const auto closed = buildStateKeyScene(scene, 1, 0);
    Engine e(closed, config(false));
    Audio a(e);
    const auto p = closed.sources.front().pos;
    BakedPath path;
    path.object = 0;
    path.poses = {{{p.x, p.y, p.z, 0.}}, {{p.x + 1., p.y, p.z, 0.}}};
    path.distance = {0., 1.};
    e.setBakedPaths({path});
    BakedTable table;
    const auto sig = e.bakeContentSignatures();
    table.contentSig = sig.empty() ? 0 : sig[0];
    table.estimator = kBakeEstimatorVersion;
    table.path = path;
    table.movingPaths = {path};
    table.sources = 1;
    table.receivers = e.numReceivers();
    table.groupSources = {0};
    table.staticPose = {closed.listenerPos.x, closed.listenerPos.y, closed.listenerPos.z, 0., p.x, p.y, p.z, 0.};
    table.patterns = {closed.sources.front().pattern};
    table.u = {0., 1.};
    table.energy.assign(2 * table.stride(), .01);
    table.amplitude.assign(table.energy.size(), .1);
    table.winEnergy.assign(2 * table.winStride(), .01);
    table.winAmplitude.assign(table.winEnergy.size(), .1);
    table.winEss.assign(table.winEnergy.size(), 40.);
    check(e.installBakedTables({table}), "existing valid Bake table installed");
    a.tick(e, 4);
    const auto used = e.bakeStats().lookups;
    check(used > 0 && e.setScene(scene), "Bake used before assigning states");
    e.requestPathBake();
    e.armRecordedPass();
    e.recordPassAudio(true);
    drain(e);
    check(!e.installBakedTables({table}) && e.bakedTableSnapshot() && e.bakeStats().lookups == used,
          "paused Bake preserves the table but blocks installation and lookup");
    check(e.bakeStats().waitReason == Engine::BakeStats::sceneStatesPaused && e.recordedPassStats().state == 0,
          "paused Bake blocks generation and DAW pass capture");
    check(e.setScene(closed), "remove states for Bake restore");
    for (int i = 0; i < 12; ++i) { e.runWorkerStep(); a.tick(e, 2); }
    const auto resumed = e.bakeStats();
    check(resumed.state == Engine::BakeState::Baked && resumed.lookups > used, "same Bake table resumes without retracing");
}

void memoryLimit(int sources, int receivers, bool shared) {
    auto scene = smallRoom(sources, receivers);
    scene.sr = 96000.;
    scene.length = shared ? 11.4 : 5.6;
    auto cfg = config(shared);
    const auto start = Clock::now();
    Engine e(scene, cfg);
    e.setSceneState(1.);
    drain(e);
    const auto status = e.stateTailStatus();
    std::printf("budget S=%d R=%d shared=%d sr=%.0f phase=%d reason=%s resident_MiB=%.4f seconds=%.2f\n",
                sources, receivers, shared, scene.sr, (int)status.phase, status.reasonCode, status.extraMemoryMB,
                std::chrono::duration<double>(Clock::now() - start).count());
    check(status.phase == StateTailPhase::Unavailable && std::strcmp(status.reasonCode, "state-memory-budget") == 0
          && status.keys[0].ready && status.extraMemoryMB < 256., "memory preflight keeps the nearest ready key within budget");
    check(status.selectedKey == (shared ? 7 : 0), "budget fallback selects the closest resident key");
}

void liveCancellation() {
    auto scene = smallRoom();
    auto cfg = config(false, 75000);
    cfg.tailThread = true;
    cfg.manualWorker = false;
    const auto start = Clock::now();
    for (bool removeAxis : {true, false}) {
        Engine e(scene, cfg);
        e.setSceneState(1.);
        Audio a(e);
        const auto deadline = Clock::now() + std::chrono::seconds(5);
        while (Clock::now() < deadline && !e.stateTailStatus().keys[0].ready) {
            a.tick(e);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        check(e.stateTailStatus().keys[0].ready, "live worker enters state preparation");
        if (removeAxis) {
            auto edited = scene;
            removeStateKey(edited, 1, 7);
            check(e.setScene(edited), "remove key during live preparation");
            check(e.setScene(buildStateKeyScene(scene, 1, 0)), "replace scene during live preparation");
            a.tick(e, 5);
            check(e.stateTailStatus().keyCount == 0, "no stale keys after live replacement");
        }
    }
    std::printf("live_cancel_and_destroy_seconds=%.3f\n", std::chrono::duration<double>(Clock::now() - start).count());
}

void steadyCpu(int sources, int receivers, double rate, int size) {
    auto scene = smallRoom(sources, receivers);
    scene.sr = rate;
    const auto cfg = config(true);
    auto lastScene = buildStateKeyScene(scene, 1, 7);
    Engine bank(scene, cfg), reference(lastScene, cfg);
    bank.setSceneState(1.);
    drain(bank);
    Audio a(bank, size), b(reference, size);
    for (size_t s = 0; s < a.in.size(); ++s)
        for (int i = 0; i < size; ++i)
            a.in[s][(size_t)i] = b.in[s][(size_t)i] = .0125f * (float)std::sin(.7 * s + .4 * i);
    const int warm = (int)std::ceil(2. * rate / size);
    a.tick(bank, warm);
    b.tick(reference, warm);
    bank.resetTailWorkStats();
    reference.resetTailWorkStats();
    std::vector<double> with, baseline;
    const int count = 500;
    with.reserve(count);
    baseline.reserve(count);
    const auto measure = [](Audio& audio, Engine& e) {
        const auto start = Clock::now();
        audio.tick(e);
        return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    };
    for (int i = 0; i < count; ++i) {
        if (i & 1) with.push_back(measure(a, bank));
        baseline.push_back(measure(b, reference));
        if (!(i & 1)) with.push_back(measure(a, bank));
    }
    const auto aggregate = [](std::vector<double>& times) {
        std::sort(times.begin(), times.end());
        double sum = 0.;
        for (double duration : times) sum += duration;
        return std::pair<double, double>{sum / times.size(), times[times.size() * 99 / 100]};
    };
    const auto [baseMean, baseP99] = aggregate(baseline);
    const auto [bankMean, bankP99] = aggregate(with);
    const auto baseWork = reference.tailWorkStats(), bankWork = bank.tailWorkStats();
    std::printf("CPU S=%d R=%d sr=%.0f block=%d mean_us=%.2f/%.2f p99_us=%.2f/%.2f diff_pct=%.3f MAC=%llu/%llu\n",
                sources, receivers, rate, size, baseMean, bankMean, baseP99, bankP99,
                100. * (bankMean / baseMean - 1.), (unsigned long long)baseWork.totalParts, (unsigned long long)bankWork.totalParts);
    check(bank.stateTailStatus().selectedKey == 7 && baseWork.totalParts == bankWork.totalParts,
          "stationary x uses the static tail's partition work");
}

void t0() {
    for (const auto& name : {std::string("S1"), std::string("S2"), std::string("S4")}) {
        std::vector<Scene> refs;
        const auto scene = loadT0States(name, refs);
        endpoints(scene, refs, config(false, scene.rays), name.c_str());
    }
}
} // namespace

int main(int argc, char** argv) try {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && std::strcmp(argv[1], "--t0") == 0) {
        t0();
    } else if (argc > 1 && std::strcmp(argv[1], "--wide") == 0) {
        memoryLimit(64, 16, true);
    } else if (argc > 1 && std::strcmp(argv[1], "--cpu") == 0) {
        steadyCpu(16, 2, 48000., 128);
        steadyCpu(64, 2, 48000., 512);
        steadyCpu(64, 16, 96000., 128);
    } else {
        for (int sources : {1, 5}) {
            auto scene = smallRoom(sources);
            auto cfg = config(sources > 4);
            if (cfg.sharedTail) {
                cfg.groups = 2;
                cfg.sourceGroups = {0, 1, 0, 0, 1};
            }
            std::vector<Scene> refs;
            for (const auto& key : scene.stateAxes.front().keys)
                refs.push_back(buildStateKeyScene(scene, 1, key.index));
            endpoints(scene, refs, cfg, cfg.sharedTail ? "shared / two stems" : "per-source");
        }
        switches();
        bakePause();
        memoryLimit(4, 16, false);
        liveCancellation();
    }
    check(audioAllocations == 0, "zero audio thread allocations");
    std::printf("state_bank %d/%d passed\n", checks - failures, checks);
    return failures ? 1 : 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "state_bank: %s\n", e.what());
    return 1;
}
