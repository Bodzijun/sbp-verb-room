#include "state_early_fixture.hpp"
#include "state_listener_fixture.hpp"
#include "state_test_support.hpp"

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#endif

namespace {

constexpr int hostBlock = 128;
constexpr int rate = 48000;
constexpr int blocksPerSecond = rate / hostBlock;

Scene fixture(const char* text) {
    std::istringstream input(text);
    return parseScene(input, "Moving listener");
}

unsigned readyMask(const StateTailStatus& status) {
    unsigned mask = 0;
    for (int i = 0; i < status.keyCount; ++i)
        if (status.keys[(size_t)i].ready) mask |= 1u << i;
    return mask;
}

struct CurveResult {
    double earlyEnergy = 0., lateEnergy = 0.;
    int phaseChanges = 0, readyBlocks = 0, keyedBlocks = 0, updatingBlocks = 0;
    unsigned mask = 0;
    size_t allocations = 0;
};

CurveResult circle(const Scene& scene, bool shared, bool motion, double x, int rays, bool moving = true) {
    auto cfg = config(shared, rays);
    cfg.manualWorker = false;
    cfg.tailThread = true;
    cfg.motionTail = motion;
    cfg.tailRefreshMs = 300;
    cfg.maxEarlyDelaySec = .4;
    Engine e(scene, cfg);
    e.setSceneState(x);
    Audio a(e, hostBlock);
    CurveResult result;
    const auto start = Clock::now();
    auto phase = e.stateTailStatus().phase;
    size_t allocations = audioAllocations;
    for (int blockIndex = 0; blockIndex < 10 * blocksPerSecond; ++blockIndex) {
        const double time = (double)blockIndex / blocksPerSecond;
        if (moving) {
            const double angle = 2. * kPi * time / 1.35;
            const auto p = scene.listenerPos;
            e.setListener(p.x + .9 * (std::cos(angle) - 1.), p.y + .9 * std::sin(angle), p.z, 0.);
        }
        if (blockIndex == 0) e.setSoloMask(motion ? 2 : 3);
        if (blockIndex == 5 * blocksPerSecond) e.setSoloMask(4);
        for (int j = 0; j < hostBlock; ++j) {
            const auto n = blockIndex * hostBlock + j;
            for (size_t s = 0; s < a.in.size(); ++s)
                a.in[s][(size_t)j] = (float)(.08 * std::sin(2. * kPi * (370. + 41. * s) * n / rate) +
                                            .04 * std::sin(2. * kPi * 7000. * n / rate));
        }
        a.tick(e);
        if (time >= 2. && (time < 5. || time >= 7.)) {
            auto& energy = time < 5. ? result.earlyEnergy : result.lateEnergy;
            for (const auto& channel : a.out)
                for (float sample : channel) energy += (double)sample * sample;
        }
        const auto status = e.stateTailStatus();
        if (status.phase != phase) ++result.phaseChanges;
        phase = status.phase;
        if (phase == StateTailPhase::Ready) ++result.readyBlocks;
        if (phase == StateTailPhase::Stale && std::strcmp(status.reasonCode, "state-rebuilding") == 0) ++result.updatingBlocks;
        if (status.selectedKey != 0) ++result.keyedBlocks;
        result.mask |= readyMask(status);
        std::this_thread::sleep_until(start + std::chrono::microseconds(1000000ll * (blockIndex + 1) / blocksPerSecond));
    }
    result.allocations = audioAllocations - allocations;
    std::printf("moving=%d shared=%d motion=%d x=%.2f rays=%d early[2,5)=%.9g tail[7,10)=%.9g "
                "status_changes=%d ready_blocks=%d updating_blocks=%d selected_nonzero=%d mask=%u base_refreshes=%d bake_paused=%d alloc=%zu\n",
                moving, shared, motion, x, rays, result.earlyEnergy, result.lateEnergy, result.phaseChanges,
                result.readyBlocks, result.updatingBlocks, result.keyedBlocks, result.mask, e.tailRefreshCount(),
                e.sceneStatesPauseBake(), result.allocations);
    return result;
}

void motionCircle(const Scene& walls) {
    const auto reflective = circle(walls, false, true, 0., 48000);
    const auto treated = circle(walls, false, true, 1., 48000);
    const double db = 10. * std::log10(reflective.earlyEnergy / treated.earlyEnergy);
    std::printf("Motion wall targets: ER reduction %.4f dB, relative tail delta %.9g\n", db,
                (treated.lateEnergy - reflective.lateEnergy) / reflective.lateEnergy);
    check(std::isfinite(db) && db >= 1.5, "Motion moving listener hears the wall overrides");
    check(treated.readyBlocks > 0 && reflective.readyBlocks > 0 && treated.allocations + reflective.allocations == 0,
          "Motion independent photo is ready and audio allocates zero times");
}

void physicsCircle(const Scene& door, bool shared) {
    const auto closed = circle(door, shared, false, 0., 48000);
    const auto open = circle(door, shared, false, 1., 48000);
    const double earlyDb = 10. * std::log10(open.earlyEnergy / closed.earlyEnergy);
    const double tailDb = 10. * std::log10(open.lateEnergy / closed.lateEnergy);
    std::printf("Physics circle shared=%d: Direct/ER %.4f dB and tail %.4f dB, phase changes %d/%d\n",
                shared, earlyDb, tailDb, closed.phaseChanges, open.phaseChanges);
    check(std::isfinite(earlyDb) && std::isfinite(tailDb) && earlyDb > 8. && tailDb > 3.
          && open.keyedBlocks >= 8 * blocksPerSecond && open.mask == 3,
          "Physics moving listener hears the opened door in both early and tail windows");
    check(closed.phaseChanges <= 4 && open.phaseChanges <= 4 && open.updatingBlocks >= 8 * blocksPerSecond
          && open.allocations + closed.allocations == 0,
          "Physics reports a stable updating phase and performs zero audio allocations");
}

void firstLivePose(const Scene& door) {
    auto cfg = config(false);
    cfg.tailThread = true;
    cfg.manualWorker = false;
    Engine e(door, cfg);
    e.setSceneState(1.);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const bool waitingForHost = readyMask(e.stateTailStatus()) == 0;
    const auto p = door.listenerPos;
    e.setListener(p.x, p.y, p.z, door.listenerYaw + 90.);
    Audio audio(e);
    const auto deadline = Clock::now() + std::chrono::seconds(5);
    auto status = e.stateTailStatus();
    while (status.selectedKey != 1 && Clock::now() < deadline) {
        audio.tick(e);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        status = e.stateTailStatus();
    }
    check(waitingForHost && status.selectedKey == 1 && readyMask(status) == 3,
          "Physics anchors the first live bank after the host supplies its pose");
}

struct JumpResult {
    int baseBlocks = 0;
    double duringRatio = 0., hfDb = 0., peakDifference = 0.;
    bool updated = false;
};

JumpResult physicsJump(Scene scene, bool shared) {
    if (shared) {
        scene.sources.resize(5, scene.sources.front());
        for (size_t s = 1; s < scene.sources.size(); ++s) scene.sources[s].pos.y += .11 * s;
    }
    Engine e(scene, config(shared));
    e.setSoloMask(4);
    e.setSceneState(1.);
    drain(e);
    Audio a(e);
    std::vector<float> samples;
    int offset = 0;
    auto tick = [&] {
        for (int i = 0; i < block; ++i) {
            const int n = (offset + i) % 48;
            a.in[0][(size_t)i] = (float)(.07 * std::sin(2. * kPi * n / 48.) + .025 * std::sin(14. * kPi * n / 48.));
        }
        offset += block;
        a.tick(e);
    };
    for (int i = 0; i < (int)std::ceil((e.tailSeconds() + .2) * rate / block); ++i) tick();
    const auto capture = [&] {
        tick();
        samples.insert(samples.end(), a.out[0].begin(), a.out[0].end());
    };
    for (int i = 0; i < 12; ++i) capture();
    const int before = (int)samples.size();
    const int originalBuilds = e.tailRefreshCount();
    const auto p = scene.listenerPos;
    e.setListener(p.x + .18, p.y + .6, p.z, scene.listenerYaw);
    e.notifyJump();
    capture();
    e.runWorkerStep(); // queues the base update. Hold the state replacement back.
    JumpResult result;
    for (int i = 0; i < 16; ++i) {
        capture();
        result.baseBlocks += e.stateTailStatus().selectedKey == 0;
    }
    const int during = (int)samples.size();
    // Allow the normal 400 ms pose settle and subsequent causal overlap.
    // The length probe following an uncached jump can request a second build.
    double maxBank = 0.;
    constexpr int afterBlocks = 280;
    for (int i = 0; i < afterBlocks; ++i) {
        e.runWorkerStep();
        maxBank = std::max(maxBank, e.stateTailStatus().extraMemoryMB);
        capture();
        result.baseBlocks += e.stateTailStatus().selectedKey == 0;
    }
    result.updated = e.tailRefreshCount() > originalBuilds && e.stateTailStatus().phase == StateTailPhase::Ready;
    const auto meanEnergy = [&](int a0, int b0) {
        double sum = 0.;
        for (int n = a0; n < b0; ++n) sum += (double)samples[(size_t)n] * samples[(size_t)n];
        return sum / (b0 - a0);
    };
    result.duringRatio = meanEnergy(before, during) / meanEnergy(0, before);
    const auto after = (int)samples.size();
    const int cycleBefore = before - before % 48 - 48, cycleAfter = after - after % 48 - 48;
    for (int i = 0; i < 48; ++i)
        result.peakDifference = std::max(result.peakDifference, std::abs((double)samples[(size_t)(cycleAfter + i)] - samples[(size_t)(cycleBefore + i)]));
    double worst = 1.;
    constexpr int window = 240;
    for (int n = before - window; n + 2 * window <= (int)samples.size(); n += window / 2) {
        const double peak = bandEnergy(samples, n);
        const double adjacent = std::max(bandEnergy(samples, n - window), bandEnergy(samples, n + window));
        worst = std::max(worst, peak / std::max(1e-28, adjacent));
    }
    result.hfDb = 10. * std::log10(worst);
    const auto status = e.stateTailStatus();
    std::printf("Physics jump shared=%d: x=1 blocks selecting 0=%d/%d, during/previous RMS^2=%.7f, "
                "4-8 kHz max spike %.4f dB, rebuilt=%d phase=%d reason=%s base_builds=%d->%d "
                "peak_difference_FS=%.9g peak_bank_MiB=%.6f\n", shared, result.baseBlocks, 16 + afterBlocks,
                result.duringRatio, result.hfDb, result.updated, (int)status.phase, status.reasonCode,
                originalBuilds, e.tailRefreshCount(), result.peakDifference, maxBank);
    return result;
}

struct Footprint {
    size_t bytes = 0;
    int threads = 0;
};

Footprint footprint() {
    Footprint result;
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX memory{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)))
        result.bytes = (size_t)memory.PrivateUsage;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry{};
        entry.dwSize = sizeof(entry);
        if (Thread32First(snapshot, &entry)) do {
            result.threads += entry.th32OwnerProcessID == GetCurrentProcessId();
        } while (Thread32Next(snapshot, &entry));
        CloseHandle(snapshot);
    }
