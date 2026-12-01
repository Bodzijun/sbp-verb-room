#include "layouts.hpp"
#include "rt_engine.hpp"
#include "freeze_network.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
thread_local bool measuring = false;
thread_local size_t allocations = 0;
}

void* operator new(size_t bytes) {
    if (measuring) ++allocations;
    if (auto* p = std::malloc(std::max(size_t{1}, bytes))) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t bytes) { return ::operator new(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, size_t) noexcept { std::free(p); }
void operator delete[](void* p, size_t) noexcept { std::free(p); }

namespace {
using namespace verb;
constexpr int block = 128;
constexpr int rate = 48000;

// The closed ST1 test room and receiver layouts.
Scene room(int sources, int receivers) {
    std::istringstream text(R"(
sr 48000
length 1.2
height 3.5
material hard 0.08 0.10 0.12 0.15 0.18 0.22 0.25 0.10 0.70
material soft 0.05 0.12 0.30 0.50 0.65 0.70 0.70 0.20 0.60
floor soft
ceiling hard
wall 0 8 0 0 hard
wall 0 0 10 0 hard
wall 10 0 10 8 hard
wall 10 8 0 8 hard
listener 5 1.4 1.6 90
source S 5 5 1.5 -90
receiver L 5 1.4 1.6 55 0.5
receiver R 5 1.4 1.6 -55 0.5
)");
    Scene sc = parseScene(text, "engine_groups");
    sc.sources.resize((size_t)sources, sc.sources.front());
    for (int s = 0; s < sources; ++s) {
        auto& source = sc.sources[(size_t)s];
        source.pos = {1.5 + s % 8, 2.8 + 1.2 * (s / 8), 1.2 + .1 * (s % 3)};
        source.azimuthDeg = -90 + 10 * (s % 5);
        source.pattern = s % 3 == 0 ? .5 : 0.;
    }
    const Layout layout = receivers == 16 ? Layout::AmbiX3
        : receivers == 6 ? Layout::Surround51 : Layout::StereoORTF;
    sc.receivers = makeReceiverArray(layout, sc.listenerPos, .1, receivers);
    return sc;
}

EngineConfig config(int sources, bool motion) {
    EngineConfig c;
    c.sharedTail = sources > 4;
    c.motionTail = motion;
    c.tailThread = false;
    c.manualWorker = true;
    c.tailRays = 8000;
    c.rebuildWorkers = 4;
    return c;
}

struct Buffers {
    std::vector<std::vector<float>> input, output;
    std::vector<const float*> ip;
    std::vector<float*> op;
    Buffers(int sources, int channels)
        : input(sources, std::vector<float>(block)), output(channels, std::vector<float>(block)) {
        for (auto& row : input) ip.push_back(row.data());
        for (auto& row : output) op.push_back(row.data());
    }
    void process(Engine& engine, int n = block, const float* detector = nullptr) {
        for (auto& row : output) std::fill_n(row.data(), n, 123.f);
        measuring = true;
        engine.process(ip.data(), op.data(), n, detector);
        measuring = false;
    }
};

bool prepare(Engine& e, Buffers& audio, bool motion) {
    for (int k = 0; k < 1000; ++k) {
        audio.process(e);
        e.runWorkerStep();
        if (e.tailIsCurrent() && (!motion || (e.motionTailState() == Engine::MotionTailState::Ready
            && e.motionStats().transitionsDone > 0))) return true;
    }
    return false;
}

struct Error {
    double power = 0., delta = 0., peak = 0., peakDelta = 0.;
    void add(double ref, double value) {
        power += ref * ref;
        delta += (value - ref) * (value - ref);
        peak = std::max(peak, std::abs(ref));
        peakDelta = std::max(peakDelta, std::abs(value - ref));
    }
    double rmsDb() const { return 10. * std::log10(delta / std::max(1e-30, power)); }
    double peakDb() const { return 20. * std::log10(peakDelta / std::max(1e-30, peak)); }
};

struct Scenario {
    const char* name;
    bool moving = false, creative = false, motion = false, handover = false, bake = false;
    double mix = 1.;
    int solo = 0;
    int inputSolo = -1;
    bool repeat = false;
    bool duck = false, freeze = false, externalDetector = false, switchMotion = false;
};

bool compare(const Scene& sc, Engine& reference, EngineConfig cfg, const Scenario& scenario,
             int groups, std::vector<int> routing, const BakedPath* path = nullptr,
             const std::vector<BakedTable>& tables = {}) {
    const int S = (int)sc.sources.size(), R = (int)sc.receivers.size();
    Engine master(sc, cfg);
    cfg.groups = groups;
    cfg.sourceGroups = routing;
    Engine stems(sc, cfg);
    if (!master.copyTailForOffline(reference) || !stems.copyTailForOffline(reference)) {
        std::printf("copyTailForOffline failed (%s S=%d R=%d)\n", scenario.name, S, R);
        return false;
    }
    bool ok = stems.numGroups() == groups && stems.numReceivers() == R;
    for (int s = 0; s < S; ++s) ok &= stems.groupOf(s) == routing[(size_t)s];
    std::vector<Engine*> engines{&master, &stems};
    std::unique_ptr<Engine> repeat;
    if (scenario.repeat) {
        repeat = std::make_unique<Engine>(sc, cfg);
        ok &= repeat->copyTailForOffline(reference);
        engines.push_back(repeat.get());
    }
    const bool creativeSwitch = scenario.duck || scenario.freeze;
    std::unique_ptr<Engine> bypass;
    if (creativeSwitch) {
        auto single = cfg;
        single.groups = 1;
        single.sourceGroups.clear();
        bypass = std::make_unique<Engine>(sc, single);
        ok &= bypass->copyTailForOffline(reference);
        engines.push_back(bypass.get());
    }
    for (Engine* e : engines) {
        e->setFreezeAvailable(scenario.freeze);
        e->setSoloMask(scenario.solo);
        e->setReverbMix(scenario.mix);
        if (scenario.creative) {
            e->setCreativeWet(35, 160, false, 0, 300);
            e->setEarlyDiffusion(.5);
            e->setEarlyLevel(-3);
            e->setTailLevel(3);
            e->setDopplerStrength(1.6);
        }
        if (path) {
            e->setBakedPaths({*path});
            ok &= e->installBakedTables(tables);
        }
    }
    Buffers a(S, R), b(S, groups * R);
    Buffers clean(0, bypass ? R : 0);
    if (bypass) clean.ip = a.ip;
    Buffers repeated(0, repeat ? groups * R : 0);
    if (repeat) repeated.ip = b.ip;
    std::vector<Error> errors((size_t)R);
    std::vector<double> groupPower((size_t)groups);
    Error effect;
    float duckReduction = 0;
    uint64_t referenceHash = 14695981039346656037ull;
    std::array<float, block> detector{};
    std::vector<float> previous(scenario.switchMotion ? groups * R : 0);
    double maxSwitchStep = 0;
    std::mt19937 rng(271);
    std::uniform_real_distribution<float> noise(-.15f, .15f);
    // E4a keeps both causal banks alive until the old IR has drained.
    const int end = scenario.handover ? (scenario.motion ? 4 : 6) * rate : (scenario.freeze ? 2 : 1) * rate;
    bool qualityChanged = false;
    for (int pos = 0, frame = 0; pos < end; ++frame) {
        const int n = std::min(end - pos, frame % 2 == 0 ? 113 : block);
        const double t = (double)pos / rate;
        if (creativeSwitch) {
            const bool freeze = scenario.freeze && ((t >= .62 && t < 1.08) || (t >= 1.33 && t < 1.76));
            const double duck = scenario.duck && t >= .2 && t < .7 ? 15 : 0;
            master.setCreativeWet(35, 160, freeze, duck, 300);
            stems.setCreativeWet(35, 160, freeze, duck, 300);
            // When Duck and Freeze are combined, leave Duck on the control so
            // the effect comparison still detects Freeze specifically.
            bypass->setCreativeWet(35, 160, false, scenario.freeze ? duck : 0, 300);
            if (scenario.externalDetector)
                for (int j = 0; j < n; ++j) detector[(size_t)j] = .08f + .03f * std::sin(.008f * (pos + j));
        }
        if (scenario.switchMotion && !qualityChanged && t > .25) {
            for (auto* e : engines) e->setMotionTail(false);
            qualityChanged = true;
        }
        if (scenario.motion && scenario.handover && t > .15 && !qualityChanged) {
            master.setTailQuality(9000, false);
            stems.setTailQuality(9000, false);
            qualityChanged = true;
        }
        for (int s = 0; s < S; ++s) {
            auto p = sc.sources[(size_t)s].pos;
            if (path && s == 0) { p.x += t * 2.; p.y += t; }
            else if (scenario.moving) {
                const double phase = (scenario.handover ? std::min(t, .15) : t) * 2.16 + s * .785398;
                p.x += .8 * std::sin(phase);
                p.y += .5 * std::cos(.8 * phase);
                p.z += .1 * std::sin(1.9 * phase);
            }
            for (auto* e : engines) e->setSourcePosition(s, p.x, p.y, p.z);
            for (int j = 0; j < n; ++j) {
                const bool impulse = pos + j == 17 + s * 5;
                const bool playing = scenario.freeze
                    ? ((pos + j) < rate / 2 || (pos + j) > 3 * rate / 2)
                    : ((pos + j + s * 419) % 20000 < 14000);
                const bool routed = scenario.inputSolo < 0 || scenario.inputSolo == s;
                float input = routed ? (impulse ? .5f : 0.f) + (playing ? noise(rng) : 0.f) : 0.f;
                if (scenario.switchMotion) {
                    const double angle = 6.283185307179586 * (pos + j) / rate;
                    input = (float)(.02 * (std::sin(125 * angle + s) + std::sin(1000 * angle + s)) / std::sqrt(S));
                }
                a.input[(size_t)s][(size_t)j] = b.input[(size_t)s][(size_t)j] = input;
            }
        }
        const float* dry = scenario.externalDetector ? detector.data() : nullptr;
        a.process(master, n, dry);
        b.process(stems, n, dry);
        if (bypass) clean.process(*bypass, n, dry);
        if (scenario.duck) {
            ok &= master.duckReductionDb() == stems.duckReductionDb();
            duckReduction = std::max(duckReduction, stems.duckReductionDb());
        }
        if (repeat) {
            repeated.process(*repeat, n);
            for (int ch = 0; ch < groups * R; ++ch)
                ok &= std::memcmp(b.op[(size_t)ch], repeated.op[(size_t)ch], (size_t)n * sizeof(float)) == 0;
        }
        if (scenario.handover && frame % 8 == 0) {
            master.runWorkerStep();
            stems.runWorkerStep();
        }
        for (int r = 0; r < R; ++r) for (int j = 0; j < n; ++j) {
            double sum = 0.;
            for (int g = 0; g < groups; ++g) {
                const int ch = g * R + r;
                const float value = b.output[(size_t)ch][(size_t)j];
                groupPower[(size_t)g] += (double)value * value;
                sum += value;
                ok &= std::isfinite(value);
                if (scenario.switchMotion) {
                    if ((t >= .15 && t <= .30) || std::abs(t - .7) < .05)
                        maxSwitchStep = std::max(maxSwitchStep, std::abs((double)value - previous[(size_t)ch]));
                    previous[(size_t)ch] = value;
                }
            }
            const double value = a.output[(size_t)r][(size_t)j];
            ok &= std::isfinite(value);
            errors[(size_t)r].add(value, sum);
            if (bypass) {
                if (!scenario.freeze || (t > .82 && t < 1.08))
                    effect.add(clean.output[(size_t)r][(size_t)j], value);
                uint32_t bits;
                std::memcpy(&bits, &a.output[(size_t)r][(size_t)j], sizeof(bits));
                referenceHash = (referenceHash ^ bits) * 1099511628211ull;
            }
        }
        pos += n;
    }
    std::string counts;
    for (int g = 0; g < groups; ++g) {
        const auto count = std::count(routing.begin(), routing.end(), g);
        counts += (g == 0 ? "" : "+") + std::to_string(count);
        const bool active = count && (scenario.inputSolo < 0 || routing[(size_t)scenario.inputSolo] == g);
        ok &= active ? groupPower[(size_t)g] > 1e-12 : groupPower[(size_t)g] == 0.;
    }
    double worstRms = -INFINITY, worstPeak = -INFINITY;
    for (const auto& error : errors) {
        worstRms = std::max(worstRms, error.rmsDb());
        worstPeak = std::max(worstPeak, error.peakDb());
    }
    const auto aStats = master.motionStats(), bStats = stems.motionStats();
    if (scenario.handover)
        ok &= aStats.transitionsDone > 0 && aStats.transitionsDone == bStats.transitionsDone
            && master.tailIsCurrent() && stems.tailIsCurrent();
    if (scenario.bake) ok &= master.bakeStats().lookups > 0 && master.bakeStats().lookups == stems.bakeStats().lookups;
    const double limit = scenario.freeze ? -100. : -120.;
    ok &= worstRms <= limit && worstPeak <= limit;
    if (bypass) ok &= effect.rmsDb() > -45.;
    if (scenario.duck) ok &= duckReduction > 3.f;
    if (scenario.switchMotion) ok &= master.motionTailState() == Engine::MotionTailState::Off
        && stems.motionTailState() == Engine::MotionTailState::Off && maxSwitchStep < .01;
    std::printf("%s,%d,%d,%s,%.3f,%.3f,%s,%s,%llu,%llu\n", scenario.name, S, R, counts.c_str(),
                worstRms, worstPeak, scenario.freeze ? "-100dB" : "-120dB", ok ? "PASS" : "FAIL",
                bStats.transitionsDone, stems.bakeStats().lookups);
    if (bypass)
        std::printf("  %s S=%d R=%d effect RMS %.3f dB, max Duck %.3f dB, G=1 audio hash 0x%016llx\n",
                    scenario.name, S, R, effect.rmsDb(), duckReduction, (unsigned long long)referenceHash);
    if (scenario.switchMotion)
        std::printf("  %s max adjacent step %.6f FS (limit .01 FS)\n", scenario.name, maxSwitchStep);
    return ok;
}

std::vector<int> roundRobin(int S) {
    std::vector<int> routing((size_t)S);
    for (int s = 0; s < S; ++s) routing[(size_t)s] = s % 4;
    return routing;
}

bool freezeCapture(int R) {
    // Anti-phase receiver pairs exercise the channel-zero fallback in capture
    // analysis. A decaying two-tone seed forces the deferred un-decay job.
    constexpr int groups = 4;
    TailFreeze one, grouped;
    one.prepare(rate, R, block);
    grouped.prepare(rate, R, block, groups);
    std::vector<float> a(R * block), b(groups * R * block), heldA(a.size()), heldB(b.size());
    std::vector<float> previous(b.size() / block);
    std::vector<Error> errors(R);
    bool ok = true, started = false, deferred = false;
    float decayFraction = 0;
    double maxStep = 0;
    constexpr std::array<int, 4> switches{18240, 34080, 46080, 62080};
    constexpr std::array<int, 4> chunks{37, 43, 63, 15};
    for (int pos = 0, frame = 0; pos < 2 * rate; ++frame) {
        const int n = std::min(2 * rate - pos, chunks[frame % chunks.size()]);
        const int phase = (int)(std::upper_bound(switches.begin(), switches.end(), pos) - switches.begin());
        const bool frozen = (phase % 2) != 0;
        for (int j = 0; j < n; ++j) {
            const double t = (pos + j) / (double)rate;
            const double envelope = .02 * std::exp(-10. * std::max(0., t - .22));
            for (int r = 0; r < R; ++r) {
                double sum = 0;
                for (int g = 0; g < groups; ++g) {
                    const double angle = 6.283185307179586 * t;
                    const float x = g == groups - 1 ? 0.f : (float)(envelope * (r % 2 ? -1 : 1)
                        * (std::sin(angle * 125 + g) + std::sin(angle * (1000 + 100 * g) + r / 2)) / 3.);
                    b[(g * R + r) * block + j] = x;
                    sum += x;
                }
                a[r * block + j] = (float)sum;
            }
        }
        const bool mixedA = one.process(a.data(), heldA.data(), block, R, n, frozen);
        const bool mixedB = grouped.process(b.data(), heldB.data(), block, groups * R, n, frozen);
        ok &= mixedA == mixedB && one.currentState() == grouped.currentState()
            && one.capturePending() == grouped.capturePending()
            && std::abs(one.lastDecayFraction() - grouped.lastDecayFraction()) < 1e-5f;
        if (phase == 1) {
            started |= mixedB;
            deferred |= grouped.capturePending();
            decayFraction = std::max(decayFraction, grouped.lastDecayFraction());
        }
        const auto& x = mixedA ? heldA : a;
        const auto& y = mixedB ? heldB : b;
        for (int r = 0; r < R; ++r) for (int j = 0; j < n; ++j) {
            double sum = 0;
            for (int g = 0; g < groups; ++g) {
                const int ch = g * R + r;
                const float value = y[ch * block + j];
                ok &= g != groups - 1 || value == 0.f;
                sum += value;
                // The same peak adjacent-step gate as the E2 two-tone test.
                for (int at : switches)
                    if (std::abs(pos + j - at) < 2400)
                        maxStep = std::max(maxStep, std::abs((double)value - previous[ch]));
                previous[ch] = value;
            }
            errors[r].add(x[r * block + j], sum);
        }
        pos += n;
    }
    double rms = -INFINITY, peak = -INFINITY;
    for (const auto& error : errors) {
        rms = std::max(rms, error.rmsDb());
        peak = std::max(peak, error.peakDb());
    }
    ok &= started && deferred && decayFraction > .2f && rms <= -100 && peak <= -100 && maxStep < .01;
    std::printf("Freeze capture R=%d: %s, decay %.6f deferred=%d held=%d RMS/peak %.3f/%.3f dB, max step %.6f FS\n",
                R, ok ? "PASS" : "FAIL", decayFraction, deferred, started, rms, peak, maxStep);
    return ok;
}

bool livePhotoSwap() {
    constexpr int S = 8, R = 2, G = 4;
    auto c = config(S, true);
    c.groups = G;
    c.sourceGroups = roundRobin(S);
    c.tailThread = true;
    c.manualWorker = false;
    Engine engine(room(S, R), c);
    Buffers audio(S, G * R);
    float phase = 0.f;
    double power = 0.;
    bool ok = true;
    auto waitForPhoto = [&](unsigned long long previous) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        do {
            for (float& sample : audio.input.back()) {
                phase += .071f;
                sample = .1f * std::sin(phase);
            }
            audio.process(engine);
            for (int ch = 0; ch < G * R; ++ch) for (float sample : audio.output[(size_t)ch]) {
                if (ch / R == G - 1) {
                    ok &= std::isfinite(sample);
                    power += double(sample) * sample;
                } else ok &= sample == 0.f;
            }
            if (engine.motionStats().transitionsDone > previous && engine.tailIsCurrent()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    };
    ok &= waitForPhoto(0);
    const auto completed = engine.motionStats().transitionsDone;
    engine.setTailQuality(9000, false);
    ok &= waitForPhoto(completed);
    ok &= power > 1e-12;
    std::printf("live Motion worker S=8 R=2 G=4 transitions=%llu %s\n",
                engine.motionStats().transitionsDone, ok ? "PASS" : "FAIL");
    return ok;
}

bool invalidConfig(const Scene& sc, int groups, std::vector<int> map) {
    auto c = config((int)sc.sources.size(), false);
    c.groups = groups;
    c.sourceGroups = std::move(map);
    try { Engine e(sc, c); }
    catch (const std::invalid_argument&) { return true; }
    return false;
}
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string stage = argc > 1 ? argv[1] : "";
    if (stage == "capture") {
        bool ok = true;
        for (int R : {2, 6, 16}) ok &= freezeCapture(R);
        return ok ? 0 : 1;
    }
    const auto small = room(1, 2);
    bool ok = invalidConfig(small, 0, {}) && invalidConfig(small, 5, {})
        && invalidConfig(small, 4, {-1}) && invalidConfig(small, 4, {4})
        && invalidConfig(small, 4, {0, 1}) && invalidConfig(small, 1, {1});
    std::printf("scenario,S,R,groups,worst_rms_dB,worst_peak_dB,expectation,result,transitions,bake_lookups\n");
    for (int R : {2, 6, 16}) for (int S : {1, 3, 4, 5, 8, 32}) {
        if (stage == "early" && S != 4) continue;
        if (stage == "per-source" && S > 4) continue;
        if (stage == "shared" && S <= 4) continue;
        if (stage == "smoke" && (S != 8 || R != 2)) continue;
        if (stage == "nonlinear" && (R != 2 || (S != 4 && S != 8))) continue;
        const auto sc = room(S, R);
        auto cfg = config(S, false);
        Engine fixed(sc, cfg);
        if (stage == "early") {
            ok &= compare(sc, fixed, cfg, {"direct", true, false, false, false, false, 0., 1}, 4, roundRobin(S));
            ok &= compare(sc, fixed, cfg, {"early_wet", true, true, false, false, false, 1., 2}, 4, roundRobin(S));
            continue;
        }
        ok &= compare(sc, fixed, cfg, {"physical_static"}, 4, roundRobin(S));
        ok &= compare(sc, fixed, cfg, {"physical_moving", true}, 4, roundRobin(S));
        ok &= compare(sc, fixed, cfg, {"creative_moving", true, true, false, false, false, .35}, 4, roundRobin(S));
        ok &= compare(sc, fixed, cfg, {"positioned_dry", true, false, false, false, false, 0.}, 4, std::vector<int>((size_t)S, 3));
        if (S == 3 || S == 4) {
            Scenario duck{"creative_duck", true, true};
            duck.duck = true;
            duck.externalDetector = S == 4;
            if (S == 3) ok &= compare(sc, fixed, cfg, duck, 4, roundRobin(S));
            else {
                ok &= compare(sc, fixed, cfg, duck, 2, {0, 1, 0, 1});
                ok &= compare(sc, fixed, cfg, duck, 4, {0, 0, 3, 0});
            }
        }
        if (S == 4 || S == 8) {
            Scenario freeze{"creative_freeze", true, true};
            freeze.freeze = true;
            if (S == 4) ok &= compare(sc, fixed, cfg, freeze, 4, {0, 0, 3, 0});
            else ok &= compare(sc, fixed, cfg, freeze, 4, roundRobin(S));
        }
        if (S == 4) {
            if (R == 2) ok &= compare(sc, fixed, cfg, {"physical_one_group"}, 4, {3, 3, 3, 3});
            ok &= compare(sc, fixed, cfg, {"split_2_2", true}, 2, {0, 1, 0, 1});
            ok &= compare(sc, fixed, cfg, {"split_3_1", true}, 4, {0, 0, 3, 0});
        }
        if (R == 2 && (S == 4 || S == 8))
            ok &= compare(sc, fixed, cfg, {"isolation", true, false, false, false, false, 1., 0, S - 1},
                          4, roundRobin(S));
        if (R == 2 && S == 8)
            ok &= compare(sc, fixed, cfg, {"e4a_settle", true, false, false, true}, 4, roundRobin(S));
        if (R == 2 && (S == 4 || S == 8)) {
            BakedPath path;
            const auto p = sc.sources.front().pos;
            const double yaw = sc.sources.front().azimuthDeg;
            path.object = 0;
            path.group = -1;
            path.poses = {{{p.x, p.y, p.z, yaw}}, {{p.x + 2., p.y + 1., p.z, yaw}}};
            path.distance = {0., std::sqrt(5.)};
            fixed.setBakedPaths({path});
            fixed.requestPathBake(2);
            Buffers silent(S, R);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
            while (fixed.bakeStats().percent < 100 && std::chrono::steady_clock::now() < deadline) {
                silent.process(fixed);
                fixed.runWorkerStep();
                if (fixed.bakeStats().state != Engine::BakeState::Baking) break;
            }
            std::vector<BakedTable> tables;
            for (const auto& table : fixed.bakedTablesSnapshot()) tables.push_back(*table);
            if (tables.empty()) {
                std::printf("bake S=%d R=%d did not publish tables (state %d, %d%%)\n",
                            S, R, (int)fixed.bakeStats().state, fixed.bakeStats().percent);
                ok = false;
            } else {
                ok &= compare(sc, fixed, cfg, {"bake", true, false, false, false, true}, 4, roundRobin(S), &path, tables);
            }
        }
        cfg.motionTail = true;
        Engine photo(sc, cfg);
        Buffers silence(S, R);
        ok &= prepare(photo, silence, true);
        ok &= compare(sc, photo, cfg, {"motion_static", false, false, true}, 4, roundRobin(S));
        Scenario moving{"motion_moving", true, false, true};
        moving.repeat = S == 8 && R == 2;
        ok &= compare(sc, photo, cfg, moving, 4, roundRobin(S));
        if (S >= 5) {
            Scenario combined{"duck_motion_moving", true, true, true};
            combined.duck = true;
            combined.externalDetector = S == 5;
            ok &= compare(sc, photo, cfg, combined, 4, roundRobin(S));
            if (R == 2 && S == 8) {
                combined.name = "duck_motion_switch_off";
                combined.switchMotion = true;
                combined.externalDetector = true;
                ok &= compare(sc, photo, cfg, combined, 4, {0, 0, 0, 0, 0, 1, 1, 1});
                combined.name = "duck_motion_freeze";
                combined.switchMotion = false;
                combined.externalDetector = false;
                combined.freeze = true;
                ok &= compare(sc, photo, cfg, combined, 4, roundRobin(S));
            }
        }
        if (R == 2 && (S == 4 || S == 8))
            ok &= compare(sc, photo, cfg, {"motion_photo_swap", true, false, true, true}, 4, roundRobin(S));
        if (R == 2 && S == 8)
            ok &= compare(sc, photo, cfg, {"motion_one_group", true, false, true}, 4, std::vector<int>((size_t)S, 3));
    }
    if (stage.empty() || stage == "smoke") ok &= livePhotoSwap();
    if (stage.empty() || stage == "nonlinear")
        for (int R : {2, 6, 16}) ok &= freezeCapture(R);
    std::printf("audio callback allocations=%zu\n", allocations);
    return ok && allocations == 0 ? 0 : 1;
}
