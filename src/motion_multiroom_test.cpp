#include "RoomLibrary.h"
#include "SourceModel.h"
#include "bake_pool.hpp"
#include "motion_anchors.hpp"
#include "motion_house_fixture.hpp"
#define VERB_TEST_TRACK_LIVE_HEAP 1
#include "state_test_support.hpp"

#ifdef _WIN32
#include "bake_diagnostics.hpp"
#include <tlhelp32.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#endif

namespace {

constexpr int hostBlock = 128;
constexpr int rate = 48000;
constexpr int second = rate / hostBlock;

Scene studio() {
    std::istringstream input(verbp::studioDoorStatesRoom().text);
    auto scene = parseScene(input, "Studio door with two sources");
    auto control = scene.sources.front();
    control.name = "Control";
    control.pos = {3.35, 1.55, 1.5};
    control.azimuthDeg = 90.;
    scene.sources.insert(scene.sources.begin(), control);
    return scene;
}

EngineConfig setup(bool motion, bool shared, int rays) {
    auto cfg = config(shared, rays);
    cfg.motionTail = motion;
    cfg.groups = 2;
    cfg.sourceGroups = {0, 1};
    cfg.maxEarlyDelaySec = .4;
    return cfg;
}

bool anchorsReady(const Engine& engine) {
    const auto state = engine.stateTailStatus();
    return state.phase == StateTailPhase::Ready && state.motionAnchorCount == 4 &&
        state.keys[0].ready && state.keys[1].ready && !state.motionAnchorsLimited;
}

void moveListener(Engine& engine, const Scene& scene, double y) {
    engine.setListener(scene.listenerPos.x, y, scene.listenerPos.z, scene.listenerYaw);
}

Scene atListener(Scene scene, double y, double x = 3.) {
    const Vec3 position{x, y, scene.listenerPos.z};
    for (auto& mic : scene.receivers) mic.pos = mic.pos + (position - scene.listenerPos);
    scene.listenerPos = position;
    return scene;
}

double db(double ratio) {
    return 10. * std::log10(std::max(1e-30, ratio));
}

using Windows = std::array<double, kBakeWinCount>;
using Energies = std::array<Windows, 2>;

double total(const Windows& energy) {
    double sum = 0.;
    for (double value : energy) sum += value;
    return sum;
}

Energies response(Engine& engine, int mask) {
    Audio audio(engine, hostBlock);
    engine.setSoloMask(mask);
    audio.tick(engine, 4 * second);
    for (auto& channel : audio.in) channel[0] = 1.f;
    Energies energy{};
    const int totalBlocks = mask == 4 ? 3 * second : second / 4;
    for (int b = 0; b < totalBlocks; ++b) {
        audio.tick(engine);
        for (size_t ch = 0; ch < audio.out.size(); ++ch) {
            for (int i = 0; i < hostBlock; ++i) {
                int window = 0;
                while (window + 1 < kBakeWinCount && b * hostBlock + i >= rate * kBakeWinEndSec[window]) ++window;
                const double v = audio.out[ch][(size_t)i];
                energy[ch / 2][(size_t)window] += v * v;
            }
        }
        for (auto& channel : audio.in) channel[0] = 0.f;
    }
    return energy;
}

void comparePoses(const Scene& scene, bool shared) {
    constexpr int rays = 48000;
    Engine motion(scene, setup(true, shared, rays));
    drainMotion(motion);
    check(anchorsReady(motion), "Motion publishes all poses for both material keys");
    constexpr std::array<std::array<double, 2>, 8> positions{{
        {3., 2.5}, {3., 3.75}, {3., 4.75}, {3., 5.25}, {3., 6.25}, {3., 7.5}, {1., 4.75}, {5., 5.25}}};
    for (const auto [lx, y] : positions) {
        motion.setListener(lx, y, scene.listenerPos.z, scene.listenerYaw);
        Engine physics(atListener(scene, y, lx), setup(false, shared, rays));
        drain(physics);
        check(physics.stateTailStatus().phase == StateTailPhase::Ready, "Static Physics reference is ready");
        for (double x : {0., .5, 1.}) {
            if (lx != 3. && x == .5) continue;
            motion.setSceneState(x);
            physics.setSceneState(x);
            for (int mask : {3, 4}) {
                const auto actual = response(motion, mask);
                const auto expected = response(physics, mask);
                bool all = true;
                for (size_t source = 0; source < actual.size(); ++source) {
                    const double a = total(actual[source]), b = total(expected[source]);
                    const double level = db(a / b);
                    double shape = 0.;
                    if (mask == 4) {
                        for (size_t w = 0; w < actual[source].size(); ++w) {
                            const double share = expected[source][w] / b;
                            if (share <= .04) continue;
                            const double error = db((actual[source][w] / a) / share);
                            shape += share * error * error;
                        }
                        shape = std::sqrt(shape);
                    }
                    std::printf("shared=%d listener=%.2f/%.2f x=%.1f mask=%d source=%zu Motion=%.8g Physics=%.8g delta_dB=%+.4f shape_dB=%.4f\n",
                                shared, lx, y, x, mask, source + 1, a, b, level, shape);
                    all &= std::isfinite(level) && std::abs(level) <= (mask == 3 ? 2. : 4.) && shape <= 4.;
                }
                check(all, "Both stems match static Physics levels and the significant tail windows");
            }
        }
    }
    moveListener(motion, scene, 7.5);
    Engine offline(scene, setup(true, shared, rays));
    const bool copied = offline.copyTailForOffline(motion);
    moveListener(offline, scene, 7.5);
    offline.setSceneState(1.);
    const auto live = response(motion, 4), snapshot = response(offline, 4);
    check(copied && std::abs(db(total(live[0]) / total(snapshot[0]))) < .01 &&
        std::abs(db(total(live[1]) / total(snapshot[1]))) < .01, "Offline copy renders both room-two stems");
}

void ownSource(const Scene& scene) {
    auto single = atListener(scene, 7.5);
    single.sources.erase(single.sources.begin());
    auto cfg = setup(true, false, 48000);
    cfg.sourceGroups = {0};
    Engine motion(single, cfg);
    drainMotion(motion);
    motion.setSceneState(0.);
    const double closed = total(response(motion, 4)[0]);
    motion.setSceneState(1.);
    const double open = total(response(motion, 4)[0]);
    std::printf("single room two Tail x=0 %.9g x=1 %.9g closed/open %.5f dB\n", closed, open, db(closed / open));
    check(anchorsReady(motion) && closed > .1 && std::abs(db(closed / open)) <= 2.,
          "The only source stays audible when its room's door closes");
}

struct PathResult {
    std::array<std::array<double, 12>, 2> levels{};
    std::array<double, 2> spikes{};
};

PathResult path(Engine& engine, const Scene& scene, double x, bool tone, int mask) {
    Audio audio(engine, hostBlock);
    moveListener(engine, scene, 2.5);
    engine.setSceneState(x);
    engine.setSoloMask(mask);
    audio.tick(engine, 4 * second);
    std::array<std::vector<float>, 2> output;
    std::array<int, 12> counts{};
    std::uint32_t seed = 0x83a4b971u;
    constexpr int walk = 10 * second;
    PathResult result;
    for (int b = -3 * second; b < walk + 4 * second; ++b) {
        moveListener(engine, scene, 2.5 + 5. * std::clamp((double)b / walk, 0., 1.));
        for (int i = 0; i < hostBlock; ++i) {
            const int frame = ((b + 3 * second) * hostBlock + i) % 240;
            const double phase = 2. * kPi * frame / 240.;
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            const float sample = tone ? (float)(.06 * std::sin(3. * phase) + .03 * std::sin(10. * phase) + .04 * std::sin(35. * phase))
                                      : .24f * ((seed >> 8) / 16777216.f - .5f);
            audio.in[0][(size_t)i] = audio.in[1][(size_t)i] = sample;
        }
        audio.tick(engine);
        if (b < -second || (b >= walk && b < walk + 3 * second)) continue;
        const size_t segment = b < 0 ? 0u : b >= walk ? 11u : 1u + (size_t)b / second;
        ++counts[segment];
        for (size_t s = 0; s < output.size(); ++s) {
            if (tone && b >= -2 && b < walk)
                output[s].insert(output[s].end(), audio.out[2 * s].begin(), audio.out[2 * s].end());
            for (size_t r = 0; r < 2; ++r)
                for (float v : audio.out[2 * s + r]) result.levels[s][segment] += (double)v * v;
        }
    }
    for (size_t s = 0; s < output.size(); ++s) {
        auto& energy = result.levels[s];
        for (size_t i = 0; i < energy.size(); ++i) energy[i] = db(energy[i] / (counts[i] * hostBlock));
        if (!tone) continue;
        std::vector<double> hf;
        for (int i = 0; i + 240 <= (int)output[s].size(); i += 120) hf.push_back(bandEnergy(output[s], i));
        double highest = 1.;
        for (size_t i = 2; i + 2 < hf.size(); ++i)
            highest = std::max(highest, hf[i] / std::max({1e-28, hf[i - 2], hf[i + 2]}));
        result.spikes[s] = db(highest);
    }
    return result;
}

void walking(const Scene& scene, bool shared) {
    Engine engine(scene, setup(true, shared, 48000));
    drainMotion(engine);
    std::array<double, 2> losses{};
    for (double x : {0., 1.}) {
        const auto noise = path(engine, scene, x, false, 4);
        const auto tone = path(engine, scene, x, true, 4);
        const auto full = path(engine, scene, x, true, 0);
        bool trends = true;
        for (size_t s = 0; s < noise.levels.size(); ++s) {
            const auto& curve = noise.levels[s];
            std::printf("walk shared=%d x=%.0f source=%zu HF_tail_dB=%.5f HF_full_dB=%.5f level_dBFS",
                        shared, x, s + 1, tone.spikes[s], full.spikes[s]);
            for (double level : curve) std::printf(" %.4f", level);
            std::printf("\n");
            for (size_t i = 1; i < curve.size(); ++i) {
                // Small local deviations occur in the static Physics field as the aperture comes into view.
                const double backwards = s == 0 ? curve[i] - curve[i - 1] : curve[i - 1] - curve[i];
                trends &= backwards <= 2.;
            }
        }
        losses[(size_t)x] = noise.levels[0].front() - noise.levels[0].back();
        check(anchorsReady(engine) && trends && noise.levels[1].back() - noise.levels[1].front() > 6.,
              "Both tail levels follow the direction of the walk, with bounded local variation");
        check(tone.spikes[0] <= 6.02 && tone.spikes[1] <= 6.02, "Tail passes the C1b 4–8 kHz, 5 ms spike threshold");
        check(full.spikes[0] <= 6.02 && full.spikes[1] <= 6.02, "Full mix passes the C1b 4–8 kHz, 5 ms spike threshold");
    }
    check(losses[0] >= 16. && losses[1] > 1. && losses[0] > losses[1] + 10.,
          "The departing source drops further with a closed door");
}

struct Resources { size_t bytes = 0; unsigned threads = 0; };

Resources resources() {
    Resources value;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX memory{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&memory, sizeof(memory)))
        value.bytes = memory.PrivateUsage;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 thread{};
        thread.dwSize = sizeof(thread);
        if (Thread32First(snapshot, &thread)) {
            do {
                if (thread.th32OwnerProcessID == GetCurrentProcessId()) ++value.threads;
            } while (Thread32Next(snapshot, &thread));
        }
        CloseHandle(snapshot);
    }