#elif defined(__APPLE__)
    task_vm_info_data_t memory{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&memory, &count) == KERN_SUCCESS)
        result.bytes = (size_t)memory.phys_footprint;
    thread_act_array_t ids;
    if (task_threads(mach_task_self(), &ids, &count) == KERN_SUCCESS) {
        result.threads = (int)count;
        for (mach_msg_type_number_t i = 0; i < count; ++i) mach_port_deallocate(mach_task_self(), ids[i]);
        vm_deallocate(mach_task_self(), (vm_address_t)ids, sizeof(thread_t) * count);
    }
#elif defined(__linux__)
    std::ifstream file("/proc/self/status");
    for (std::string line; std::getline(file, line);) {
        if (line.rfind("VmData:", 0) == 0) result.bytes = std::stoull(line.substr(7)) * 1024;
        if (line.rfind("Threads:", 0) == 0) result.threads = std::stoi(line.substr(8));
    }
#endif
    return result;
}

Footprint settledFootprint() {
    auto result = footprint();
    for (int i = 0; i < 4; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
        const auto sample = footprint();
        if (sample.bytes) result.bytes = result.bytes ? std::min(result.bytes, sample.bytes) : sample.bytes;
        if (sample.threads) result.threads = result.threads ? std::min(result.threads, sample.threads) : sample.threads;
    }
    return result;
}

