#include "rt_engine.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#if defined(_MSC_VER)
#include <malloc.h>
#endif
#include <sstream>
#include <stdexcept>

// R081-F1: the reference hashes were recorded with MSVC (x64 Release). Another compiler (GCC, Clang, clang-cl) may
// round differently, so only MSVC compares them; every other check runs on every compiler.
#if defined(_MSC_VER) && !defined(__clang__)
#define VERB_ECO_REFERENCE_HASHES 1
#else
#define VERB_ECO_REFERENCE_HASHES 0
#endif

namespace {
thread_local bool countAudioAllocations = false;
thread_local unsigned audioAllocations = 0;
}

void* operator new(std::size_t n) {
    if (countAudioAllocations) ++audioAllocations;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}

void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

void* operator new(std::size_t n, std::align_val_t alignment) {
    if (countAudioAllocations) ++audioAllocations;
    const auto align = static_cast<std::size_t>(alignment);
#if defined(_MSC_VER)
    if (void* p = _aligned_malloc(n ? n : 1, align)) return p;
#else
    void* p = nullptr;
    if (posix_memalign(&p, align, n ? n : 1) == 0) return p;
#endif
    throw std::bad_alloc();
}
void* operator new[](std::size_t n, std::align_val_t alignment) { return ::operator new(n, alignment); }
void operator delete(void* p, std::align_val_t) noexcept {
#if defined(_MSC_VER)
    _aligned_free(p);
#else
    std::free(p);
#endif
}
void operator delete[](void* p, std::align_val_t a) noexcept { ::operator delete(p, a); }
void operator delete(void* p, std::size_t, std::align_val_t a) noexcept { ::operator delete(p, a); }
void operator delete[](void* p, std::size_t, std::align_val_t a) noexcept { ::operator delete(p, a); }

namespace {
constexpr int blockSize = 256;

verb::Scene scene() {
    std::istringstream in(
        "sr 48000\nlength 1\nheight 5\norder 2\nrays 4096\nseed 17\n"
        "material A .16 .22 .24 .32 .44 .50 .62 .3 .5\n"
        "material B .12 .12 .11 .09 .07 .05 .04 .3 .5\n"
        "floor A\nceiling B\n"
        "wall -8 -9 8 -9 A\nwall 8 -9 8 9 B\nwall 8 9 -8 9 A\nwall -8 9 -8 -9 B\n"
        "listener 0 -2 1.6 90\n"
        "source Pair.1 -.09 2 1.4 -90 .5\nsource Pair.2 .09 2 1.4 -90 .5\n"
        "receiver L -.09 -2 1.6 145 .5\nreceiver R .09 -2 1.6 35 .5\n");
    return verb::parseScene(in, "eco-ci");
}

verb::EngineConfig config() {
    verb::EngineConfig cfg;
    cfg.tailThread = false;
    cfg.rebuildWorkers = 1;
    cfg.tailRays = 4096;
    return cfg;
}

struct Audio {
    std::array<float, 512> left{}, right{}, outL{}, outR{};

    void process(verb::Engine& engine, int frames=blockSize) {
        const float* in[]{left.data(), right.data()};
        float* out[]{outL.data(), outR.data()};
        countAudioAllocations = true;
        engine.process(in, out, frames);
        countAudioAllocations = false;
    }
};

struct Impulse {
    uint64_t hash = 14695981039346656037ull;
    double energy = 0.;
    int taps = 0;
    std::vector<float> samples;
};

Impulse impulse(verb::EngineConfig cfg) {
    verb::Engine engine(scene(), cfg);
    Audio audio;
    audio.left.front() = 1.f;
    audio.right.front() = 1.f;
    Impulse result;
    result.samples.reserve(384 * 2 * blockSize);
    for (int b = 0; b < 384; ++b) {
        audio.process(engine);
        audio.left.front() = 0.f;
        audio.right.front() = 0.f;
        for (const auto* channel : {&audio.outL, &audio.outR}) {
            for (int i = 0; i < blockSize; ++i) {
                const float sample = (*channel)[(size_t)i];
                if (!std::isfinite(sample)) throw std::runtime_error("Non-finite impulse sample");
                result.samples.push_back(sample);
                uint32_t bits;
                std::memcpy(&bits, &sample, sizeof(bits));
                result.hash = (result.hash ^ bits) * 1099511628211ull;
                result.energy += double(sample) * sample;
            }
        }
    }
    result.taps = engine.activeTaps();
    return result;
}

uint32_t maxUlpDiff(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.size() != b.size()) throw std::runtime_error("Size mismatch in ULP compare");
    uint32_t maxUlp = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i] == b[i]) continue;
        int32_t ia = 0, ib = 0;
        std::memcpy(&ia, &a[i], sizeof(ia));
        std::memcpy(&ib, &b[i], sizeof(ib));
        if (ia < 0) ia = int32_t(0x80000000u) - ia;
        if (ib < 0) ib = int32_t(0x80000000u) - ib;
        const uint32_t d = static_cast<uint32_t>(std::abs(int64_t(ia) - int64_t(ib)));
        if (d > maxUlp) maxUlp = d;
    }
    return maxUlp;
}

