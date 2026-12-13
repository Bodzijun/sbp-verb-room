#pragma once

#include "geometry.hpp"
#include "layouts.hpp"
#include "rt_engine.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <new>
#include <sstream>
#include <thread>

#ifdef VERB_TEST_TRACK_LIVE_HEAP
#include <atomic>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif
#endif

namespace {
thread_local bool audioThread = false;
thread_local size_t audioAllocations = 0;
#ifdef VERB_TEST_TRACK_LIVE_HEAP
std::atomic<size_t> testLiveHeapBytes{0};

size_t testAllocationSize(void* p) noexcept {
#if defined(_WIN32)
    return _msize(p);
#elif defined(__APPLE__)
    return malloc_size(p);
#else
    return malloc_usable_size(p);
#endif
}
#endif
}

void* operator new(size_t n) {
    if (audioThread) ++audioAllocations;
    if (auto* p = std::malloc(std::max(size_t{1}, n))) {
#ifdef VERB_TEST_TRACK_LIVE_HEAP
        testLiveHeapBytes.fetch_add(testAllocationSize(p), std::memory_order_relaxed);
#endif
        return p;
    }
    throw std::bad_alloc();
}
void* operator new[](size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept {
#ifdef VERB_TEST_TRACK_LIVE_HEAP
    if (p) testLiveHeapBytes.fetch_sub(testAllocationSize(p), std::memory_order_relaxed);
#endif
    std::free(p);
}
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, size_t) noexcept { ::operator delete(p); }