void lifetime() {
    auto scene = smallRoom();
    auto alternate = scene;
    alternate.height += .2;
    Engine e(scene, config(false, 4000));
    Audio a(e);
    drain(e);
    bool ready = true;
    double maxBank = 0.;
    std::array<double, 2> warmedBanks{};
    bool steadyBanks = true;
    size_t peakAfterWarmup = 0;
    int threadsAfterWarmup = 0;
    constexpr int warmup = 10;
    constexpr int cycles = 50;
    constexpr size_t mib = 1024u * 1024;
    const auto replace = [&](int i, bool warm) {
        e.setSceneState(i % 2 ? .8 : 1.);
        e.setListener(scene.listenerPos.x + (i % 2 ? .1 : -.1), scene.listenerPos.y, scene.listenerPos.z, 0.);
        ready &= e.setScene(i % 2 ? alternate : scene);
        a.tick(e, 2);
        drain(e, 24);
        a.tick(e, 2);
        const auto status = e.stateTailStatus();
        ready &= status.phase == StateTailPhase::Ready && readyMask(status) == 7 && status.selectedKey != 0;
        maxBank = std::max(maxBank, status.extraMemoryMB);
        const size_t variant = (size_t)(i % 2);
        if (warm) warmedBanks[variant] = status.extraMemoryMB;
        else steadyBanks &= status.extraMemoryMB == warmedBanks[variant];
    };
    for (int i = 0; i < warmup; ++i) replace(i, true);
    const auto first = settledFootprint();
    auto before = first;
    Footprint last;
    bool settled = false;
    int attempts = 0;
    // A process heap can commit another segment after warmup without retaining
    // additional state. Measure one more full batch on the same live heap if
    // this happens. Keep the peak limit and check every bank in both batches.
    while (attempts < 2) {
        ++attempts;
        for (int i = 0; i < cycles; ++i) {
            replace(i, false);
            const auto sample = footprint();
            peakAfterWarmup = std::max(peakAfterWarmup, sample.bytes);
            threadsAfterWarmup = std::max(threadsAfterWarmup, sample.threads);
        }
        last = settledFootprint();
        peakAfterWarmup = std::max(peakAfterWarmup, last.bytes);
        threadsAfterWarmup = std::max(threadsAfterWarmup, last.threads);
        settled = last.bytes <= before.bytes + 4 * mib;
        std::printf("50 scene/pose cycles, attempt %d: private before=%zu after=%zu, threads=%d/%d\n",
                    attempts, before.bytes, last.bytes, before.threads, last.threads);
        if (settled || peakAfterWarmup > first.bytes + 16 * mib) break;
        before = last;
    }
    std::printf("50 scene/pose cycles: bank <= %.6f MiB, exact bank reuse=%d, private start=%zu peak=%zu end=%zu, threads=%d/%d/%d, attempts=%d\n",
                maxBank, steadyBanks, first.bytes, peakAfterWarmup, last.bytes, first.threads, threadsAfterWarmup, last.threads, attempts);
    check(ready && steadyBanks && maxBank > 0. && maxBank <= 256.,
          "50 scene/pose cycles retain ready keys and the same resident bank sizes");
    check(settled && last.threads <= first.threads + 1 && threadsAfterWarmup <= first.threads + 2
          && peakAfterWarmup <= first.bytes + 16 * mib,
          "50 scene/pose cycles retain bounded private memory and thread count");
}

} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && std::string(argv[1]) == "--lifetime") {
        lifetime();
        return failures != 0;
    }
    const auto door = fixture(verb::test::stateDoorRoom);
    const auto walls = fixture(verb::test::stateWallRoom);
    if (argc > 1 && std::string(argv[1]) == "--diagnose") {
        const int rays = argc > 2 ? std::atoi(argv[2]) : 48000;
        const std::string which = argc > 3 ? argv[3] : "all";
        if (which == "all" || which == "physics") {
            for (double x : {0., 1.}) circle(door, false, false, x, rays);
            circle(door, false, false, 1., rays, false);
        }
        if (which == "all" || which == "motion") {
            for (double x : {0., 1.}) circle(walls, false, true, x, rays);
            circle(walls, false, true, 1., rays, false);
            circle(door, false, true, 1., rays, false);
        }
        if (which == "jump") for (const bool shared : {false, true}) physicsJump(door, shared);
        return 0;
    }
    physicsCircle(door, false);
    const auto allocationStart = audioAllocations;
    firstLivePose(door);
    for (const bool shared : {false, true}) {
        const auto jump = physicsJump(door, shared);
        check(jump.updated && jump.baseBlocks == 0 && jump.duringRatio >= .75 && jump.duringRatio <= 1.25
              && jump.peakDifference > 1e-4,
              "Physics listener jump retains the old state during the base rebuild and swaps to its new tail");
        check(std::isfinite(jump.hfDb) && jump.hfDb <= 6.02, "Physics listener jump stays within the 5 ms C1b click threshold");
    }
    lifetime();
    check(audioAllocations == allocationStart, "jump, bank handover and scene churn perform zero audio allocations");
    motionCircle(walls);
    std::printf("D1 listener: %d/%d passed\n", checks - failures, checks);
    return failures != 0;
}