void compareWaveform(const std::vector<float>& base, const std::vector<float>& cand, double& relL2Out, double& corrOut) {
    double sumB2 = 0.0, sumC2 = 0.0, sumBC = 0.0, sumDiff2 = 0.0;
    for (size_t i = 0; i < base.size(); ++i) {
        const double x = base[i], y = cand[i];
        const double d = y - x;
        sumB2 += x * x;
        sumC2 += y * y;
        sumBC += x * y;
        sumDiff2 += d * d;
    }
    relL2Out = sumB2 > 0.0 ? std::sqrt(sumDiff2 / sumB2) : 0.0;
    corrOut = (sumB2 > 0.0 && sumC2 > 0.0) ? (sumBC / std::sqrt(sumB2 * sumC2)) : 1.0;
}

void switchProfile(const verb::EngineConfig& cfg) {
    audioAllocations = 0;
    verb::Engine engine(scene(), config());
    verb::Engine reference(scene(), config());
    Audio audio, unchanged;
    engine.setEcoConfig(false, cfg.ecoFlags, cfg.ecoPruneEps, cfg.ecoLinearDelayMs);
    int counts[3]{};
    float restoredPeakDifference = 0.f;
    double maxSteadyJump = 0.0, maxSwitchJump = 0.0;
    float prevL = 0.f, prevR = 0.f;
    unsigned sample = 0;
    for (int phase = 0; phase < 3; ++phase) {
        engine.setEco(phase == 1);
        for (int b = 0; b < 384; ++b) {
            for (int i = 0; i < blockSize; ++i, ++sample)
                audio.left[i] = audio.right[i] = .1f * std::sin(2.*verb::kPi*660.*sample/48000.);
            unchanged.left = audio.left;
            unchanged.right = audio.right;
            audio.process(engine);
            unchanged.process(reference);
            for (int i = 0; i < blockSize; ++i) {
                const float l = audio.outL[i], r = audio.outR[i];
                if (!std::isfinite(l) || !std::isfinite(r)) throw std::runtime_error("Non-finite switch output");
                const double jump = std::max(std::abs(double(l) - prevL), std::abs(double(r) - prevR));
                if (phase == 0 && b >= 64) maxSteadyJump = std::max(maxSteadyJump, jump);
                if (phase > 0 && b < 16) maxSwitchJump = std::max(maxSwitchJump, jump);
                prevL = l; prevR = r;
                const float delta = std::max(std::abs(l-unchanged.outL[i]),std::abs(r-unchanged.outR[i]));
                if (phase == 0 && delta != 0.f) throw std::runtime_error("Initial Off differs from reference");
                if (phase == 2 && b >= 380) restoredPeakDifference = std::max(restoredPeakDifference,delta);
            }
        }
        counts[phase] = engine.activeTaps();
    }
    const double seamRatio = maxSteadyJump > 0.0 ? (maxSwitchJump / maxSteadyJump) : 0.0;
    std::printf("switch taps=%d/%d/%d audio_allocations=%u restored_off_peak_diff=%.9g switch_seam_ratio=%.4f\n",
                counts[0],counts[1],counts[2],audioAllocations,restoredPeakDifference,seamRatio);
    if (counts[0] != counts[2] || counts[1] > counts[0] || audioAllocations || restoredPeakDifference >= 1e-6f || seamRatio >= 4.0)
        throw std::runtime_error("Switch, seam or allocation check failed");
}