#elif defined(__APPLE__)
    mach_task_basic_info info{};
    mach_msg_type_number_t fields = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &fields) == KERN_SUCCESS)
        value.bytes = info.resident_size;
    thread_act_array_t threads = nullptr;
    mach_msg_type_number_t count = 0;
    if (task_threads(mach_task_self(), &threads, &count) == KERN_SUCCESS) {
        value.threads = count;
        for (mach_msg_type_number_t i = 0; i < count; ++i) mach_port_deallocate(mach_task_self(), threads[i]);
        vm_deallocate(mach_task_self(), (vm_address_t)threads, sizeof(thread_t) * count);
    }
#elif defined(__linux__)
    std::ifstream file("/proc/self/status");
    for (std::string line; std::getline(file, line);) {
        if (line.rfind("VmData:", 0) == 0) value.bytes = std::stoull(line.substr(7)) * 1024;
        if (line.rfind("Threads:", 0) == 0) value.threads = (unsigned)std::stoul(line.substr(8));
    }
#endif
    return value;
}

void replacements(Scene scene) {
    scene.length = .18;
    for (auto& mat : scene.mats)
        for (int b = 0; b < NB; ++b) mat.alpha[b] = std::min(.8, 1. - mat.tau[b]);
    auto changed = scene;
    changed.mats[(size_t)changed.floorMat].alpha.fill(.85);
    auto cfg = setup(true, true, 1000);
    Engine engine(scene, cfg);
    drainMotion(engine);
    Audio audio(engine, hostBlock);
    std::array<double, 2> resident{};
    double peak = 0.;
    bool ok = anchorsReady(engine);
    const auto replace = [&](int i, bool warm) {
        const size_t variant = (size_t)i % 2;
        engine.setSceneState(variant ? .5 : 0.);
        moveListener(engine, scene, variant ? 2.5 : 7.5);
        ok &= engine.setScene(variant ? changed : scene);
        audio.tick(engine, 4);
        engine.runWorkerStep();
        peak = std::max(peak, engine.stateTailStatus().extraMemoryMB);
        drainMotion(engine);
        const auto status = engine.stateTailStatus();
        if (warm) resident[variant] = status.extraMemoryMB;
        ok &= anchorsReady(engine) && resident[variant] == status.extraMemoryMB;
    };
    for (int i = 0; i < 12; ++i) replace(i, true);
    constexpr size_t mib = 1024u * 1024;
    const auto start = resources();
    auto before = start;
    auto high = start;
    Resources finish{};
    bool settled = false;
    for (int batch = 0; batch < 2; ++batch) {
        for (int i = 0; i < 50; ++i) {
            replace(i, false);
            const auto measured = resources();
            high.bytes = std::max(high.bytes, measured.bytes);
            high.threads = std::max(high.threads, measured.threads);
        }
        finish = resources();
        settled = finish.bytes <= before.bytes + 8 * mib;
        std::printf("50 replacement run %d: process before=%zu after=%zu\n", batch + 1, before.bytes, finish.bytes);
        if (settled) break;
        before = finish;
    }
    std::printf("50 replacements resident=%.5f/%.5f MiB peak=%.5f MiB bytes=%zu/%zu/%zu threads=%u/%u/%u\n",
                resident[0], resident[1], peak, start.bytes, high.bytes, finish.bytes,
                start.threads, high.threads, finish.threads);
    check(ok && peak <= 256., "Fifty scene and pose changes keep identical resident bank sizes");
    // System heaps may retain a segment of the size of the outgoing bank.
    const size_t bankBytes = (size_t)(mib * std::max(resident[0], resident[1]));
    check(settled && high.bytes <= start.bytes + bankBytes + 16 * mib &&
        high.threads <= start.threads && finish.threads <= start.threads,
        "Fifty scene and pose changes keep the warmed process footprint and thread count bounded");
}

#include "motion_ambix_test.inc"
#include "motion_house_test.inc"
#include "motion_street_test.inc"

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    const verb::bake_diag::ScopedDenormalMode pluginFpMode(1);
#endif
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const auto room = studio();
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--lifetime") replacements(room);
    else if (mode == "--ambix-keys") ambixDoorKeys(room);
    else if (mode == "--ambix-stress") ambixDoorStress(room);
    else if (mode == "--ambix-lifetime") ambixDoorLifetime(room);
    else if (mode == "--street") streetMotion();
    else if (mode == "--street-cpu" && argc > 2) streetCpu(std::atoi(argv[2]));
    else if (mode == "--house") {
        std::istringstream input(verb::test::motionHouse);
        const auto house = parseScene(input, "One room and exterior test");
        houseStatic(house);
        houseMotion(house);
    }
    else {
        for (bool shared : {false, true}) {
            comparePoses(room, shared);
            walking(room, shared);
        }
        ownSource(room);
    }
    std::printf("Audio allocations=%zu\n", audioAllocations);
    check(audioAllocations == 0, "Multizone Motion avoids audio allocations");
    std::printf("%d/%d passed\n", checks - failures, checks);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
