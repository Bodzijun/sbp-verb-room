// R080-D3: deterministic hash of the audio output DURING a Motion bank handover (old keyed generation -> new
// keyed generation) in the AmbiX1 door room of D6 (two material keys, two spatial anchors per generation).
// The worker runs synchronously (manualWorker), the input is a fixed LCG noise, the listener and the state axis
// move as a function of the block index, so every engine run produces the same samples.
//
//   motion_handover_hash_test                         hashes before / during / after the handover (CI check)
//   motion_handover_hash_test --hash [frames]         hashes only (prints, no reference comparison)
//   motion_handover_hash_test --time <cpu> <cycles> <csv> [frames]
//                                                     wall time of every Engine::process() call (bench, no checks)
#include "RoomLibrary.h"
#include "state_test_support.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#ifdef _WIN32
#include "bake_diagnostics.hpp"
#endif

namespace {

constexpr int kRate = 48000;
int gFrames = 256;  // host callback (frames): 256 as in D6; an optional last argument (128: one tail slice per callback)

Scene studioRoom() {
    std::istringstream input(verbp::studioDoorStatesRoom().text);
    auto scene = parseScene(input, "Studio door with two sources");
    auto control = scene.sources.front();
    control.name = "Control";
    control.pos = {3.35, 1.55, 1.5};
    control.azimuthDeg = 90.;
    scene.sources.insert(scene.sources.begin(), control);
    return scene;
}

// Same room as motion_ambix_test.inc (r070_d6_ambix_*).
Scene doorRoom(Layout layout) {
    auto scene = studioRoom();
    scene.sr = kRate;
    constexpr std::array<Vec3, 5> locations{{{3.35, 1.55, 1.5}, {2.7, 8.4, 1.5}, {2.6, 4.1, .3},
                                             {2.1, 7.1, 1.5}, {3.7, 2.1, 1.5}}};
    scene.sources.resize(locations.size(), scene.sources.front());
    for (size_t i = 0; i < locations.size(); ++i) scene.sources[i].pos = locations[i];
    scene.sources[1].directivity = findBuiltinDirectivity("voice_mouth_sphere_model");
    scene.sources[1].instrumentAmount = 1.;
    for (size_t i = 1; i < locations.size(); ++i) {
        auto point = scene.sources[i];
        point.pos.x += .27;
        scene.sources.push_back(std::move(point));
    }
    scene.receivers = makeReceiverArray(layout, scene.listenerPos, .1);
    return scene;
}

EngineConfig doorConfig() {
    auto cfg = config(true, 8000);
    cfg.tailThread = true;
    cfg.motionTail = true;
    cfg.maxEarlyDelaySec = .4;
    cfg.motionCallbackFrames = gFrames;
    return cfg;
}

bool keysReady(const Engine& engine) {
    const auto status = engine.stateTailStatus();
    return status.phase == StateTailPhase::Ready && status.keyCount == 2 && status.keys[0].ready
        && status.keys[1].ready && status.motionAnchorCount == 2;
}

struct Fnv {
    uint64_t value = 14695981039346656037ull;
    void add(const std::vector<std::vector<float>>& rows) {
        for (const auto& row : rows) {
            const auto* bytes = reinterpret_cast<const unsigned char*>(row.data());
            for (size_t i = 0; i < row.size() * sizeof(float); ++i) {
                value ^= bytes[i];
                value *= 1099511628211ull;
            }
        }
    }
};

enum Phase { Steady = 0, Waiting = 1, During = 2, After = 3 };

struct Result {
    bool ok = true;
    uint64_t before = 0, during = 0, after = 0;   // hashes of the output per phase, all cycles
    int duringBlocks = 0, handovers = 0;
    std::vector<int> cycle, phase, index;          // per timed callback
    std::vector<double> micros;
};

// One engine run: `cycles` scene edits, each published as a new keyed Motion generation and crossfaded in.
Result runScenario(int cycles, bool timed) {
    Result result;
    const auto room = doorRoom(Layout::AmbiX1);
    auto edited = room;
    edited.mats[(size_t)edited.floorMat].alpha[0] += .02;
    Engine engine(room, doorConfig());
    drainMotion(engine);
    if (!keysReady(engine)) {
        std::printf("AmbiX1 door keys not ready\n");
        result.ok = false;
        return result;
    }
    Audio audio(engine, gFrames);
    uint32_t seed = 2431;
    long long g = 0;
    Fnv before, during, after;
    const auto drive = [&] {
        engine.setListener(3., 5. + .45 * std::sin(.016 * (double)g), 1.4, std::remainder(3.84 * (double)g, 360.));
        engine.setSceneState(.5 + .45 * std::sin(.026 * (double)g));
        for (auto& row : audio.in)
            for (auto& sample : row) {
                seed = 1664525u * seed + 1013904223u;
                sample = .18f * (float)(seed >> 16) / 65535.f - .09f;
            }
    };
    const auto tick = [&](int cycle, Phase phase) {
        drive();
        const auto start = Clock::now();
        audio.tick(engine);
        const double us = std::chrono::duration<double, std::micro>(Clock::now() - start).count();
        if (timed) {
            result.cycle.push_back(cycle);
            result.phase.push_back((int)phase);
            result.index.push_back((int)g);
            result.micros.push_back(us);
        }
        ++g;
    };
    for (int b = 0; b < 256; ++b) tick(-1, Steady);
    for (int c = 0; c < cycles && result.ok; ++c) {
        // Settle: finish every pending worker job (untimed blocks), then a steady stretch before the edit.
        for (int i = 0; i < 64; ++i) {
            engine.runWorkerStep();
            tick(-1, Steady);
            const auto stats = engine.motionStats();
            if (engine.motionTailState() == Engine::MotionTailState::Ready
                && stats.transitionsDone == stats.transitionsStarted && keysReady(engine)) break;
        }
        for (int b = 0; b < 64; ++b) {
            tick(c, Steady);
            before.add(audio.out);
        }
        const auto startStats = engine.motionStats();
        if (!engine.setScene(c % 2 == 0 ? edited : room)) {
            std::printf("setScene failed\n");
            result.ok = false;
            break;
        }
        bool started = false, finished = false;
        int sinceDone = 0;
        for (int b = 0; b < 20000 && sinceDone < 64; ++b) {
            const auto renderBefore = engine.stateTailRender();
            const Phase phase = finished ? After : started ? During : Waiting;
            tick(c, phase);
            const auto stats = engine.motionStats();
            const bool transition = renderBefore == StateTailRender::Transition
                || engine.stateTailRender() == StateTailRender::Transition;
            if (!started && transition) started = true;
            if (started && !finished && stats.transitionsDone > startStats.transitionsDone && !transition) finished = true;
            if (transition || (started && !finished)) {
                during.add(audio.out);
                ++result.duringBlocks;
                if (timed) result.phase.back() = During;
            } else if (finished) {
                after.add(audio.out);
                ++sinceDone;
            } else {
                before.add(audio.out);
                if (b % 4 == 3) engine.runWorkerStep();
            }
        }
        if (!finished) {
            std::printf("cycle %d: the keyed generation was not crossfaded in (started=%d)\n", c, (int)started);
            result.ok = false;
            break;
        }
        ++result.handovers;
    }
    result.before = before.value;
    result.during = during.value;
    result.after = after.value;
    return result;
}

void printResult(const char* label, const Result& r) {
    std::printf("%s handovers=%d duringBlocks=%d before=%016llx during=%016llx after=%016llx\n", label,
                r.handovers, r.duringBlocks, (unsigned long long)r.before, (unsigned long long)r.during,
                (unsigned long long)r.after);
}

int timeMode(int cpu, int cycles, const char* csv) {
#ifdef _WIN32
    if (cpu >= 0) {
        const auto pinned = SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR{1} << cpu);
        const auto boosted = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        std::printf("render thread cpu=%d pinned=%d timeCritical=%d\n", cpu, pinned != 0, boosted != 0);
    }
#endif
    const auto r = runScenario(cycles, true);
    printResult("time", r);
    if (FILE* f = std::fopen(csv, "w")) {
        std::fprintf(f, "cycle,phase,block,us\n");
        for (size_t i = 0; i < r.micros.size(); ++i)
            if (r.cycle[i] >= 0) std::fprintf(f, "%d,%d,%d,%.3f\n", r.cycle[i], r.phase[i], r.index[i], r.micros[i]);
        std::fclose(f);
    }
    return r.ok ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    const verb::bake_diag::ScopedDenormalMode pluginFpMode(1);  // FTZ/DAZ like the plugin's audio callback
#endif
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--time" && argc > 4) {
        if (argc > 5) gFrames = std::atoi(argv[5]);
        return timeMode(std::atoi(argv[2]), std::atoi(argv[3]), argv[4]);
    }
    if (mode == "--hash" && argc > 2) gFrames = std::atoi(argv[2]);
    const auto a = runScenario(2, false);
    printResult("run1", a);
    if (mode == "--hash") return a.ok ? 0 : 1;
    const auto b = runScenario(2, false);
    printResult("run2", b);
    check(a.ok && b.ok, "Two keyed Motion generations are crossfaded in (AmbiX1, 2 keys x 2 anchors)");
    check(a.handovers == 2 && a.duringBlocks > 2 * 100, "Each handover renders both banks for more than 100 callbacks");
    check(a.before == b.before && a.during == b.during && a.after == b.after,
          "The output before, during and after the handover is deterministic");
#if defined(_MSC_VER)
    // Reference hashes of the sources before R080-D3 (MSVC 19.29 x64 Release). The handover must stay bit-exact.
    struct Reference { uint64_t before, during, after; };
#if VERB_REQUIRE_AVX2
    constexpr Reference ref{0xb4c83cf3bb7ad073ull, 0x566aa1b6b51e8244ull, 0x8a710097ecd35499ull};
#else
    constexpr Reference ref{0x2c061854e333eb8full, 0xe22f6bc10b03389full, 0xcd268e3eccfda13bull};
#endif
    std::printf("reference avx2=%d before=%016llx during=%016llx after=%016llx\n", (int)VERB_REQUIRE_AVX2,
                (unsigned long long)ref.before, (unsigned long long)ref.during, (unsigned long long)ref.after);
    check(a.before == ref.before && a.during == ref.during && a.after == ref.after,
          "Output during the handover matches the R080-D3 reference (bit-exact)");
#endif
    std::printf("Audio allocations=%zu\n", audioAllocations);
    check(audioAllocations == 0, "The handover renders without audio-thread allocations");
    std::printf("%d/%d passed\n", checks - failures, checks);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