void varyingBlocks(const verb::EngineConfig& cfg) {
    verb::Engine fixed(scene(),cfg), changing(scene(),cfg);
    Audio a,b;
    float maxDifference=0.f;
    std::vector<float> expectedAll, changingAll;
    expectedAll.reserve(100 * 1536 * 2);
    changingAll.reserve(100 * 1536 * 2);
    for (int repeat=0;repeat<100;++repeat) {
        std::array<float,1536> expectedL{},expectedR{};
        for (int offset=0;offset<1536;offset+=blockSize) {
            a.left[0]=a.right[0]=(repeat==0 && offset==0) ? 1.f : 0.f;
            a.process(fixed);
            std::copy_n(a.outL.begin(),blockSize,expectedL.begin()+offset);
            std::copy_n(a.outR.begin(),blockSize,expectedR.begin()+offset);
        }
        expectedAll.insert(expectedAll.end(), expectedL.begin(), expectedL.end());
        expectedAll.insert(expectedAll.end(), expectedR.begin(), expectedR.end());
        std::array<float,1536> gotL{},gotR{};
        int offset=0;
        for (const int size : {128,256,512,512,128}) {
            b.left[0]=b.right[0]=(repeat==0 && offset==0) ? 1.f : 0.f;
            b.process(changing,size);
            for (int i=0;i<size;++i) {
                if (!std::isfinite(b.outL[i]) || !std::isfinite(b.outR[i]))
                    throw std::runtime_error("Non-finite output after callback size change");
                gotL[(size_t)(offset + i)] = b.outL[i];
                gotR[(size_t)(offset + i)] = b.outR[i];
                maxDifference=std::max({maxDifference,std::abs(b.outL[i]-expectedL[offset+i]),
                                        std::abs(b.outR[i]-expectedR[offset+i])});
            }
            offset+=size;
        }
        changingAll.insert(changingAll.end(), gotL.begin(), gotL.end());
        changingAll.insert(changingAll.end(), gotR.begin(), gotR.end());
    }
    const uint32_t varyUlp = maxUlpDiff(expectedAll, changingAll);
    std::printf("vary_block flags=%d peak_diff=%.9g ulp=%u allocs=%u\n",cfg.ecoFlags,maxDifference,varyUlp,audioAllocations);
    if (maxDifference != 0.f || varyUlp != 0 || audioAllocations)
        throw std::runtime_error("Changing callback size changed the impulse or allocated");
}
}