namespace {
using namespace verb;
using Clock = std::chrono::steady_clock;
constexpr int block = 512;
int failures = 0, checks = 0;

void check(bool ok, const char* label) {
    ++checks;
    if (!ok) ++failures;
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", label);
}

EngineConfig config(bool shared, int rays = 8000) {
    EngineConfig cfg;
    cfg.erOrder = 1;
    cfg.tailRays = rays;
    cfg.manualWorker = true;
    cfg.tailThread = false;
    cfg.sharedTail = shared;
    cfg.rebuildWorkers = 2;
    cfg.tailRefreshMs = 0;
    cfg.maxEarlyDelaySec = .12;
    return cfg;
}

struct Audio {
    std::vector<std::vector<float>> in, out;
    std::vector<const float*> ip;
    std::vector<float*> op;
    explicit Audio(const Engine& e, int size = block)
        : in((size_t)e.numSources(), std::vector<float>((size_t)size)),
          out((size_t)e.numGroups() * e.numReceivers(), std::vector<float>((size_t)size)) {
        for (auto& row : in) ip.push_back(row.data());
        for (auto& row : out) op.push_back(row.data());
    }
    void tick(Engine& e, int repetitions = 1) {
        for (int i = 0; i < repetitions; ++i) {
            audioThread = true;
            e.process(ip.data(), op.data(), (int)out[0].size());
            audioThread = false;
        }
    }
};

Scene smallRoom(int sources = 1, int receivers = 2) {
    std::istringstream in(R"(
sr 48000
length 1.6
height 3
seed 103
detect_radius 0.65
material wall_mat 0.24 0.24 0.30 0.32 0.35 0.40 0.48 0.1 0.4
material curtain 0.40 0.45 0.60 0.67 0.64 0.61 0.62 0.2 0.5
material panel 0.12 0.14 0.16 0.18 0.22 0.28 0.31 0.1 0.6
floor wall_mat
ceiling wall_mat
wall 0 0 7 0 curtain
wall 7 0 7 5 wall_mat
wall 7 5 0 5 wall_mat
wall 0 5 0 0 wall_mat
source S 3.25 3.25 1.5 0 0
listener 3.5 2 1.5 0
receiver L 3.4 2 1.5 0 0
receiver R 3.6 2 1.5 0 0
#@verbroom-editor-v1 wall 0 "Curtain" "fabric" 0 0
#@verbroom-editor-v2 stateAxis 1 "Curtain" interp smooth minMs 35
#@verbroom-editor-v2 stateKey 1 0 "Closed" pos 0
#@verbroom-editor-v2 stateKey 1 4 "Half" pos 0.35
#@verbroom-editor-v2 stateKey 1 7 "Open" pos 1
#@verbroom-editor-v2 stateSet 1 4 group "fabric" wall_mat
#@verbroom-editor-v2 stateSet 1 7 group "fabric" panel
)");
    auto s = parseScene(in, "State Bank test room");
    s.sources.resize((size_t)sources, s.sources.front());
    for (int i = 0; i < sources; ++i) {
        auto& p = s.sources[(size_t)i];
        p.pos.x = 1.3 + ((i % 16) * .27);
        p.pos.y = 3.25 + (i % 4) * .19;
        p.pattern = .25 * (i % 3);
    }
    if (receivers != 2)
        s.receivers = makeReceiverArray(Layout::AmbiX3, s.listenerPos, 0., receivers);
    return s;
}

std::vector<float> impulse(Engine& e, int mask, int blocks, int source = -1) {
    Audio a(e);
    e.setSoloMask(mask);
    a.tick(e, 6);
    std::vector<float> result;
    result.reserve((size_t)blocks * block * a.out.size());
    for (size_t s = 0; s < a.in.size(); ++s)
        if (source < 0 || (size_t)source == s)
            a.in[s][0] = 1.f / (float)(s + 1);
    for (int i = 0; i < blocks; ++i) {
        a.tick(e);
        for (auto& row : a.out) result.insert(result.end(), row.begin(), row.end());
        for (auto& row : a.in) row[0] = 0.f;
    }
    return result;
}

bool byteEqual(const std::vector<float>& a, const std::vector<float>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

uint64_t impulseHash(const std::vector<float>& samples) {
    uint64_t hash = 14695981039346656037ull;
    const auto* bytes = reinterpret_cast<const unsigned char*>(samples.data());
    for (size_t i = 0; i < samples.size() * sizeof(float); ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

void drain(Engine& e, int maxSteps = 12) {
    Audio silence(e);
    for (int i = 0; i < maxSteps; ++i) {
        e.runWorkerStep();
        silence.tick(e, 2);
        const auto phase = e.stateTailStatus().phase;
        if (phase == StateTailPhase::Ready || phase == StateTailPhase::Unavailable) return;
    }
}

inline void drainMotion(Engine& e) {
    Audio silence(e);
    for (int i = 0; i < 128; ++i) {
        e.runWorkerStep();
        const auto stats = e.motionStats();
        const auto phase = e.stateTailStatus().phase;
        if (e.motionTailState() == Engine::MotionTailState::Ready && stats.transitionsDone == stats.transitionsStarted
            && phase != StateTailPhase::Preparing && phase != StateTailPhase::Stale) return;
        silence.tick(e, 8);
    }
}

Scene loadT0(const std::string& name) {
    std::ifstream file("out/R070/T0/scenes/" + name + ".txt");
    return parseScene(file, name);
}

Scene loadT0States(const std::string& name, std::vector<Scene>& refs) {
    refs = {loadT0(name + "_Closed")};
    if (name == "S2") refs.push_back(loadT0(name + "_Half"));
    refs.push_back(loadT0(name + "_Open"));
    auto state = refs.front();
    const std::string group = name == "S1" ? "Studio_Door" : name == "S2" ? "Wall_Curtain" : "Corridor_Doors";
    state.stateAxes = {{1, "Aperture", StateInterp::Linear, 50., {{0, 0., "Closed", {}}}}};
    for (size_t k = 1; k < refs.size(); ++k) {
        const auto* material = name != "S2" ? "Open_aperture" : k == 1 ? "Curtain_light_wall" : "Plaster";
        const auto isMaterial = [&](const Material& m) { return m.name == material; };
        auto replacement = std::find_if(state.mats.begin(), state.mats.end(), isMaterial);
        if (replacement == state.mats.end()) {
            const auto it = std::find_if(refs[k].mats.begin(), refs[k].mats.end(), isMaterial);
            if (it == refs[k].mats.end()) throw std::runtime_error("T0 material missing");
            state.mats.push_back(*it);
            replacement = state.mats.end() - 1;
        }
        state.stateAxes.front().keys.push_back({(int)k, (double)k / (refs.size() - 1), "Key " + std::to_string(k),
            {{StateOverrideTarget::Group, group, -1, (int)(replacement - state.mats.begin())}}});
    }
    std::istringstream reload(serializeScene(state, 17));
    return parseScene(reload, name + " Preview");
}

double bandEnergy(const std::vector<float>& x, int start) {
    constexpr int n = 240;
    double result = 0.;
    for (int bin = 20; bin <= 40; ++bin) {
        double re = 0., im = 0.;
        for (int i = 0; i < n; ++i) {
            const double phase = 2. * kPi * i / n;
            const double y = x[(size_t)(start + i)] * (.5 - .5 * std::cos(phase));
            re += y * std::cos(bin * phase);
            im += y * std::sin(bin * phase);
        }
        result += re * re + im * im;
    }
    return result;
}

} // namespace