int main(int argc, char** argv) try {
    if ((argc - 1) % 3 != 0)
        throw std::runtime_error("Usage: EcoCoreTest [flags epsilon linear_ms] ...");
    const auto base = impulse(config());
    if (!(base.energy > 0.)) throw std::runtime_error("Empty baseline impulse");

    if (argc == 1) {
        audioAllocations = 0;
        // Bit-identity: Off with ecoMode=true, ecoFlags=0 vs disabled (ecoMode=false)
        auto disabledCfg = config();
        disabledCfg.ecoMode = false;
        disabledCfg.ecoFlags = 0;
        auto offZeroFlags = config();
        offZeroFlags.ecoMode = true;
        offZeroFlags.ecoFlags = 0;
        const auto offA = impulse(disabledCfg);
        const auto offB = impulse(offZeroFlags);
        const uint32_t offUlp = maxUlpDiff(offA.samples, offB.samples);
        if (offUlp != 0 || offA.hash != offB.hash)
            throw std::runtime_error("Off vs disabled ULP check failed");

        struct CiProfile {
            const char* name;
            bool ecoMode;
            int flags;
            double eps;
            double linearMs;
            uint64_t expectedHashAvx2;
            uint64_t expectedHashPortable;
            int expectedTaps;
        };
        const CiProfile profiles[] = {
            {"Off",   false, 0, 0.01,  12.0, 0xf8aaba83ccc82edaULL, 0xde3bf84a68d4bb67ULL, 100},
            {"Eco-1", true,  1, 0.025, 12.0, 0x904e6fa58092528eULL, 0x50bf6b084e8b2512ULL, 44},
            {"Eco-2", true,  5, 0.16,  12.0, 0x3ebc26d6245607c6ULL, 0x5754a7a03355b5dfULL, 36},
        };
        for (const auto& pr : profiles) {
            auto cfg = config();
            cfg.ecoMode = pr.ecoMode;
            cfg.ecoFlags = pr.flags;
            cfg.ecoPruneEps = pr.eps;
            cfg.ecoLinearDelayMs = pr.linearMs;
            const auto a = impulse(cfg);
            const auto b = impulse(cfg);
            const double delta = 10. * std::log10(a.energy / base.energy);
            double relL2 = 0.0, corr = 1.0;
            compareWaveform(base.samples, a.samples, relL2, corr);
            const uint64_t expectedHash = VERB_REQUIRE_AVX2 ? pr.expectedHashAvx2 : pr.expectedHashPortable;
            std::printf("profile=%s avx2=%d flags=%d eps=%.4g linear_ms=%.4g hash=%016llx expected=%016llx taps=%d energy=%.12g delta_db=%+.6f rel_l2=%.6f corr=%.6f\n",
                        pr.name, VERB_REQUIRE_AVX2, cfg.ecoFlags, cfg.ecoPruneEps, cfg.ecoLinearDelayMs,
                        (unsigned long long)a.hash, (unsigned long long)expectedHash, a.taps, a.energy, delta, relL2, corr);
            if (a.hash != b.hash || a.taps != b.taps || a.energy != b.energy)
                throw std::runtime_error("Non-deterministic IR");
            if (a.taps != pr.expectedTaps)
                throw std::runtime_error("CI reference tap count mismatch");
#if VERB_ECO_REFERENCE_HASHES
            if (a.hash != expectedHash)
                throw std::runtime_error("CI reference hash mismatch");
#else
            std::printf("profile=%s reference hash not compared: recorded with MSVC, this build uses another compiler\n", pr.name);
#endif
            if (std::abs(delta) >= 0.5)
                throw std::runtime_error("Energy difference reaches 0.5 dB");
            varyingBlocks(cfg);
            if (cfg.ecoMode) switchProfile(cfg);
        }
        std::printf("ALL r080_eco_core CI checks passed (off_vs_disabled_ulp=%u, reference_hashes=%s)\n", offUlp,
                    VERB_ECO_REFERENCE_HASHES ? "compared" : "skipped (not MSVC)");
        return 0;
    }

    bool energyOk = true;
    for (int i = -2; i < argc; i += 3) {
        auto cfg = config();
        if (i > 0) {
            cfg.ecoFlags = std::atoi(argv[i]);
            cfg.ecoMode = cfg.ecoFlags != 0;
            cfg.ecoPruneEps = std::atof(argv[i + 1]);
            cfg.ecoLinearDelayMs = std::atof(argv[i + 2]);
        }
        const auto a = impulse(cfg);
        const auto b = impulse(cfg);
        const double delta = 10. * std::log10(a.energy / base.energy);
        std::printf("avx2=%d flags=%d eps=%.4g linear_ms=%.4g hash=%016llx taps=%d energy=%.12g delta_db=%+.6f\n",
                    VERB_REQUIRE_AVX2, cfg.ecoFlags, cfg.ecoPruneEps, cfg.ecoLinearDelayMs,
                    (unsigned long long)a.hash, a.taps, a.energy, delta);
        if (a.hash != b.hash || a.taps != b.taps || a.energy != b.energy)
            throw std::runtime_error("Non-deterministic IR");
        energyOk = energyOk && std::abs(delta) < .5;
        varyingBlocks(cfg);
        if (cfg.ecoMode) switchProfile(cfg);
    }
    if (!energyOk) std::fprintf(stderr, "ECO bench: energy difference reaches 0.5 dB\n");
    return energyOk ? 0 : 2;
} catch (const std::exception& error) {
    std::fprintf(stderr, "ECO bench: %s\n", error.what());
    return 1;
}
