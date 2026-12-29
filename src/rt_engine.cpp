#include "rt_engine.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <map>
#include <random>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <vector>
#include <utility>
#if VERB_REQUIRE_AVX2
#include <immintrin.h>
#endif

#include "dsp.hpp"
#include "creative_wet.hpp"
#include "geometry.hpp"
#include "tail.hpp"
#include "energy.hpp"
#include "motion_exterior_field.hpp"
#include "motion_grid.hpp"
#include "bake_pool.hpp"
#include "dispersion.hpp"
#if VERB_PHASE_TIMERS
#include "phase_timers.hpp"
#endif

// R080-D5: phase-timer hooks of the audio thread (see phase_timers.hpp). Without VERB_PHASE_TIMERS (verbcore, the
// plug-in) every hook expands to ((void)0) and the engine contains no timer code.
#if VERB_PHASE_TIMERS
#define VERB_PHASE_CAT2(a, b) a##b
#define VERB_PHASE_CAT(a, b) VERB_PHASE_CAT2(a, b)
#define VERB_PHASE_BEGIN() phaseBegin()
#define VERB_PHASE_END() phaseEnd()
#define VERB_PHASE(id) phaseSwitch(::verb::phase::id)
#define VERB_PHASE_PICK(fresh, oldId, newId) phaseSwitch((fresh) ? ::verb::phase::newId : ::verb::phase::oldId)
#define VERB_PHASE_SCOPE(fresh, oldId, newId) const PhaseScope VERB_PHASE_CAT(verbPhaseScope, __LINE__)( \
    *this, (fresh) ? ::verb::phase::newId : ::verb::phase::oldId)
#define VERB_PHASE_FRESH(fresh) (phaseFresh = (fresh))
#define VERB_PHASE_COUNT(event) phaseCount(::verb::phase::event)
#else
#define VERB_PHASE_BEGIN() ((void)0)
#define VERB_PHASE_END() ((void)0)
#define VERB_PHASE(id) ((void)0)
#define VERB_PHASE_PICK(fresh, oldId, newId) ((void)0)
#define VERB_PHASE_SCOPE(fresh, oldId, newId) ((void)0)
#define VERB_PHASE_FRESH(fresh) ((void)0)
#define VERB_PHASE_COUNT(event) ((void)0)
#endif

namespace verb {
namespace {

struct cf {
    float re, im;
};

class FFTf {
public:
    explicit FFTf(int n) : n_(n), rev_(n), twr_(n / 2), twi_(n / 2) {
        int lg = 0;
        while ((1 << lg) < n) ++lg;
        for (int i = 0; i < n; ++i) {
            int r = 0;
            for (int b = 0; b < lg; ++b)
                if (i & (1 << b)) r |= 1 << (lg - 1 - b);
            rev_[i] = r;
            if (i < r) swapPairs_.push_back({i, r});
        }
        for (int k = 0; k < n / 2; ++k) {
            double a = -2 * kPi * k / n;
            twr_[k] = (float)std::cos(a);
            twi_[k] = (float)std::sin(a);
        }
       #if VERB_REQUIRE_AVX2
        // Duplicate each scalar twiddle for interleaved real/imag lanes once,
        // rather than rebuilding SIMD vectors in every audio FFT butterfly.
        stageRe_.resize(2 * (n - 1)); stageIm_.resize(2 * (n - 1));
        for (int half = 1; half < n; half <<= 1) {
            const int step = n / (2 * half), offset = 2 * (half - 1);
            for (int k = 0; k < half; ++k) {
                stageRe_[offset + 2*k] = stageRe_[offset + 2*k + 1] = twr_[k*step];
                stageIm_[offset + 2*k] = stageIm_[offset + 2*k + 1] = twi_[k*step];
            }
        }
       #endif
    }
    void run(cf* a, bool inv) const {
       #if VERB_REQUIRE_AVX2
        const auto imaginarySign = _mm256_set1_ps(inv ? -0.f : 0.f);
       #endif
        for (const auto& sp : swapPairs_)
            std::swap(a[sp.first], a[sp.second]);
        if (n_ >= 2) {
            for (int i = 0; i < n_; i += 2) {
                const cf u = a[i], x = a[i + 1];
                a[i] = {u.re + x.re, u.im + x.im};
                a[i + 1] = {u.re - x.re, u.im - x.im};
            }
        }
        for (int len = 4; len <= n_; len <<= 1) {
            int half = len / 2, step = n_ / len;
            for (int i = 0; i < n_; i += len) {
                int k = 0;
               #if VERB_REQUIRE_AVX2
                for (; k + 4 <= half; k += 4) {
                    const int offset = 2 * (half - 1 + k);
                    const auto wr = _mm256_loadu_ps(stageRe_.data() + offset);
                    const auto wi = _mm256_xor_ps(_mm256_loadu_ps(stageIm_.data() + offset), imaginarySign);
                    const auto u=_mm256_loadu_ps(&a[i+k].re), x=_mm256_loadu_ps(&a[i+k+half].re);
                    const auto swapped=_mm256_permute_ps(x,0xb1); // [im,re] within each complex pair
                    const auto v=_mm256_addsub_ps(_mm256_mul_ps(x,wr),_mm256_mul_ps(swapped,wi));
                    _mm256_storeu_ps(&a[i+k].re,_mm256_add_ps(u,v));
                    _mm256_storeu_ps(&a[i+k+half].re,_mm256_sub_ps(u,v));
                }
               #endif
                for (; k < half; ++k) {
                    float wr = twr_[k * step], wi = inv ? -twi_[k * step] : twi_[k * step];
                    cf u = a[i + k], x = a[i + k + half];
                    float vr = x.re * wr - x.im * wi, vi = x.re * wi + x.im * wr;
                    a[i + k] = {u.re + vr, u.im + vi};
                    a[i + k + half] = {u.re - vr, u.im - vi};
                }
            }
        }
        if (inv) {
            float s = 1.f / n_;
            int i = 0;
           #if VERB_REQUIRE_AVX2
            const auto scale=_mm256_set1_ps(s);
            for (; i+4<=n_; i+=4) _mm256_storeu_ps(&a[i].re,_mm256_mul_ps(_mm256_loadu_ps(&a[i].re),scale));
           #endif
            for (; i < n_; ++i) { a[i].re *= s; a[i].im *= s; }
        }
    }
    int size() const { return n_; }

private:
    int n_;
    std::vector<int> rev_;
    std::vector<std::pair<int, int>> swapPairs_;
    std::vector<float> twr_, twi_;
   #if VERB_REQUIRE_AVX2
    std::vector<float> stageRe_, stageIm_;
   #endif
};

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void lowpass(double fc, double sr, double Q) {
        double w = 2 * kPi * fc / sr, c = std::cos(w), al = std::sin(w) / (2 * Q), a0 = 1 + al;
        b0 = (1 - c) / 2 / a0; b1 = (1 - c) / a0; b2 = b0;
        a1 = -2 * c / a0; a2 = (1 - al) / a0;
    }
    double run(double x) {
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

// Zero-latency band split by differences of FIRST-order lowpasses: bands sum exactly to the input.
// First order on purpose: all lowpasses stay within 90 degrees of each other, so weighting the bands with
// different gains (a reflection's material) gives a smooth response. Steeper (Butterworth) splits have
// mismatched phase at the crossovers and produced artificial notches of up to -7 dB on carpet/curtain reflections.
struct BandSplit {
    double a[NB - 1] = {};
    double y[NB - 1] = {};
    void init(double sr) {
        for (int i = 0; i < NB - 1; ++i) a[i] = 1.0 - std::exp(-2.0 * kPi * kBandHz[i] * std::sqrt(2.0) / sr);
    }
    void process(float x, float* frame) {  // frame[8]
        double lp[NB - 1];
        for (int i = 0; i < NB - 1; ++i) { y[i] += a[i] * (x - y[i]); lp[i] = y[i]; }
        frame[0] = (float)lp[0];
        for (int i = 1; i < NB - 1; ++i) frame[i] = (float)(lp[i] - lp[i - 1]);
        frame[NB - 1] = (float)(x - lp[NB - 2]);
        frame[7] = 0;
    }
};

struct Found {
    uint32_t key;
    uint32_t ordinal = 0; // direct, diffraction, then image traversal order
    double delay;  // samples
    Vec3 arrival{}; // world direction for cached early paths at coincident AmbiX receivers
    float amp[NB];
    float rg[16] = {};
    uint8_t variant = 0; // disambiguates diffracted routes of different state keys
};

constexpr uint32_t kDiffKey = 0x7FFFFFFFu;  // tap key of the edge-diffracted direct path

struct Tap {
    uint32_t key = 0;
    uint8_t variant = 0;
    bool linear = false;
    double d0 = 0, d1 = 0;
    double ref = 0;  // slowly smoothed true delay: the Doppler-free reference
    float g0[8] = {}, g1[8] = {};
    float rg0[16] = {}, rg1[16] = {};
    float fadeStart[NB] = {}, fadeTarget[NB] = {};
    int fadeLeft = 0, fadeTotal = 0;
    int glideIdx = 0, glideLen = 1;
    bool seen = false;
    bool jumpFadeIn = false;
    bool jumpFadeOut = false;
};

struct Node {
    Vec3 pos;
    int parent;
    int surf;
    int order;
    uint32_t key;
};

struct Slot {
    uint64_t revision = 0, sceneRevision = 0;
    size_t samples = 0;
    int partitions = 0; // immutable while published; worker may resize only an inactive slot
    std::vector<float> re, im;  // [receiver][partition][bin], owned by the first active group
    const Slot* sharedSpectrum = nullptr;
    const Slot& spectrum() const noexcept { return sharedSpectrum ? *sharedSpectrum : *this; }

    // Copy only publication metadata. The input history and mutable EQ state stay local.
    void shareImpulse(const Slot& owner) noexcept {
        sharedSpectrum = &owner;
        revision = owner.revision;
        sceneRevision = owner.sceneRevision;
        samples = owner.samples;
        partitions = owner.partitions;
        isJump = owner.isJump;
    }
    bool isJump = false;
    std::vector<double> bakeEnergy;
    std::vector<double> bakeWinEnergy,bakeWinEss; // P6: [window][receiver][band]
    std::array<double,8> bakePose{};
    mutable std::vector<std::array<std::array<float,NB>,kBakeWinCount>> bakeEqGain;
    mutable std::vector<std::array<std::array<float,NB-1>,kBakeWinCount>> bakeEqLp;   // P2/P6: per-receiver per-window one-pole memories
    mutable std::vector<uint64_t> bakeEqSeen;
    mutable uint64_t bakeJumpSeen=0;
    mutable uint64_t bakeInvalidSince=~0ull;  // P5: sample count when the baked projection was first lost (~0 = valid); bounds the gain hold
};

struct MotionPhoto {
    std::shared_ptr<const MotionGrid> grid;
    uint64_t request = 0, scene = 0, quality = 0;
    Vec3 listener{};
    MotionEnvelope listenerEnvelope{};
    std::vector<MotionEnvelope> listenerChannelEnvelopes;
    std::vector<Transducer> sources;
    std::vector<MotionEnvelope> envelopes;
    std::vector<MotionEnvelope> channelEnvelopes;
    std::vector<MotionEnvelope> photoWinEnergy;
    std::vector<int> slots;
    std::vector<float> feed;
    std::array<std::array<float, NB>, 2> zonedFeedNorm{};
    bool zonedFeed = false;
    int zonedRays = 0;
    double length = 0.;
    size_t samples = 0;
    size_t sampleLimit = 0; // bounded shared Motion photo for a two-room switching door
    int channelLimit = 0; // 0 includes all receivers; higher-order rooms can keep just ACN 0..3
    int exteriorKey = -1;
    MotionExteriorField::Sample exteriorReference;

    int tailChannels(int channels) const noexcept { return channelLimit ? channelLimit : channels; }
};

struct MotionGains {
    std::vector<MotionEnvelope> windows;
    std::vector<std::array<float, NB>> feed, feedStart, feedStep;
    bool absoluteFeed = false;
};

struct TailConv {
    int B = 0, P = 0, R = 0, bins = 0;
    int bakeSource=-1;
    int group = 0; // dense group index for shared late field
    std::array<std::vector<float>,NB> bakeWeights;
    std::vector<float> fdlRe, fdlIm;  // [partition][bin] ring of input spectra
    int head = 0;
    std::vector<float> prevIn, inAcc;
    Slot slot[3];
    std::atomic<int> pending{-1};
    std::atomic<bool> workerBusy{false};
    std::atomic<int> curAtomic{0};
    std::atomic<uint64_t> appliedRevision{0}, appliedScene{0};
    int cur = 0;
    int prev = -1;
    // Legacy output fade fields. E7 settle transitions use hoSlot plus the
    // secondary causal FDL below; hoAge includes the old-history drain.
    int longN = 0, longAt = 0;
    float rho = 0.f, rhoA = 0.f;      // correlation of the two outputs: starts from the IRs', then measured on the signals
    double cAB = 0, cAA = 0, cBB = 0;  // smoothed products of the two outputs during the long crossfade
    // per-source late field: the worker asks for a long crossfade of its next pending IR (written before `pending`)
    int longReq = 0;
    float rhoReq = 0.f;
    bool longFromPending = false;     // audio: the running long crossfade came from `pending` (cleared at its end)
    int hoSlot = -1, hoAge = 0;
    // E7: the new static normalization has its own causal input history. The
    // worker clears this inactive bank before publication; process never allocates.
    std::vector<float> freshRe, freshIm, freshPrev, freshIn;
    // E8: clean unboosted input history for per-source (!shared) jump handover abort.
    std::vector<float> cleanRe, cleanIm, cleanPrev, cleanIn;
    std::vector<uint8_t> fdlNz, freshNz, cleanNz;
    std::vector<float> preRe, preIm, preFreshRe, preFreshIm;
    std::vector<float> motionPreRe, motionPreIm, motionFreshPreRe, motionFreshPreIm;
    int motionSlices = 0, motionIncomingSlices = 0;
    int motionActivePre = -1, motionIncomingPre = -1;
    int preCurSlot = -1, preHoSlot = -1, prePendingSlot = -1, preDoneQ = 0;
    int preSplit[5] = {1, 1, 1, 1, 1};
    int preFreshSplit[5] = {1, 1, 1, 1, 1};
    int motionSplit[5] = {1, 1, 1, 1, 1};
    int motionFreshSplit[5] = {1, 1, 1, 1, 1};
    std::atomic<int> cleanSynced{0};
    uint64_t inputStart=0; int inputFadeBlocks=0;
    std::atomic<int> publishedHandover{-1};
    bool legacyHandover=false;
    std::array<float,NB> bandRho{};

};

// Immutable snapshot of everything geometric. The audio thread reads one World; the editor publishes a new one.
struct World {
    Scene sc;
    Geo geo;
    const bool pauseBake = sceneHasStateOverrides(sc);
    Scene lengthProbe;  // authored geometry/minimum, before generated furniture/absorption
    std::optional<MotionAnchorLayout> motionDoor;
    const char* motionDoorTopologyReason = nullptr;
    // R080-F5: pose graph of the same lengthProbe and listener, attached by the engine only under
    // EngineConfig::motionGraphBank. A graph with one opening is not used: motionDoor keeps that path.
    std::shared_ptr<const MotionPoseGraph> motionGraph;
    double tailAbsorption=1.;
    std::vector<std::array<float, NB>> refl;  // [surface][band] specular reflection amplitude
    uint64_t serial = 0;
    double constructionPoseScale=1.;
    double c = 343.2;                         // speed of sound for this temperature
    std::array<double, NB> airAmp{};          // per-metre amplitude factor of the air (temperature, humidity)
    // `sc` is the scene including its seeded clutter (capped so the total fits the engine)
    World(const Scene& s, int maxWalls, double absorption = 1., double minimumLength=-1.,
          const StateSurfaceMask* mask = nullptr)
        : sc(withClutter(withRoughness(s), maxWalls)), geo(sc, mask), lengthProbe(s), tailAbsorption(absorption) {
        if(minimumLength>=0)lengthProbe.length=minimumLength;
        if (pauseBake && sc.hasListener)
            motionDoor = findMotionAnchors(lengthProbe, sc.listenerPos, nullptr, &motionDoorTopologyReason);
        // Scale AFTER geometry generation: automation must not relocate clutter or change roughness.
        absorption = clampTo(absorption,.3,3.,1.);
        if (absorption != 1.) for (auto& m : sc.mats) for (int b=0;b<NB;++b)
            m.alpha[b] = std::clamp(m.alpha[b]*absorption,0.,std::max(0.,1.-m.tau[b]));
        c = speedOfSound(sc.tempC);
        for (int b = 0; b < NB; ++b) airAmp[(size_t)b] = std::pow(10.0, -airAbsDbPerM(kBandHz[b], sc.tempC, sc.humidity) / 20.0);
        refl.resize((size_t)geo.nSurf());
        auto fill = [&](std::array<float, NB>& r, const Material& m) {
            for (int b = 0; b < NB; ++b) r[(size_t)b] = (float)std::sqrt(reflEnergy(m, b) * (1 - scatterAt(m, b)));
        };
        for (int i = 0; i < geo.nSurf(); ++i) {
            if (i == geo.ceilId() && sc.ceilMat < 0) { refl[(size_t)i].fill(0.f); continue; }  // open sky outside the ceiling zones
            fill(refl[(size_t)i], geo.mat(i));
        }
        floorZoneRefl.resize(sc.floorZones.size());
        for (size_t i = 0; i < sc.floorZones.size(); ++i) fill(floorZoneRefl[i], sc.mats[(size_t)sc.floorZones[i].mat]);
        ceilZoneRefl.resize(sc.ceilZones.size());
        for (size_t i = 0; i < sc.ceilZones.size(); ++i) {
            if (sc.ceilZones[i].mat < 0) ceilZoneRefl[i].fill(0.f);
            else fill(ceilZoneRefl[i], sc.mats[(size_t)sc.ceilZones[i].mat]);
        }
    }
    std::vector<std::array<float, NB>> floorZoneRefl, ceilZoneRefl;
    struct AlreadyModeled {};
    World(AlreadyModeled, Scene modeled, const World& from)
        : sc(std::move(modeled)), geo(sc), lengthProbe(from.lengthProbe), motionDoor(from.motionDoor),
          motionDoorTopologyReason(from.motionDoorTopologyReason), motionGraph(from.motionGraph), tailAbsorption(from.tailAbsorption),
          refl(from.refl), serial(from.serial), constructionPoseScale(from.constructionPoseScale),
          c(from.c), airAmp(from.airAmp), floorZoneRefl(from.floorZoneRefl), ceilZoneRefl(from.ceilZoneRefl) {}
    // Specular reflection amplitude of surface `surf` at the hit point (x, y); floor and ceiling zones are looked up.
    bool exteriorMotionDoor() const noexcept { return motionDoor && motionDoor->exterior; }
    // R080-F5: a usable pose graph (two or more openings); null when the bank is off or the graph was refused.
    const MotionPoseGraph* motionPoseGraph() const noexcept {
        return motionGraph && motionGraph->ok() && motionGraph->apertureCount >= 2 ? motionGraph.get() : nullptr;
    }
    bool exteriorMotionGraph() const noexcept {
        if (const auto* graph = motionPoseGraph())
            for (int i = 0; i < graph->apertureCount; ++i)
                if (graph->apertures[(size_t)i].farRoom < 0) return true;
        return false;
    }
    const float* reflAt(int surf, double x, double y) const {
        if (surf == geo.floorId()) {
            const int z = zoneAt(sc.floorZones, x, y);
            return z >= 0 ? floorZoneRefl[(size_t)z].data() : refl[(size_t)surf].data();
        }
        if (surf == geo.ceilId()) {
            const int z = zoneAt(sc.ceilZones, x, y);
            return z >= 0 ? ceilZoneRefl[(size_t)z].data() : refl[(size_t)surf].data();
        }
        return refl[(size_t)surf].data();
    }
    World(const World&) = delete;
    World& operator=(const World&) = delete;
};

struct StateKeyTail {
    std::vector<Slot> slots; // receiver in the shared path, source in the per-source path
    std::vector<float> gain; // [receiver][source][band], with one padding band
    size_t samples = 0;
};

struct CollapsedStateTail {
    StateKeyTail tail;
    double x = -1.;
    size_t bytes = 0;
};

struct StateMemoryBudgetExceeded {};

#include "state_early_data.inc"

struct StateBank {
    std::shared_ptr<const World> world;
    uint64_t quality = 0, motion = 0;
    int baseBuild = 0;
    std::vector<double> pose; // one anchor for all keys in this publication
    size_t bytes = sizeof(StateBank);
    size_t memoryLimit = kStateBankMemoryBudget;
    std::array<StateKeyTail, kMaxStateKeys> keys;
    std::array<float, kMaxStateKeys - 1> correlation{{1.f, 1.f}};
    std::atomic<unsigned> ready{1}; // key 0 is the engine's regular tail
    unsigned skipped = 0;           // worker only
    bool buildFailed = false;
    bool earlyMemoryLimited = false;
    bool earlyPrepared = false;
    size_t earlyBytes = 0;
    std::shared_ptr<StateEarlyBank> early; // reused by pose-only replacements, worker ownership only
    std::atomic<StateEarlyBank*> pendingEarly{nullptr}, retiredEarly{nullptr};
    std::atomic<bool> earlyDisabled{false};
    std::unique_ptr<CollapsedStateTail> collapse; // worker only
    double rejectedCollapse = -1.; // worker only
    std::atomic<double> collapseRequest{-1.};
    std::atomic<CollapsedStateTail*> pendingCollapse{nullptr}, retiredCollapse{nullptr};

    bool matches(uint64_t scene, uint64_t q, uint64_t m) const noexcept {
        return world->serial == scene && quality == q && motion == m;
    }
};

struct StateTailPair {
    const StateKeyTail* first = nullptr;
    const StateKeyTail* second = nullptr;
    std::array<float, 2> gains{{1.f, 0.f}};
};

}  // namespace

static_assert(std::atomic<double>::is_always_lock_free, "RT decay automation requires lock-free double atomics");
static_assert(std::atomic<StateBank*>::is_always_lock_free, "State bank publication requires lock-free pointer atomics");
static_assert(std::atomic<CollapsedStateTail*>::is_always_lock_free, "State collapse requires lock-free pointer atomics");
static_assert(std::atomic<StateEarlyBank*>::is_always_lock_free, "Early state publication requires lock-free pointer atomics");

// Length probes deliberately use the authored geometry at EVERY scale. This retains
// the legacy unity probe and avoids a discontinuity from expanding clutter only at !=1.
static double cachedTailSeconds(Scene s, int order, double absorption, const std::function<bool()>& cancelled, const TailExecution& execution = {}) {
    return *cachedEffectiveTailSeconds(std::move(s), order, absorption, true, cancelled, execution);
}

struct Engine::Impl {
    std::mutex irSnapshotMx; // worker/control only; never acquired by process()
    std::mutex stateBudgetMx; // R081-F3: the spectrum budget of a Motion key photo whose sources build on two lanes
    std::atomic<uint64_t> publishedDiffractionMisses{0};
    Scene sc;
    EngineConfig cfg;
    std::atomic<double> roomTailLength{0.0};
    bool sharedLengthCheck = false;
    std::atomic<double> currentAbsorption{1.};
    int S, R;
    double sr, c;
    // geometry: audio thread uses `wd`; setScene() publishes through `pendingWorld`; the worker frees old worlds
    mutable std::mutex worldMx; // P4: const content-signature helpers lock it too (control/worker only)
    std::vector<std::shared_ptr<World>> worlds;
    std::shared_ptr<World> latest;
    std::shared_ptr<const Scene> analysisScene;
    uint64_t serialCounter = 0;
    World* wd = nullptr;
    std::atomic<World*> audioWorld{nullptr};
    std::atomic<World*> pendingWorld{nullptr};
    std::atomic<uint64_t> ackSerial{0}, geomSerial{0};
    std::atomic<bool> stateAxisPresent{false}, stateBakePaused{false};
    std::atomic<double> statePosition{0.};
    mutable std::mutex stateStatusMx; // control and worker only
    StateTailStatus stateStatus;
    uint64_t stateStatusScene = 0;
    std::chrono::steady_clock::time_point statePhaseSince{};
    std::chrono::steady_clock::time_point statePoseLastOutside{}; // worker only
    std::atomic<int> audibleStateKey{0};
    std::atomic<size_t> audibleStateSamples{0};
    std::atomic<StateTailRender> audibleStateRender{StateTailRender::Key};
    std::unique_ptr<StateBank> stateBankOwner; // worker only
    std::atomic<StateBank*> pendingStateBank{nullptr}, retiredStateBank{nullptr};
    std::unique_ptr<StateBank> stateBankReplacement; // worker only
    std::atomic<StateBank*> pendingStateReplacement{nullptr}, swappedStateBank{nullptr};
    int stateRejectedBuild = -1; // worker only
    StateBank* audioStateBank = nullptr;
    StateBank* audioStateReplacement = nullptr;
    StateTailPair stateFadeFrom, stateFadeTo;
    StateEarlyBank* audioStateEarly = nullptr;
    StateWeights motionEarlyWeights;
    int motionEarlyKeyA = 0, motionEarlyKeyB = 0;
    const StateKeyTail* stateFrom = nullptr;
    const StateKeyTail* stateTo = nullptr;
    CollapsedStateTail* stateCollapsed = nullptr;
    StateWeights stateRawWeights;
    int stateKeyA = 0, stateKeyB = 0;
    bool stateMixAllowed = false;
    bool retireAudioStateBank = false;
    double stateHeldX = -1.;
    uint64_t stateHeldSince = 0;
    std::array<float, 2> stateGainsStart{{1.f, 0.f}}, stateGainsEnd{{1.f, 0.f}};
    std::vector<std::array<float, 2>> stateBlockGains;
    std::vector<float> stateLegacyOutput;
    const float* stateFeed = nullptr;
    bool stateFeedMoving = false;
    std::vector<float> stateFeedRamp, stateFeedDelta;
    bool bakeWorkerPausedForStates = false;
    int maxWalls = 128;
    const Geo& G() const { return wd->geo; }
    std::array<double, NB> airAmp;                   // per-metre amplitude factor
    std::vector<Transducer> rcvLocal;                 // receivers relative to the listener (position rotated into listener frame)
    Vec3 l0;
    double yaw0 = 0;

    std::unique_ptr<std::atomic<double>[]> params;  // [S*4 sources (x,y,z,az)] + [4 listener]
    // per source
    struct Src {
        std::vector<float> ring;  // frames of 8 floats
        BandSplit split;
        TailConv tail;
        double lastPose[4] = {1e30, 0, 0, 0};    // pose the current tail IR was built for (worker)
        double lastPattern = -1, solvedPattern = -1;  // directivity the tail IR / the early paths were built for
        double lastLst[4] = {1e30, 0, 0, 0};     // listener pose it was built for
        uint64_t lastGeom = 0;                   // geometry serial it was built for
        uint64_t lastQuality = 0;
        uint64_t lastTraceQuality = 0;
        double solvedPose[4] = {1e30, 0, 0, 0};  // pose the early paths were solved for (audio thread)
        double solvedRawPose[4] = {1e30, 0, 0, 0};  // raw pose before Rule D (audio jump detection)
        std::vector<Vec3> hist;                  // source position at each control period (retarded-time delays)
        uint64_t period = 0;                     // index of the current control period
        uint64_t histMinPeriod = 0;              // earliest valid history period after a jump
        uint64_t earlyEpoch=0;
        int quiet = 0;                           // periods since the source/listener last moved
        int fadeLeftPeriods = 0;                 // remaining periods of jump crossfade
        int stillPeriods = 0;                    // P7: consecutive periods with unchanged resolved source position
        bool pendingSolve = false;               // P7: source needs an early-path solve on its next round-robin turn
        EarlyStateGains stateEarlyApplied = kBaseEarlyGains;
        double solvedEarlyG = 1.0;               // P8: earlyG value the source's taps were last scaled for
        bool dopplerSettling = false;            // P8: true while any tap has |tru - ref| > 1e-4 under dopK != 1
        Transducer t;
        DirectivityMailbox directivityState;
        std::atomic<uint64_t> directivitySerial{0};
        mutable uint64_t workerDirectivitySerial = ~0ull;
        mutable DirectivityState workerDirectivity; // constructor/worker only, never audio
        const DirectivityProfile* solvedDirectivity = nullptr;
        double lastBaseAmount = -1.0;
        double solvedAmount = -1.0;
        double directivityMultiplier = 1.0;
        bool solvedWithDirectivityOverlay = false;
        double solvedAimAz = 0.0, solvedAimEl = 0.0, solvedAimRoll = 0.0;
    };
    std::vector<std::unique_ptr<Src>> srcs;
    std::vector<uint8_t> spNeedSolve, spDoSolve;
    std::uint64_t occlusionPoints = 0;
    DirectOcclusionSnapshot occlusion{};
    std::vector<uint8_t> occlusionIndependent;
    int occlusionReceiverCount = 0;
    std::vector<double> spPatCache, spAmtCache, spAimAzCache, spAimElCache, spAimRollCache;
    std::vector<const DirectivityProfile*> spDirCache;
    std::vector<Vec3> spPnowCache;
    // R080-C1: manual ECO mode state (zero allocations on audio thread)
    std::atomic<bool> reqEcoMode{false};
    std::atomic<int> reqEcoFlags{0};
    std::atomic<double> reqEcoPruneEps{0.01};
    std::atomic<int> reqEcoKeepFirstN{8};
    std::atomic<double> reqEcoLinearDelayMs{12.0};
    std::atomic<unsigned> ecoConfigVersion{0};
    bool ecoE1Active = false, ecoE3Active = false;
    int ecoFlagsEff = 0, ecoKeepFirstNEff = 8;
    double ecoPruneEpsEff = 0.01, ecoLinearDelaySamples = 576.0;
    struct PruneItem {
        size_t idx = 0;
        double energy = 0.0;
        double rankEnergy = 0.0;
        bool protectedTap = false;
        bool wasActive = false;
    };
    std::vector<PruneItem> pruneScratch;
    std::vector<uint8_t> pruneKeepMask;
    int rrCursor = 0, rrStrideLast = 1;
    size_t ringMask = 0;
    std::vector<std::vector<Tap>> links;  // [s*R + r]
    // E3b: the way round the wall ends is a function of (source position, pickup position, needClear, world, speed of sound)
    // only. A source that stands still is solved again every control period while its delay history settles; the same
    // answer is replayed instead of searching again. [(s*RM + r)*2 + needClear]; filled on the audio thread only.
    // E3d: ... and the search itself is bounded. The one-end stage (linear in the walls, like the direct path) runs at once
    // and decides most queries exactly. A query that needs the multi-end search (pairs and triples of wall ends) becomes a
    // request; runDiffractionJobs() works on one request at a time with a fixed work budget per control period
    // (DiffractionSearch is resumable and bit-identical however it is split). Until the answer for the current positions
    // is there, the link follows the wall ends of its last answer, re-evaluated exactly at the current positions every
    // period (evalDiffSeq: legs, corners and needClear tested again, so a way that closes stops at once). A path that has
    // just closed fades out over kDiffHold periods unless the new answer arrives first; that is the longest a stale path
    // can sound. The constructor solves the initial positions completely, so a scene that does not move sounds as before.
    EarlySolveData baseEarlySolve;
    EarlySolveData* earlySolve = &baseEarlySolve;
    int64_t earlySoftLimit = 0;
    std::vector<double> pathPeakGain;
    bool warmingSoft = false;
    const World& earlyWorld() const { return earlySolve->world ? *earlySolve->world : *wd; }
    const Geo& earlyGeo() const { return earlyWorld().geo; }
    size_t solverLink(int source, int receiver) const {
        return (size_t)source * (coincidentOmni && earlySolve->world ? 1 : RM) + receiver;
    }
    uint64_t softEvals=0,softHits=0;
    static int64_t softWork(const SoftEdgeProfile& p){return p.boxes+p.walls+p.vertices+p.junctionRays+p.validationScans+4*p.knife+8*p.powers;}
    // E6: side 0 (receiver leg) also depends on the source position `far` (whole-path hand-over at vertical shared
    // edges for reflections on horizontal faces); it is part of the memo key (stored in `point`).
    bool cachedSoftLeg(int source,int receiver,int surf,int side,Vec3 a,Vec3 b,float* amp,bool warm=false,Vec3 far={}){
        if(!earlyWorld().sc.diffraction || (earlyGeo().freeScreenWalls.empty() && earlyGeo().screenRims.empty() && earlyGeo().legWelds.empty()))return transmitLeg(earlyGeo(),a,b,surf,-1,amp);
        const size_t slot=(solverLink(source, receiver)*earlySolve->stride+surf)*4+side+1;
        auto& m=earlySolve->soft[slot];
        const bool valid=m.serial==earlyWorld().serial && m.speed==c;
        const bool same=valid && a.x==m.a.x&&a.y==m.a.y&&a.z==m.a.z&&b.x==m.b.x&&b.y==m.b.y&&b.z==m.b.z
            && (side!=0 || (far.x==m.point.x&&far.y==m.point.y&&far.z==m.point.z));
        if(same)++softHits;
        else if(warm || (slot>=earlySolve->cursor && earlySolve->spent<earlySoftLimit)){
            const auto before=softProfile;float v[NB];std::fill_n(v,NB,1.f);
            const bool ok=softReflectionLeg(earlyGeo(),a,b,surf,-1,c,v,side==0?1:2,far);
            const auto after=softProfile;
            earlySolve->spent+=softWork(after)-softWork(before);++softEvals;
            if (p7Enabled && !warmingSoft) ++p7.validateSoftLegEvals;
            m.a=a;m.b=b;m.point=far;m.serial=earlyWorld().serial;m.speed=c;m.ok=ok;++m.generation;std::copy_n(v,NB,m.gain);
        } else {diffPendingNow=true;++softHits;if(slot>=earlySolve->cursor&&!earlySolve->deferred){earlySolve->deferred=true;earlySolve->next=slot;}}
        if(m.serial!=earlyWorld().serial || m.speed!=c)return false;
        // The surrounding tap solver already glides these bounded amplitudes over every control period.
        if(!m.ok)return false;
        for(int band=0;band<NB;++band)amp[band]*=m.gain[band];
        return true;
    }
    bool cachedSupport(int source,int receiver,int surf,Vec3 a,Vec3 b,Vec3& point,float* amp,bool warm=false){
        if(!earlyWorld().sc.diffraction)return crossSurface(earlyGeo(),a,b,surf,point);
        // Empty closed boxes use the original inexpensive face solver, with no memo work.
        if(earlyGeo().freeScreenWalls.empty() && earlyGeo().screenRims.empty() && !earlyGeo().freeReflectorHeights)return crossSurfaceLegacy(earlyGeo(),a,b,surf,point,c,amp);
        const size_t slot=(solverLink(source, receiver)*earlySolve->stride+surf)*4;
        auto& m=earlySolve->soft[slot];
        const bool valid=m.serial==earlyWorld().serial&&m.speed==c;
        const bool same=valid&&a.x==m.a.x&&a.y==m.a.y&&a.z==m.a.z&&b.x==m.b.x&&b.y==m.b.y&&b.z==m.b.z;
        if(same)++softHits;
        else if(warm || (slot>=earlySolve->cursor&&earlySolve->spent<earlySoftLimit)){
            const auto before=softProfile;const bool previous=profilingSoftLeg;profilingSoftLeg=true;
            float v[NB];std::fill_n(v,NB,1.f);Vec3 P;
            bool ok=crossSurfaceSoft(earlyGeo(),a,b,surf,P,c,v);
            profilingSoftLeg=previous;
            earlySolve->spent+=softWork(softProfile)-softWork(before)+1;++softEvals;
            if (p7Enabled && !warmingSoft) ++p7.validateSupportEvals;
            m.a=a;m.b=b;m.point=P;m.serial=earlyWorld().serial;m.speed=c;m.ok=ok;++m.generation;std::copy_n(v,NB,m.gain);
        } else {diffPendingNow=true;++softHits;if(slot>=earlySolve->cursor&&!earlySolve->deferred){earlySolve->deferred=true;earlySolve->next=slot;}}
        if(m.serial!=earlyWorld().serial||m.speed!=c||!m.ok)return false;
        point=m.point;for(int band=0;band<NB;++band)amp[band]*=m.gain[band];return true;
    }
    static constexpr int kDiffHold = 6;                 // periods (16 ms at 48 kHz / 128)
    DiffractionScratch quickScratch;                    // one-end stage (nodes only)
    DiffractionSearch quickSearch;
    uint64_t diffPeriod = 0, diffJumpEpoch = 0;
    int64_t diffBudget = 0;                             // work units per control period for the multi-end search
    mutable int64_t softEdgeUnitsNow = 0;
    int64_t diffUnitsNow = 0;                           // all diffraction work in the current period (one-end, follow, search)
    bool diffPendingNow = false;
    Engine::DiffractionStats dstats;
    std::vector<Found> found;
    std::vector<Node> nodes;
    std::vector<Transducer> rcvAbs;   // R*M virtual pickup points (receiver r, point k at r*M+k)
    std::vector<Transducer> rcvBase;  // R receivers at the current listener pose
    std::vector<Vec3> offs;           // pickup point offsets, M entries
    // Dense group indices cover only groups with sources, in output order.
    std::vector<int> groupIds, sourceGroupIndex;
    std::vector<int> emptyGroups;
    std::array<std::vector<int>, EngineConfig::maxGroups> groupSources;
    int groupRows = 0;

    // shared late field (cfg.sharedTail): one convolver per receiver, fed with per-source/per-band weighted sums
    bool shared = false;
    std::atomic<bool> sharedBusy{false};
    // [active group][receiver]. Group 0 owns the IR spectra and publishes slot swaps.
    std::vector<std::unique_ptr<TailConv>> sconv;
    std::vector<std::unique_ptr<TailConv>> sconvPool;  // retained inactive group convolvers to avoid reallocating FDL on live stem switches
    int tailPartitionsMax = 0;
    std::array<std::vector<float>, 2> lateGbuf;    // [r][s][8] target gains, double-buffered by the worker
    std::atomic<int> lateGcur{0};
    std::atomic<uint64_t> lateGserial{0};
    uint64_t lateGseen = 0;
    const float* lateGtarget = nullptr;
    std::vector<float> lateGuse;                   // gains actually applied (eased towards the target)
    // E4a: the audio thread copies every target it accepts into lateGlocal (lateGtarget points there).
    std::vector<float> lateGlocal, lateGjump0;
    std::array<uint64_t, 2> lateGepoch{{0, 0}}, lateGjumpSerial{{0, 0}};    // normalization epoch / jump tag of each lateGbuf
    int lateGjumpLeft = 0, lateGjumpTotal = 0;
    uint64_t audioLastJumpTag = 0;
    std::atomic<uint64_t> lateGseenPub{0};         // lateGseen, for the worker
    int gainMode = 0;                              // 0: the pre-E4a easing; 1: motion easing (slew-limited, ends exactly);
                                                   // 2: accept exact settle target; glide0 is the captured old-bank gain
    std::vector<float> glide0;
    int glideN = 1, glideAt = 0;
    std::vector<int> glideSteps;
    std::vector<float> feedA0,feedAd,feedB0,feedBd;
    uint64_t handoverStart = 0;
    bool handoverLegacy = false;
    bool jumpHandoverAbort = false;
    bool motionExact = false;                      // the accepted motion target is the exact settle-pose gain
    float slewUp = 1.f, slewDn = 1.f;
    std::atomic<uint64_t> streamPos{0};            // samples processed (audio writes, worker reads)
    std::atomic<uint64_t> audioEpoch{0};           // normalization epoch of the gains the audio thread applies
    std::atomic<uint64_t> jumpSerial{0};
    uint64_t audioJumpSeen = 0;
    std::atomic<uint64_t> workerJumpSeen{0};
    static_assert(std::atomic<uint64_t>::is_always_lock_free, "workerJumpSeen must be lock-free on all targets");
    // motion targets: triple buffer, worker -> audio
    std::array<std::vector<float>, 3> mBuf;
    std::array<uint64_t, 3> mEpoch{{0, 0, 0}}, mJumpSerial{{0, 0, 0}};
    std::array<bool, 3> mExact{{false, false, false}};
    std::atomic<int> mMid{1};
    int mBack = 0, mFront = 2;
    // settle transition, worker -> audio (worker writes only while transState == 0)
    struct Transition {
        std::vector<int> slotX, slotH;   // [R] IR of the new pose in the old normalization / exactly as a static engine
        std::vector<float> rho;          // [R] correlation of the old IR and slotX
        std::vector<float> gNew;         // [R*S*8] gains of the new pose, exactly as a static engine
        std::vector<float> cmul;         // [R*8] old-normalization gain -> new-normalization gain
        int fadeBlocks = 1;
        uint64_t epoch = 0;
    } trans;
    std::atomic<int> transState{0};      // 0 idle, 1 published, 2 crossfading, 3 normalization handover
    // worker-side motion state
    struct MotionRef {
        uint64_t epoch = 0;
        std::vector<double> E;           // [(s*R + r)*NB + b] late energy of each source (srcHist sums)
        std::vector<double> N;           // [r*NB + b] band energy of the normalized common IR
        std::vector<float> G;            // [R*S*8] the gains published with it
        double lst[4] = {0, 0, 0, 0};
        std::vector<std::array<double, 4>> pose;
        bool recValid = false;
        std::vector<std::array<double, NB>> rec, recSq;  // reciprocal trace at the reference pose
    } mref;
    uint64_t epochCounter = 0;
    mutable std::mutex epochMx;
    std::vector<std::pair<uint64_t, std::vector<double>>> epochN;  // recent epochs and their N
    std::vector<double> anchor, lastEstPose;
    bool anchorValid = false, pubIsRef = true;
    uint64_t anchorStream = 0, lastEstStream = 0, lastEstEpoch = ~0ull;
    std::chrono::steady_clock::time_point anchorWall{}, lastEstWall{}, lastLegacy{};
    std::vector<float> prevPub;                    // last published motion gains, in mref normalization
    std::atomic<unsigned long long> stLegacySwaps{0}, stTransStarted{0}, stTransDone{0}, stEstimates{0}, stHeld{0}, stPublished{0}, stAccepted{0}, stCancelled{0};
    std::atomic<double> stLastEstMs{0}, stMaxEstMs{0}, stLastRetraceMs{0}, stMaxRetraceMs{0};
    std::atomic<long long> stLastWork{0};
    std::array<std::atomic<double>, 4> stRefLst{};
    std::vector<float> lateY;                      // [R][ctrl] scratch
    std::vector<TailHist> shapedHist;
    std::vector<double> sourceSeconds;
    std::vector<double> sourcePhysicalSeconds;
    std::vector<TailHist> srcHist;                 // worker: cached late-field histogram per source
    std::vector<int> histRays;
    std::vector<bool> histSparse;
    TailHist cachedFinalizedAvg;                   // worker: cached pooled & finalized physical histogram
    std::vector<double> cachedE;
    int cachedUsedRays = 0;
    bool cachedSparse = false;
    mutable std::mutex diagnosticsMx;
    std::shared_ptr<const TailDiagnostics> diagnostics;
    std::shared_ptr<const AutoLevelEnergy> autoEnergy;
    std::vector<AutoLevelEnergy::Point> autoPoints;
    std::atomic<uint64_t> autoMovingUntil{0};

    void updateAutoPoint(int s, const Scene& scn, Transducer source, const std::vector<Transducer>& rc, const TailHist& h) {
        if (autoPoints.size() != (size_t)S) autoPoints.resize(S);
        auto& p = autoPoints[s]; p = {}; source.gainDb = 0;
        for (size_t r=0; r<rc.size(); ++r) {
            const auto ef = earlyFieldEnergy(scn, source, rc[r].pos, 0);
            for (int b=0;b<NB;++b) {
                p.direct[b] += ef.direct[b]/rc.size(); p.early[b] += ef.early[b]/rc.size();
                for(double v:h.h[r][b]) p.late[b] += v/rc.size();
            }
        }
    }
    void publishAutoEnergy() {
        auto p = std::make_shared<AutoLevelEnergy>(); p->points=autoPoints;
        std::atomic_store(&autoEnergy, std::shared_ptr<const AutoLevelEnergy>(p));
    }
    std::atomic<double> poseScaleReady{1.};
    std::atomic<double> requestedPredelay{0}, requestedWidth{100}, requestedDuck{0}, requestedRelease{300};
    std::atomic<bool> requestedFreeze{false};
    std::atomic<float> publishedDuck{0};
    // R080-D2: room decay of the Freeze network, fitted by whichever thread changes it; process() only copies the bank.
    FreezeDecayExchange freezeDecay;
    WetPredelay wetPredelay; TailFreeze tailFreeze; WetDuck wetDuck;
    std::atomic<bool> freezeAvailable{true};
    std::vector<std::pair<int,int>> widthPairs;
    std::vector<float> creativeTail, creativeDirect,creativeFrame,creativeHeld;
    float widthCurrent=1;
    std::atomic<int> soloMask{0};
    std::atomic<float> reverbMix{1.f};
    float componentGain[3] = {1.f, 1.f, 1.f};
    float componentTarget[3] = {1.f, 1.f, 1.f};
    float componentStep[3] = {};
    int componentRamp[3] = {};
    double sLastLst[4] = {1e30, 0, 0, 0};
    uint64_t sLastGeom = 0;
    uint64_t sLastQuality = 0, workerQuality = 0;
    uint64_t sLastTraceQuality = 0, workerTraceQuality = 0;
    std::atomic<int> requestedRays{20000};
    std::atomic<bool> requestedAdaptive{false};
    std::atomic<uint64_t> qualitySerial{0}, traceQualitySerial{0};
    std::array<std::atomic<double>, 3> requestedDecay{{1., 1., 1.}};
    std::atomic<double> renderedSeconds{0.};
    int M = 1, RM = 0;
    bool coincidentOmni = false;
    bool ambisonicReceivers = false;
    bool projectCachedEarly = false; // audio side, while a keyed Motion early bank is active
    std::vector<float> omniU, omniV;
    double lastSpread = -1;
    double earlyG = 1.0, lastEarlyG = 1.0, lastEarlyDb = 1e30;
    float tailGa = 1.f, tailGb = 1.f;  // tail gain at the start / end of the control period (eased towards the setting)
    double dopK = 1.0, lastDopK = 1.0, dopA = 0.0;  // Doppler strength and per-period smoothing of the reference delay (tau 10 s)
    static constexpr int kVelvetN = 48;     // pulses per decorrelator
    std::vector<int> vPos;                  // [receiver*kVelvetN + k] pulse delays (samples)
    std::vector<float> vSgn, vHist;         // pulse signs; per-receiver history of the early-reflection sum
    size_t vMask = 0;
    std::vector<float> tmpEarly, sbA, sbB;  // sbA/sbB: folded frame streams of one tap
    std::vector<float> componentMix;
    float diffG = 0.f;                    // smoothed diffusion amount 0..1 (0 = bypass)
    double lastListener[4] = {1e30, 0, 0, 0};
    double lastRawListener[4] = {1e30, 0, 0, 0};
    SurfaceSideHist audioLstHist, workerLstHist;
    std::vector<SurfaceSideHist> audioSrcHist, workerSrcHist;
    uint64_t workerHistJumpSeen = 0;
    std::vector<double> rawAnchor;
    bool firstSolve = true;
    bool listenerMoved = true;
    bool lmovedNow = false;

    uint64_t gcount = 0;
    int B = 0;
    std::vector<float> tailRing;  // [receiver][ringSize]
    // Shared scratch for sequential convolution calls on the audio thread.
    mutable std::vector<int> activePartitions, activeFdlSlots;
    size_t tailMask = 0;
    std::vector<float> tmpOut, tailTmp, accRe, accIm, accRe2, accIm2;
    // P2/P6: pending baked equalizer for the next inverse() (set by bakeEqualize inside accumulate), and the fresh bank kept apart
    // while it is pending (the equalizer must only see the old bank).
    mutable const Slot* eqSlot = nullptr;
    mutable int eqR = 0;
    mutable bool eqPending = false, eqFilter = false, eqHasFresh = false;
    mutable std::array<std::array<float, NB>, kBakeWinCount> eqOldWin{}, eqNewWin{};
    std::array<int, kBakeWinCount> eqWinEndK{};
    float eqA[NB] = {};
    mutable std::vector<float> eqWinRe, eqWinIm;
    // R080-D3: when set, eqApplyBank reads window w from here (a Motion pre-accumulator, B + 1 bins) instead of
    // eqWinRe/Im; set right before inverse() and cleared by it, so no copy of the four windows is made.
    std::array<const float*, kBakeWinCount> eqSrcRe{}, eqSrcIm{};
    std::vector<float> eqWinTmp, eqFreshOut;
    std::vector<cf> fftBuf;
    FFTf fft;
    int tapsActive = 0;
    std::atomic<int> refreshCount{0};
    mutable uint64_t tailWorkCur = 0;
    uint64_t tailWorkCalls = 0, tailWorkLast = 0, tailWorkMax = 0, tailWorkTotal = 0;

#if VERB_PHASE_TIMERS
    // R080-D5: exclusive thread-CPU accounting of one process() call by phase (test builds only).
    struct PhaseState {
        bool on = false;
        int current = 0;
        std::uint64_t last = 0;
        ::verb::phase::Block block{};
    } phaseState;
    bool phaseFresh = false;  // the key being rendered belongs to the incoming bank
    int phaseSwitch(int id, bool entered = true) noexcept {
        if (!phaseState.on) return id;
        const std::uint64_t now = ::verb::phase::now();
        auto& block = phaseState.block;
        block.ticks[phaseState.current] += now - phaseState.last;
        ++block.reads;
        phaseState.last = now;
        const int previous = phaseState.current;
        phaseState.current = id;
        if (entered) ++block.calls[id];
        return previous;
    }
    void phaseCount(int event) noexcept {
        if (phaseState.on) ++phaseState.block.events[event];
    }
    struct PhaseScope {
        Impl& engine;
        int previous;
        PhaseScope(Impl& e, int id) noexcept : engine(e), previous(e.phaseSwitch(id)) {}
        ~PhaseScope() { engine.phaseSwitch(previous, false); }
    };
    void phaseBegin() noexcept {
        phaseState.on = ::verb::phase::enabled();
        if (!phaseState.on) return;
        phaseState.block = {};
        phaseState.block.fpControl = ::verb::phase::fpControl();
        phaseState.block.reads = 1;
        phaseState.block.calls[::verb::phase::Other] = 1;
        phaseState.current = ::verb::phase::Other;
        phaseState.last = ::verb::phase::now();
    }
    void phaseEnd() noexcept {
        if (!phaseState.on) return;
        phaseSwitch(::verb::phase::Other, false);
        auto& block = phaseState.block;
        block.total = 0;
        for (auto ticks : block.ticks) block.total += ticks;
        ::verb::phase::publish(block);
        phaseState.on = false;
    }
#endif

    bool p7Enabled = false;
    struct P7Prof {
        uint64_t processCalls = 0, processTotalNs = 0;
        uint64_t startPeriodCalls = 0, startPeriodTotalNs = 0;
        uint64_t spSetupNs = 0, spPoseNs = 0, spBuildImagesNs = 0;
        uint64_t spSolveDirectNs = 0, spSolveValidateNs = 0, spSolveTapsNs = 0, spDiffJobsNs = 0;
        uint64_t spSourceSkips = 0, spSourceSolves = 0;
        uint64_t validateCalls = 0, validateSupportEvals = 0, validateSoftLegEvals = 0;
        uint64_t validateAmpMemoHit = 0, validateAmpMemoEval = 0, validateAmpMemoDeferred = 0;
        uint64_t bandSplitNs = 0, lateFeedNs = 0, renderTapsNs = 0, diffuseNs = 0;
        uint64_t creativeWetNs = 0, endPeriodNs = 0, tailBlockNs = 0;
        uint64_t tapsSkipped = 0, tapsStat = 0, tapsMoving = 0;
        std::atomic<uint64_t> workerStepCalls{0}, workerRebuilds{0}, workerRebuildsCancelled{0};
        std::atomic<uint64_t> workerMotionEsts{0}, workerRebuildNs{0}, workerMotionEstNs{0}, workerBakeStepNs{0};
        std::atomic<uint64_t> workerSettleTriggers{0}, workerLegacyTriggers{0}, workerJumpTriggers{0};
        std::atomic<uint64_t> motionPhotoBuilds{0}, motionGridBuilds{0}, motionAnchorBuilds{0}, motionAnchorNs{0};
    } p7;

    std::atomic<bool> running{true};
    std::thread worker;
    // Worker owns the inactive bank until publishing it. Audio acknowledges
    // the new bank only after the old convolver history drains.
    MotionPhoto motionPhotos[2];
    MotionGains motionGains[2];
    struct MotionFieldCache {
        using Bands = std::array<std::array<float, NB>, kMaxMotionChannels>;
        struct Source {
            std::array<double, 5> pose{};
            const DirectivityProfile* profile = nullptr;
            uint64_t profileRevision = 0;
            std::array<double, 4> profilePose{};
            bool valid = false;
            bool exteriorStatic = false, exteriorSettled = false;
            MotionEnvelope exteriorRatio{};
            MotionEnvelope now{};
            std::array<MotionEnvelope, kMaxMotionChannels> nowWindow{}, photoWindow{};
            Bands nowBand{}, photoBand{};
        };
        std::array<double, 3> listener{};
        bool listenerValid = false, photoValid = false;
        bool exteriorValid = false;
        Vec3 exteriorListener{};
        const void* exteriorField = nullptr; // R080-F6: the field the cache holds (a graph changes the opening)
        double listenerDisp = 0.;
        float listenerLower = 0.f; // the bound of listenerRatio it was computed with (R080-F8)
        bool referenceValid = false; // listenerRatio relative to `reference`, not the photo's pose (R080-F8)
        Vec3 reference{};
        float shadow = 0.f;
        MotionEnvelope listenerRatio{}, photoPower{};
        std::array<MotionEnvelope, kMaxMotionChannels> listenerChRatio{};
        std::vector<Source> source;
    };
    MotionFieldCache motionFields[2];
    struct MotionSourcePower {
        MotionEnvelope desiredScalar{}, fedScalar{};
        std::array<MotionEnvelope, kMaxMotionChannels> desiredCh{}, fedCh{};
        MotionFieldCache::Bands targetFeed{};
        Vec3 fieldPosition{};
        MotionEnvelope sourceField{};
        std::array<MotionEnvelope, kMaxMotionChannels> sourceChannels{};
        bool fieldValid = false, sharesValid = false;
    };
    struct MotionStateLane {
        Slot projection; // shared spectrum, private window EQ for this stem
        std::vector<float> re, im, prev, input;
        std::vector<uint8_t> nonzero;
        std::vector<float> preRe, preIm;
        int head = 0;
        int split[5] = {};
        int slices = 0;
    };
    struct MotionStateKey {
        MotionPhoto photo;
        StateKeyTail tail;
        MotionGains gains;
        MotionFieldCache fields;
        std::vector<MotionSourcePower> sourcePower;
        std::vector<MotionStateLane> lanes;
    };
    struct MotionAnchorBank {
        using StereoFeed = std::array<std::array<float, NB>, 2>;
        struct SourceFeed {
            struct Frame {
                struct Sample { Vec3 source; StereoFeed gain; };
                std::atomic<unsigned> sequence{0};
                std::array<std::atomic<double>, 3> source;
                std::array<std::atomic<float>, 2 * NB> bands;
                std::optional<Sample> read() const noexcept {
                    const auto before = sequence.load();
                    if (!before || (before & 1)) return {};
                    Sample result{{source[0].load(), source[1].load(), source[2].load()}, {}};
                    for (size_t r = 0; r < result.gain.size(); ++r)
                        for (int b = 0; b < NB; ++b) result.gain[r][b] = bands[r * NB + b].load();
                    if (before != sequence.load()) return {};
                    return result;
                }
                void write(const Sample& value) noexcept {
                    sequence.fetch_add(1);
                    source[0].store(value.source.x);
                    source[1].store(value.source.y);
                    source[2].store(value.source.z);
                    for (size_t r = 0; r < value.gain.size(); ++r)
                        for (int b = 0; b < NB; ++b) bands[r * NB + b].store(value.gain[r][b]);
                    sequence.fetch_add(1);
                }
            };
            static_assert(std::atomic<float>::is_always_lock_free && std::atomic<double>::is_always_lock_free);
            std::array<std::array<Frame, kMaxStateKeys>, MotionAnchorLayout::count> frames;
            Vec3 lastPosition{}; // worker only
            bool measured = false;
        };
        static constexpr size_t extra = MotionAnchorLayout::count - 1;
        MotionAnchorLayout layout;
        std::unique_ptr<SourceFeed[]> liveFeed;
        size_t nextLiveSource = 0; // worker only
        std::vector<MotionExteriorField> exteriorFields;
        std::array<std::array<std::unique_ptr<MotionStateKey>, kMaxStateKeys>, extra> keys;
        std::array<std::array<float, kMaxStateKeys - 1>, extra> keyCorrelation{};
        std::array<std::array<float, kMaxStateKeys>, extra> anchorCorrelation{};
        std::array<std::vector<std::array<float, 2>>, extra> keyGains;
        std::vector<std::array<float, 2>> gains;
        size_t bytes = 0;
        std::array<int, 2> pair{{0, 0}};
        Vec3 lastListener{};
        MotionAnchorLayout::Sample target;
        float position = -1.f;
        float handoverPose = -1.f; // a bounded handover holds one listener photo per generation
    };
    // R080-F5: photos of a pose graph with two or more openings, node x key (B-lite step 2). Node 0 is the root
    // room and its photos are the base set itself (MotionStateSet::keys and the base photo), built first and
    // published before the bank. Later worker steps trace the bank node by node (unpublished staging) and attach
    // the complete bank to the live set under irSnapshotMx; it is released with the set (the D3 reclamation path,
    // never on the audio thread). Built only under EngineConfig::motionGraphBank. R080-F6: the audio thread
    // reads it through MotionStateSet::graphLive (MotionGraphControl); the gain vectors are its audio scratch.
    struct MotionGraphBank {
        enum class Profile : unsigned char { None, Full, ShortTail, RoomPoses };
        MotionPoseGraph graph;    // keepRoomPoses() applied for the two-pose profiles
        Profile profile = Profile::Full;
        unsigned keyMask = 1;     // keys with their own photo; the others alias key 0 as in MotionAnchorBank
        bool shortTail = false;   // the plan bounded the generation's photos to 2 s
        int partitions = 0;       // longest photo of the bank (the live set keeps its own value until F6)
        std::array<std::array<std::unique_ptr<MotionStateKey>, kMaxStateKeys>, kMaxMotionPoses> keys; // [node][key], node 0 empty
        std::array<std::array<float, kMaxStateKeys>, kMaxMotionPoseEdges> edgeCorrelation{};   // rho(a, b) per key
        std::array<std::array<float, kMaxStateKeys - 1>, kMaxMotionPoses> keyCorrelation{};    // rho(k - 1, k) per node
        // rho of every node pair per key: a direct two-node slide where locate() switches without a shared edge.
        std::array<std::array<std::array<float, kMaxStateKeys>, kMaxMotionPoses>, kMaxMotionPoses> switchCorrelation{};
        std::array<std::array<signed char, kMaxMotionPoses>, kMaxMotionPoses> next{}; // first hop a -> b (BFS), -1 none
        std::array<std::vector<MotionExteriorField>, kMaxMotionApertures> exteriorFields;     // [aperture][key], exterior only
        std::array<std::array<std::array<MotionExteriorField::Sample, kMaxMotionApertures>, kMaxStateKeys>,
                   kMaxMotionPoses> exteriorReference{}; // field cell of every node photo, per exterior aperture
        // Audio scratch, sized on the worker; written by the audio thread through the published (const) bank.
        mutable std::array<std::vector<std::array<float, 2>>, kMaxMotionPoses> keyGains; // key pair of each node
        mutable std::vector<std::array<float, 2>> gains;                                 // the node pair
        size_t bytes = 0, estimate = 0;
        double seconds = 0.;
    };
    // R080-F6: the audio controller of a pose-graph bank (audio thread only, B-lite step 3). It mixes two nodes x
    // two keys: the pair (a, b) is latched for an FFT block, as the anchors of one opening, and `position` (the
    // weight of b) slews at 0.05 s per pose unit. A different target edge is reached along next[][] through the
    // shared node; two outside nodes of different exterior openings slide directly (switchCorrelation).
    struct MotionGraphControl {
        const MotionGraphBank* bank = nullptr; // graphLive latched at the start of an FFT block (then fed)
        bool active = false;      // the graph renders this FFT block; else node 0 and the keys as before the bank
        bool started = false;     // the set has played a control period
        bool fresh = false;       // the bank came with the set (offline copy): start where the listener is
        uint64_t warmUntil = 0;   // a bank that joins a playing set: its shared lanes fill first
        std::array<int, 2> pair{{0, 0}};
        float position = 0.f;     // weight of pair[1]
        float aim = 0.f;          // where position heads within the pair (decided at the block start)
        bool direct = false;      // pair is a direct two-node slide, not a graph edge
        int edge = -1;            // graph edge of the pair (-1: one node or a direct slide)
        int aperture = -1;        // committed aperture (hysteresis of locate())
        uint64_t switches = 0;    // committed aperture changes (diagnostics)
        MotionPoseLocation target;
        Vec3 lastListener{};
        bool located = false;
        int handoverNode = -1;    // a bounded handover holds one node per generation
        std::array<float, kMaxMotionApertures> shadows{}; // listener shadow of each opening (layout.sample)
        std::array<bool, kMaxMotionPoses> heard{};        // node photos rendered last period (else their gains snap)
        uint32_t entered = 0;     // nodes that joined the pair at this block's start (bit per node)
    };
    // R080-F6: what motionUpdateGains takes from the spatial bank of a photo: the anchors of one opening, or the
    // photo's own opening in the pose graph. Shadow and side of the partition, the exterior field and the photo's cell.
    struct MotionSpatialView {
        const MotionAnchorLayout* layout = nullptr;
        const MotionExteriorField* exterior = nullptr;
        MotionExteriorField::Sample reference{};
        Vec3 position{};          // listener of the exterior field
        float shadow = 0.f;
        const MotionAnchorBank* anchors = nullptr; // live feeds of a zoned roof (one opening only)
        int anchorIndex = 0;
    };
    // What the base-set step decided for the bank of a generation (worker only).
    struct MotionGraphPlan {
        MotionPoseGraph graph;
        MotionGraphBank::Profile profile = MotionGraphBank::Profile::Full;
        unsigned keyMask = 1;
        bool shortTail = false;
        size_t snapshot = 0, estimate = 0; // one node (all built keys), whole bank
        double baseSeconds = 0.;
    };
    struct MotionStateSet {
        std::shared_ptr<const World> world;
        std::array<std::unique_ptr<MotionStateKey>, kMaxStateKeys> keys;
        std::array<size_t, kMaxStateKeys> keyBytes{};
        std::unique_ptr<MotionAnchorBank> anchors;
        bool anchorsLimited = false;
        // R080-F5 (EngineConfig::motionGraphBank): the pose-graph bank. `graph` is set once, complete, by the worker
        // under irSnapshotMx; graphLive publishes it to the audio thread (read from F6 on).
        std::unique_ptr<MotionGraphPlan> graphPlan;
        std::unique_ptr<MotionGraphBank> graph;
        std::atomic<const MotionGraphBank*> graphLive{nullptr};
        bool graphLimited = false;
        MotionGraphControl graphControl; // R080-F6, audio thread only
        std::array<float, kMaxStateKeys - 1> correlation{{1.f, 1.f}};
        std::vector<MotionSourcePower> basePower;
        unsigned ready = 1;
        unsigned alternate = 0;
        size_t bytes = sizeof(MotionStateSet);
        int partitions = 0;

        // The axis pair is latched for the whole FFT block, including preslices.
        StateWeights weights;
        std::array<int, 2> pair{{0, 0}};
        std::vector<std::array<float, 2>> blockGains;
        double heldX = -1.;
        uint64_t heldSince = 0;
    };
    static_assert(std::atomic<MotionStateSet*>::is_always_lock_free, "Motion state publication must be lock-free");
    std::unique_ptr<MotionStateSet> motionStateSets[2]; // worker ownership, published with motionPending
    std::atomic<MotionStateSet*> pendingMotionState{nullptr};
    MotionStateSet* audioMotionStates[2]{};
    std::array<uint64_t, 3> rejectedMotionState{}; // worker only
    const char* motionStateFailure = ""; // worker only, for rejectedMotionState
    bool motionAnchorBudgetRejected = false;
    std::atomic<int> releasedMotionState{-1};
    int motionStateDrain = -1; // audio only
    bool leaveMotionState = false;
    std::vector<float> motionDrive, motionDriveSum, motionFeedScratch;
    std::shared_ptr<const MotionGrid> workerGrid;
    uint64_t workerGridScene = 0, workerGridQuality = 0;
    std::atomic<uint64_t> motionRequest{0}; // odd = enabled, upper bits distinguish toggles
    std::atomic<uint64_t> motionReadyRequest{0}, motionReadyScene{0}, motionReadyQuality{0};
    std::atomic<int> motionPending{-1}, motionPublished{-1};
    int motionActive = -1, motionIncoming = -1; // audio only
    bool motionAudio = false, motionWorkerWasOn = false;
    uint64_t motionNeutralUntil = 0; // audio only, one FFT block at a mode boundary
    float motionMaxStep = 1.f;

    Impl(const Scene& scene, const EngineConfig& c_)
        : sc(scene), cfg(c_), S((int)scene.sources.size()), R((int)scene.receivers.size()), sr(scene.sr),
          c(speedOfSound(scene.tempC)), fft(c_.tailBlock * 2),
          bakeObjectRevision((size_t)scene.sources.size() + 1) {
        if (!scene.stateAxes.empty()) {
            const auto state = validateSceneStates(scene);
            if (!state.ok) throw SceneStateError(state.reasonCode, state.message);
        }
        if (const char* pe = std::getenv("VERB_P7_PROFILE")) p7Enabled = (std::atoi(pe) != 0);
        reqEcoMode.store(cfg.ecoMode, std::memory_order_relaxed);
        reqEcoFlags.store(cfg.ecoFlags, std::memory_order_relaxed);
        reqEcoPruneEps.store(cfg.ecoPruneEps, std::memory_order_relaxed);
        reqEcoKeepFirstN.store(cfg.ecoKeepFirstN, std::memory_order_relaxed);
        reqEcoLinearDelayMs.store(cfg.ecoLinearDelayMs, std::memory_order_relaxed);
        syncEcoParams();
        if (cfg.erOrder < 1 || cfg.erOrder > 4) throw std::runtime_error("erOrder must be 1..4");
        if (cfg.groups < 1 || cfg.groups > EngineConfig::maxGroups)
            throw std::invalid_argument("groups must be 1..4");
        if (!cfg.sourceGroups.empty() && cfg.sourceGroups.size() != (size_t)S)
            throw std::invalid_argument("sourceGroups must have one entry per source");
        std::array<std::vector<int>, EngineConfig::maxGroups> sourcesByGroup;
        for (int s = 0; s < S; ++s) {
            const int group = cfg.sourceGroups.empty() ? 0 : cfg.sourceGroups[(size_t)s];
            if (group < 0 || group >= cfg.groups)
                throw std::invalid_argument("sourceGroups entry outside [0, groups)");
            sourcesByGroup[(size_t)group].push_back(s);
        }
        sourceGroupIndex.resize((size_t)S);
        for (int g = 0; g < cfg.groups; ++g) {
            if (sourcesByGroup[(size_t)g].empty() && cfg.groups > 1) {
                emptyGroups.push_back(g);
                continue;
            }
            const size_t dense = groupIds.size();
            groupIds.push_back(g);
            groupSources[dense] = std::move(sourcesByGroup[(size_t)g]);
            for (int s : groupSources[dense]) sourceGroupIndex[(size_t)s] = (int)dense;
        }
        groupRows = (int)groupIds.size() * R;
        currentAbsorption=cfg.absorptionScale;
        requestedRays = cfg.tailRays; requestedAdaptive = cfg.adaptiveTail;
        for (int g=0;g<3;++g) requestedDecay[g] = cfg.decayMultipliers[g];
        motionRequest.store(cfg.motionTail ? 1 : 0, std::memory_order_relaxed);
        motionMaxStep = static_cast<float>(std::pow(10., (1.5 / 20.) * (cfg.ctrlInterval / 128.) * (48000. / sr)));
        if (!cfg.motionTail)
            sc.length = cachedTailSeconds(sc, cfg.erOrder, cfg.absorptionScale, cfg.cancelled, tailExecution(cfg.cancelled));
        roomTailLength = sc.length;
        if (cfg.tailBlock % cfg.ctrlInterval) throw std::runtime_error("tailBlock must be a multiple of ctrlInterval");
        maxWalls = cfg.erOrder <= 1 ? 128 : cfg.erOrder == 2 ? 64 : cfg.erOrder == 3 ? 24 : 12;
        quickScratch.prepareNodes((size_t)maxWalls);
        diffBudget = cfg.diffractionUnits > 0 ? cfg.diffractionUnits : kDefaultDiffractionUnits;
        dstats.budget = diffBudget;
        earlySoftLimit = diffBudget / 8;
        if ((int)scene.walls.size() > maxWalls) throw std::runtime_error("too many walls for this reflection order (max " + std::to_string(maxWalls) + ")");
        B = cfg.tailBlock;
        stateBlockGains.resize((size_t)B);
        stateLegacyOutput.resize((size_t)B);
        latest = std::make_shared<World>(sc, maxWalls, cfg.absorptionScale,scene.length);
        attachMotionGraph(*latest);
        stateAxisPresent.store(sceneHasStates(sc), std::memory_order_relaxed);
        stateBakePaused.store(latest->pauseBake, std::memory_order_relaxed);
        analysisScene = std::shared_ptr<const Scene>(latest, &latest->sc);
        latest->serial = ++serialCounter;
        worlds.push_back(latest);
        wd = latest.get();audioWorld.store(wd,std::memory_order_relaxed);
        ackSerial = geomSerial = latest->serial;
        for (int b = 0; b < NB; ++b) airAmp[b] = std::pow(10.0, -airAbsDbPerM(kBandHz[b], sc.tempC, sc.humidity) / 20.0);
        // listener frame
        if (sc.hasListener) { l0 = sc.listenerPos; yaw0 = sc.listenerYaw; }
        else {
            for (auto& r : sc.receivers) l0 = l0 + r.pos;
            l0 = l0 * (1.0 / R);
        }
        double cy = std::cos(-yaw0 * kPi / 180), sy = std::sin(-yaw0 * kPi / 180);
        for (auto& r : sc.receivers) {
            Transducer t = r;
            Vec3 d = r.pos - l0;
            t.pos = {d.x * cy - d.y * sy, d.x * sy + d.y * cy, d.z};
            t.azimuthDeg = r.azimuthDeg - yaw0;
            rcvLocal.push_back(t);
        }
        M = (cfg.spatialTaps == 2 || cfg.spatialTaps == 4) ? cfg.spatialTaps : 1;
        RM = R * M;
        occlusionIndependent.resize((size_t)RM);
        coincidentOmni = (M == 1 && R > 1 && R <= 16);
        for (int r = 0; coincidentOmni && r < R; ++r) {
            const auto& firstReceiver = rcvLocal.front();
            const auto& receiver = rcvLocal[(size_t)r];
            const Vec3 d = receiver.pos - firstReceiver.pos;
            const bool sameShFrame = firstReceiver.shIndex < 0
                || (receiver.shIndex >= 0 && receiver.azimuthDeg == firstReceiver.azimuthDeg);
            if (std::fabs(d.x) > 1e-6 || std::fabs(d.y) > 1e-6 || std::fabs(d.z) > 1e-6
                || receiver.patternHf >= 0.0 || receiver.profile() || !sameShFrame)
                coincidentOmni = false;
        }
        omniU.assign((size_t)cfg.ctrlInterval + 16, 0.f);
        omniV.assign((size_t)cfg.ctrlInterval + 16, 0.f);
        rcvBase = sc.receivers;
        rcvAbs.resize((size_t)RM);
        for (int r = 0; r < R; ++r)
            for (int k = 0; k < M; ++k) rcvAbs[(size_t)(r * M + k)] = sc.receivers[(size_t)r];
        offs.assign((size_t)M, Vec3{});
        passBuffer.resize(Impl::passCap*4*((size_t)S+1));
        bakeJointPose.assign(4*((size_t)S+1),0.);
        params.reset(new std::atomic<double>[S * 5 + 9]);
        params[S * 5 + 8] = 0.0;  // late-field (tail) level, dB
        params[S * 4 + 7] = 1.0;  // Doppler strength 0..2 (1 = physical)
        for (int s = 0; s < S; ++s) params[S * 4 + 8 + s] = sc.sources[(size_t)s].pattern;  // live source directivity
        params[S * 4 + 4] = cfg.spatialRadius;
        params[S * 4 + 5] = 0.0;  // early level, dB
        params[S * 4 + 6] = 0.0;  // early diffusion 0..1
        // Velvet-noise decorrelators (one random sparse FIR per channel) for the early reflections.
        {
            const int span = (int)std::lround(0.012 * sr);  // 12 ms
            const size_t hist = nextPow2((size_t)span + (size_t)cfg.ctrlInterval + 8);
            vMask = hist - 1;
            vHist.assign((size_t)groupRows * hist, 0.f);
            vPos.assign((size_t)R * kVelvetN, 0);
            vSgn.assign((size_t)R * kVelvetN, 0.f);
            const double cell = (double)span / kVelvetN;
            for (int r = 0; r < R; ++r) {
                std::mt19937 rng(9001u + 7919u * (unsigned)r + (unsigned)sc.seed);  // different per channel
                std::uniform_real_distribution<double> U(0, 1);
                for (int k = 0; k < kVelvetN; ++k) {
                    vPos[(size_t)(r * kVelvetN + k)] = (int)std::floor((k + U(rng)) * cell);
                    vSgn[(size_t)(r * kVelvetN + k)] = U(rng) < 0.5 ? -1.f : 1.f;
                }
            }
        }
        wetPredelay.prepare(sr, groupRows);
        tailFreeze.prepare(sr,R,cfg.ctrlInterval,(int)groupIds.size());wetDuck.prepare(sr);
        freezeDecay.publish(FreezeDecayExchange::compute(sr,estimateRoomRT60(sc)));
        if(const auto* fit=freezeDecay.acquire())tailFreeze.installRoomDecay(*fit);  // before process() exists
        creativeTail.assign((size_t)groupRows*cfg.ctrlInterval,0);
        creativeDirect=creativeTail;
        creativeHeld=creativeTail;
        creativeFrame.assign((size_t)groupRows,0);
        if(R==2)widthPairs.push_back({0,1});
        else for(int a=0;a<R;++a)for(int b=a+1;b<R;++b) {
            const auto& x=rcvLocal[a];const auto& y=rcvLocal[b];
            if(x.gainDb<=-100||y.gainDb<=-100)continue;
            const double az=std::remainder(x.azimuthDeg+y.azimuthDeg,360.);
            if(std::abs(az)<.01&&std::abs(std::sin(x.azimuthDeg*kPi/180))>.001&&std::abs(x.elevationDeg-y.elevationDeg)<.01)widthPairs.push_back({a,b});
        }
        tmpEarly.assign((size_t)groupRows * cfg.ctrlInterval, 0.f);
        componentMix.assign((size_t)3 * cfg.ctrlInterval, 1.f);
        sbA.assign((size_t)cfg.ctrlInterval * 2 + 64, 0.f);
        sbB.assign((size_t)cfg.ctrlInterval * 2 + 64, 0.f);
        for (int s = 0; s < S; ++s) {
            const Transducer& t = sc.sources[s];
            params[s * 4 + 0] = t.pos.x; params[s * 4 + 1] = t.pos.y; params[s * 4 + 2] = t.pos.z; params[s * 4 + 3] = t.azimuthDeg;
        }
        params[S * 4 + 0] = l0.x; params[S * 4 + 1] = l0.y; params[S * 4 + 2] = l0.z; params[S * 4 + 3] = yaw0;

        audioSrcHist.assign((size_t)S, SurfaceSideHist{});
        workerSrcHist.assign((size_t)S, SurfaceSideHist{});
        audioLstHist.reset(latest->serial);
        workerLstHist.reset(latest->serial);
        double effL0[4] = {l0.x, l0.y, l0.z, yaw0};
        resolvePose4(G(), latest->serial, workerLstHist, effL0, effL0);
        audioLstHist = workerLstHist;
        std::vector<double> effSrc0((size_t)S * 4, 0.0);
        bool initAdjusted = (effL0[0] != l0.x || effL0[1] != l0.y || effL0[2] != l0.z);
        for (int s = 0; s < S; ++s) {
            double rawS[4] = {sc.sources[s].pos.x, sc.sources[s].pos.y, sc.sources[s].pos.z, sc.sources[s].azimuthDeg};
            double effS[4];
            resolvePose4(G(), latest->serial, workerSrcHist[(size_t)s], rawS, effS);
            audioSrcHist[(size_t)s] = workerSrcHist[(size_t)s];
            for (int k = 0; k < 4; ++k) effSrc0[(size_t)s * 4 + k] = effS[k];
            initAdjusted |= (effS[0] != rawS[0] || effS[1] != rawS[1] || effS[2] != rawS[2]);
        }
        std::vector<Transducer> initRc;
        resolvedReceivers(G(), effL0, initRc, true);
        for (int r = 0; r < R; ++r) {
            const Vec3& rp = sc.receivers[(size_t)r].pos;
            initAdjusted |= (initRc[(size_t)r].pos.x != rp.x || initRc[(size_t)r].pos.y != rp.y || initRc[(size_t)r].pos.z != rp.z);
        }
        if (initAdjusted && !cfg.motionTail) {
            std::vector<std::array<double, 4>> probeSrcs((size_t)S);
            for (int s = 0; s < S; ++s) for (int k = 0; k < 4; ++k) probeSrcs[(size_t)s][(size_t)k] = effSrc0[(size_t)s * 4 + k];
            sc.length = cachedTailSeconds(buildLengthProbe(*latest, effL0, initRc, &probeSrcs), cfg.erOrder, cfg.absorptionScale, cfg.cancelled, tailExecution(cfg.cancelled));
            latest->sc.length = sc.length;
            roomTailLength = sc.length;
        }

        // delay rings
        size_t frames = nextPow2((size_t)(cfg.maxEarlyDelaySec * sr) + 8192);
        ringMask = frames - 1;
        // tail
        shared = cfg.sharedTail;
        ambisonicReceivers = hasAmbisonicMotionReceivers();
        size_t N = (size_t)std::ceil(sc.length * sr);
        if (N <= (size_t)B * 2) throw std::runtime_error("scene length too short for the tail block size");
        const int initialP = cfg.motionTail ? 0 : (int)((N - 1) / B);
        const int P = (int)std::ceil(20. * sr / B); // retain input history for later longer worker IRs
        tailPartitionsMax = P;
        activePartitions.resize((size_t)P);
        activeFdlSlots.resize((size_t)P);
        auto initConv = [&](TailConv& t, int channels, bool ownsIR = true) {
            t.B = B; t.P = P; t.R = channels; t.bins = (B + 1 + 15) & ~15;
            t.fdlRe.assign((size_t)P * t.bins, 0.f); t.fdlIm.assign((size_t)P * t.bins, 0.f);
            t.prevIn.assign(B, 0.f); t.inAcc.assign(B, 0.f);
            t.freshRe.assign(t.fdlRe.size(),0.f);t.freshIm.assign(t.fdlIm.size(),0.f);
            t.freshPrev.assign(B,0.f);t.freshIn.assign(B,0.f);
            t.fdlNz.assign((size_t)P, 0); t.freshNz.assign((size_t)P, 0);
            t.preRe.assign((size_t)channels * t.bins, 0.f); t.preIm.assign((size_t)channels * t.bins, 0.f);
            t.preFreshRe.assign((size_t)channels * t.bins, 0.f); t.preFreshIm.assign((size_t)channels * t.bins, 0.f);
            t.preCurSlot = -1; t.preHoSlot = -1; t.preDoneQ = 0;
            if (!shared) {
                t.cleanRe.assign(t.fdlRe.size(), 0.f); t.cleanIm.assign(t.fdlIm.size(), 0.f);
                t.cleanPrev.assign(B, 0.f); t.cleanIn.assign(B, 0.f);
                t.cleanNz.assign((size_t)P, 0);
                t.cleanSynced.store(P, std::memory_order_relaxed);
            }
            if (ownsIR) for (auto& sl : t.slot) { sl.partitions = initialP; sl.re.assign((size_t)channels * initialP * t.bins, 0.f); sl.im.assign((size_t)channels * initialP * t.bins, 0.f); sl.isJump = false; }
        };
        for (int s = 0; s < S; ++s) {
            auto sp = std::make_unique<Src>();
            sp->ring.assign(frames * 8, 0.f);
            sp->split.init(sr);
            sp->t = sc.sources[s];
            sp->t.pos = {effSrc0[(size_t)s * 4 + 0], effSrc0[(size_t)s * 4 + 1], effSrc0[(size_t)s * 4 + 2]};
            sp->directivityState.publish({sp->t.directivity, sp->t.instrumentAmount, sp->t.pattern, false,
                                          sp->t.aimAzDeg, sp->t.aimElDeg, sp->t.aimRollDeg});
            if (!shared) {initConv(sp->tail, R);sp->tail.bakeSource=s;for(auto&v:sp->tail.bakeWeights)v.resize((size_t)B+1);
                for(int bin=0;bin<=B;++bin){const auto z=std::polar(1.,-2*kPi*bin/(2*B));std::complex<double> last=0;double total=0;
                    for(int band=0;band<NB;++band){std::complex<double> low=1.;if(band<NB-1){double a=1-std::exp(-2*kPi*kBandHz[band]*std::sqrt(2.)/sr);low=a/(1.-(1.-a)*z);}float weight=(float)std::norm(low-last);sp->tail.bakeWeights[band][(size_t)bin]=weight;total+=weight;last=low;}
                    for(int band=0;band<NB;++band)sp->tail.bakeWeights[band][(size_t)bin]/=(float)total;}
            }
            srcs.push_back(std::move(sp));
        }
        if (shared) {
            sconv.reserve((size_t)EngineConfig::maxGroups * (size_t)R);
            sconvPool.reserve((size_t)EngineConfig::maxGroups * (size_t)R);
            for (int row = 0; row < groupRows; ++row) {
                sconv.push_back(std::make_unique<TailConv>());
                auto& t = *sconv.back();
                t.group = row / R;
                t.bakeSource = row % R;
                initConv(t, 1, t.group == 0);
                if (t.group > 0)
                    for (int slot = 0; slot < 3; ++slot)
                        t.slot[slot].shareImpulse(sconv[(size_t)t.bakeSource]->slot[slot]);
            }
            lateGbuf[0].assign((size_t)R * S * 8, 0.f);
            lateGbuf[1].assign((size_t)R * S * 8, 0.f);
            lateGuse.assign((size_t)R * S * 8, 0.f);
            stateFeedRamp.resize(lateGuse.size());
            stateFeedDelta.resize(lateGuse.size());
            lateGlocal.assign((size_t)R * S * 8, 0.f);
            lateGjump0.assign((size_t)R * S * 8, 0.f);
            glide0.assign((size_t)R * S * 8, 0.f);
            glideSteps.assign((size_t)R * S * 8,1);
            feedA0.resize(lateGuse.size());feedAd.resize(lateGuse.size());feedB0.resize(lateGuse.size());feedBd.resize(lateGuse.size());
            glideN = std::max(1, (int)std::lround(cfg.motionFadeSec * sr / cfg.ctrlInterval));
            for (auto& b : mBuf) b.assign((size_t)R * S * 8, 0.f);
            lateY.assign((size_t)cfg.ctrlInterval, 0.f);
            const double perPeriod = std::max(0.1, cfg.motionSlewDbPerSec) * cfg.ctrlInterval / sr;
            slewUp = (float)std::pow(10.0, perPeriod / 20.0); slewDn = 1.f / slewUp;
            trans.slotX.assign((size_t)R, 0); trans.slotH.assign((size_t)R, 0); trans.rho.assign((size_t)R, 0.f);
            trans.gNew.assign((size_t)R * S * 8, 0.f); trans.cmul.assign((size_t)R * 8, 1.f);
        }
        for (auto& gains : motionGains) {
            gains.windows.resize(shared ? (size_t)R : (size_t)S * (size_t)R);
            if (shared) {
                gains.feed.resize((size_t)R * (size_t)S);
                gains.feedStart.resize((size_t)R * (size_t)S);
                gains.feedStep.resize((size_t)R * (size_t)S);
            }
        }
        for (auto& fields : motionFields) fields.source.resize((size_t)S);
        if (shared) {
            motionDrive.resize((size_t)S);
            motionDriveSum.resize((size_t)S);
            motionFeedScratch.resize((size_t)cfg.ctrlInterval * 3);
        }
        bakeObjectTouched.assign((size_t)S + 1, 0);
        bakeAudioSourceValid.assign((size_t)S, 0);
        bakeLookupScratch.assign((size_t)S * R * NB, 0.);
        bakeLookupWinEnergyScratch.assign((size_t)S * kBakeWinCount * R * NB, 0.);
        bakeLookupWinEssScratch.assign((size_t)S * kBakeWinCount * R * NB, 0.);
        bakeProjectHints.assign((size_t)S + 2, 0);
        bakeAudioEnergy.assign((size_t)S*R*NB,0.);bakeAudioNorm.assign((size_t)R*NB,0.);
        bakeAudioWinEnergy.assign((size_t)S*kBakeWinCount*R*NB,0.);bakeAudioWinEss.assign((size_t)S*kBakeWinCount*R*NB,0.);
        bakeAudioRefPose.assign((size_t)(S+1)*4,0.);if(shared)bakeReferenceGain.assign((size_t)R*S*8,0.f);
        srcHist.resize((size_t)S); shapedHist.resize((size_t)S); sourceSeconds.assign((size_t)S,0.);
        sourcePhysicalSeconds.assign(S,sc.length);
        histRays.assign((size_t)S, 0);
        histSparse.assign((size_t)S, false);
        size_t tr = nextPow2((size_t)B * 4);
        tailMask = tr - 1;
        tailRing.assign((size_t)groupRows * tr, 0.f);
        tmpOut.assign((size_t)groupRows * cfg.ctrlInterval, 0.f);
        tailTmp.assign((size_t)groupRows * B, 0.f);
        const size_t paddedBins = (size_t)((B + 1 + 15) & ~15);
        accRe.assign(paddedBins, 0.f); accIm.assign(paddedBins, 0.f); accRe2.assign(paddedBins, 0.f); accIm2.assign(paddedBins, 0.f);
        eqWinRe.assign((size_t)kBakeWinCount * paddedBins, 0.f);
        eqWinIm.assign((size_t)kBakeWinCount * paddedBins, 0.f);
        eqWinTmp.assign(B, 0.f);
        for (int w = 0; w + 1 < kBakeWinCount; ++w)
            eqWinEndK[(size_t)w] = std::max(0, (int)std::llround(kBakeWinEndSec[w] * sr / (double)B) - 1);
        eqWinEndK[(size_t)(kBakeWinCount - 1)] = std::numeric_limits<int>::max();
        eqFreshOut.assign(B, 0.f); eqPending = eqHasFresh = eqFilter = false;
        for (int band = 0; band < NB - 1; ++band) eqA[band] = (float)(1 - std::exp(-2 * kPi * kBandHz[band] * std::sqrt(2.) / sr));
        fftBuf.assign(2 * B, {0, 0});
        blkA.assign(B, 0.f); blkB.assign(B, 0.f);

        // path storage
        size_t cnt = 1, lvl = 1;
        for (int k = 1; k <= cfg.erOrder; ++k) { lvl *= (size_t)(k == 1 ? maxWalls + 2 + kMaxPlates : maxWalls + 1 + kMaxPlates); cnt += lvl; }
        nodes.reserve(cnt + 8);
        found.reserve(2048);
        links.resize((size_t)S * RM);
        spNeedSolve.assign((size_t)S, 0);
        spDoSolve.assign((size_t)S, 0);
        spPatCache.assign((size_t)S, 0.0);
        spAmtCache.assign((size_t)S, 0.0);
        spAimAzCache.assign((size_t)S, 0.0);
        spAimElCache.assign((size_t)S, 0.0);
        spAimRollCache.assign((size_t)S, 0.0);
        spDirCache.assign((size_t)S, nullptr);
        spPnowCache.assign((size_t)S, Vec3{});
        baseEarlySolve.prepare((size_t)S * RM, maxWalls + 2 + kMaxPlates, maxWalls);
        pathPeakGain.resize((size_t)S*RM);
        for(int source=0;source<S;++source)for(int receiver=0;receiver<RM;++receiver)pathPeakGain[(size_t)source*RM+receiver]=std::pow(10.,(sc.sources[source].gainDb+sc.receivers[(size_t)(receiver/M)].gainDb)/20.);
        // order 1: at most direct + one reflection per surface, doubled for the fading copies of moving paths
        const size_t tapCap = cfg.erOrder <= 1 ? (size_t)(2 * (maxWalls + 4 + kMaxPlates)) : 1024;
        for (auto& l : links) l.reserve(tapCap);
        pruneScratch.reserve(2048);
        pruneKeepMask.assign(2048, 1);

        // initial late field (synchronous), then the optional refresher
        for (int s = 0; s < S; ++s) {
            for (int k = 0; k < 4; ++k) srcs[s]->lastPose[k] = effSrc0[(size_t)s * 4 + k];
            for (int k = 0; k < 4; ++k) srcs[s]->lastLst[k] = effL0[k];
            srcs[s]->lastGeom = geomSerial.load();
            srcs[s]->hist.assign(kHist, srcs[s]->t.pos);
            srcs[s]->stillPeriods = (int)kHist;
            if (!shared && !cfg.motionTail) {
                Transducer st = currentSource(s);
                buildTail(s, latest->sc, st, initRc, 0, latest->serial);
                srcs[s]->lastPattern = st.pattern;
                srcs[s]->tail.cur = 0;
                srcs[s]->tail.curAtomic = 0;
            }
        }
        if (shared && !cfg.motionTail) sharedRebuild(true);
        if (shared) for (auto& c : sconv) c->appliedScene = c->slot[0].sceneRevision;
        else for (auto& s : srcs) s->tail.appliedScene = s->tail.slot[0].sceneRevision;
        placeReceivers(effL0, std::min(std::max(params[S * 4 + 4].load(), 0.0), 3.0));
        presolveDiffraction();
        // E5b exact initial early transfers are prepared off the audio thread.
        const int initRM = coincidentOmni ? 1 : RM;
        for(int source=0;source<S;++source)for(int receiver=0;receiver<initRM;++receiver)for(int surf=0;surf<G().nSurf();++surf){
            if(surf==G().ceilId()&&!G().hasCeil)continue;
            Vec3 P;float a[NB];std::fill_n(a,NB,1.f);
            const auto sp=srcs[source]->t.pos,rp=rcvAbs[receiver].pos;
            if(cachedSupport(source,receiver,surf,rp,mirror(G(),sp,surf),P,a,true)){
                cachedSoftLeg(source,receiver,surf,0,rp,P,a,true,sp);
                cachedSoftLeg(source,receiver,surf,1,P,sp,a,true);
            }
        }
        warmingSoft=true;
        for(int source=0;source<S;++source){buildImages(srcs[source]->t.pos);for(int receiver=0;receiver<initRM;++receiver){if(G().separatedShell(srcs[source]->t.pos,rcvAbs[receiver].pos,false))continue;for(size_t idx=1;idx<nodes.size();++idx)if(nodes[idx].order==1){Found f;validate((int)idx,*srcs[source],rcvAbs[receiver],srcs[source]->t,f,source,receiver);}}}
        warmingSoft=false;
        earlySolve->spent=0;softEvals=softHits=0;softProfile={};earlySolve->cursor=0;earlySolve->deferred=false;
        if (!sc.portals.empty()) setPortalsImpl(sc.portals);  // offline export / a fresh engine starts with its portals active
        cfg.cancelled = {};
        lastLegacy = std::chrono::steady_clock::now();
        if (cfg.tailThread && !cfg.manualWorker) worker = std::thread([this] { BakePool::lowerCurrentThread(false); if (shared) workerLoopShared(); else workerLoop(); });
    }

    ~Impl() {
        running = false;
        if (worker.joinable()) worker.join();
        stopBakeTasks(); bakePool.reset();
    }

    // ---- tail IR generation (worker or constructor) ----
    int rayLimit(int base) const { return cfg.adaptiveTail ? (int)std::min<int64_t>(2000000, 4ll * base) : base; }

    void syncQuality() {
        const auto serial = qualitySerial.load(std::memory_order_acquire);
        if (serial == workerQuality) return;
        cfg.tailRays = requestedRays.load(); cfg.adaptiveTail = requestedAdaptive.load();
        for (int g=0;g<3;++g) cfg.decayMultipliers[g] = requestedDecay[g].load();
        workerTraceQuality = traceQualitySerial.load(std::memory_order_acquire);
        workerQuality = serial;
    }

    void publishDiagnostics(const TailHist& h, int used, int limit, bool sparse, const TailHist* result = nullptr, const std::vector<TailHist>* sourceResults = nullptr) {
        auto adjusted = result ? *result : h;
        if (!result) reshapeTailDecay(adjusted, cfg.decayMultipliers);
        auto d = std::make_shared<TailDiagnostics>(analyzeTail(adjusted));
        const auto physical = analyzeTail(h); d->physicalRT60 = physical.rt60;
        if(sourceResults) {
            for(const auto& source:*sourceResults) {
                d->sourceEffectiveMultipliers.push_back(source.effectiveMultipliers);
                d->sourceReshapeStatus.push_back(source.reshapeStatus);
                for(int b=0;b<NB;++b)d->reshapeStatus[b]=std::max(d->reshapeStatus[b],source.reshapeStatus[b]);
            }
            for(int b=0;b<NB;++b) {
                bool mixed=false;
                for(const auto& source:*sourceResults)mixed|=source.reshapeStatus[b]!=sourceResults->front().reshapeStatus[b]
                    ||std::abs(source.effectiveMultipliers[b]-sourceResults->front().effectiveMultipliers[b])>1e-9;
                if(mixed)d->effectiveMultipliers[b]=physical.rt60[b]>0&&d->rt60[b]>0?d->rt60[b]/physical.rt60[b]:1.;
            }
        }
        auto padded = h; padded.nBins = adjusted.nBins;
        for (auto& r : padded.h) for (auto& b : r) b.resize(padded.nBins, 0.);
        d->physicalDecayDb = analyzeTail(padded).decayDb;
        d->multipliers = cfg.decayMultipliers;
        d->raysUsed = used; d->rayLimit = limit; d->shared = shared;
        d->baseRays = cfg.tailRays;
        d->adaptive = cfg.adaptiveTail; d->needsMoreRays = sparse;
        freezeDecay.update(sr,[&](std::array<double,7>& rt){for(int b=0;b<NB;++b)if(d->rt60[b]>0)rt[b]=d->rt60[b];});
        std::lock_guard<std::mutex> lock(diagnosticsMx);
        diagnostics = std::move(d);
    }

    void publishSourceDiagnostics() {
        for (int s = 0; s < S; ++s) if (srcHist[s].h.empty() || srcs[s]->lastQuality != workerQuality) return;
        auto average = [&](const std::vector<TailHist>& cache) {
            TailHist avg; avg.binDur = cache[0].binDur;
            for (const auto& h : cache) avg.nBins = std::max(avg.nBins,h.nBins);
            avg.h.resize(R); avg.reliableEnd.resize(R);
            avg.effectiveMultipliers=cache[0].effectiveMultipliers;avg.reshapeStatus=cache[0].reshapeStatus;
            for (int r=0;r<R;++r) {
                avg.reliableEnd[r].fill(avg.nBins);
                for (int b=0;b<NB;++b) {
                    avg.h[r][b].assign(avg.nBins,0.);
                    for (const auto& h : cache) {
                        double sum=0;
                        for(size_t k=0;k<h.nBins;++k){avg.h[r][b][k]+=h.h[r][b][k]/S;sum+=h.h[r][b][k];}
                        if(sum>0) avg.reliableEnd[r][b]=std::min(avg.reliableEnd[r][b],h.reliableEnd[r][b]);
                    }
                }
            }
            return avg;
        };
        const auto avg = average(srcHist), shaped = average(shapedHist);
        int used = 0; bool sparse = false;
        for (int s = 0; s < S; ++s) { used += histRays[s]; sparse |= histSparse[s]; }
        publishDiagnostics(avg, used, S * rayLimit(cfg.tailRays), sparse, &shaped, &shapedHist);
    }

    static unsigned defaultPoolWorkers(unsigned hw) noexcept {
        return std::max(1u, hw / 2u);
    }
    unsigned rebuildWidth() const {
        const auto hw=BakePool::effectiveCpuCount();const unsigned available=hw>1?hw-1:1;
        return cfg.rebuildWorkers?std::clamp(cfg.rebuildWorkers,1u,available):defaultPoolWorkers(hw);
    }
    void ensureRebuildPool(unsigned needed=0){
        const auto hw=BakePool::effectiveCpuCount();const unsigned available=hw>1?hw-1:1;
        const unsigned target=std::clamp(std::max(defaultPoolWorkers(hw),needed),1u,available);
        if(!bakePool||(target>bakePoolCount&&bakeActiveEmpty()&&bakePool.use_count()==1)){bakePoolCount=target;std::atomic_store(&bakePool,std::make_shared<BakePool>(bakePoolCount));}
    }
    template<class F> void rebuildFor(size_t n,F fn,unsigned maxWidth = std::numeric_limits<unsigned>::max()){
        const unsigned width = std::min(rebuildWidth(), maxWidth);
        if(width>1&&n>1){ensureRebuildPool(width);bakePool->parallelFor(n,width,fn);}
        else for(size_t i=0;i<n;++i)fn(i);
    }
    TailExecution tailExecution(const std::function<bool()>& cancel,unsigned maxWidth = std::numeric_limits<unsigned>::max()){
        const unsigned width=std::min(rebuildWidth(), maxWidth);
        if(width>1)ensureRebuildPool(width);
        return {width>1?bakePool.get():nullptr,width,cancel};
    }

    void buildTail(int s, const Scene& scn, const Transducer& st, const std::vector<Transducer>& rc, int slotIdx, uint64_t sceneRevision, const std::function<bool()>& extraCancel = {}, bool cancelOnPose = true, bool decayOnly = false, bool motionPhoto = false, Slot* stateSlot = nullptr, size_t* stateBudget = nullptr, MotionEnvelope* photoEnergy = nullptr, const MotionPhoto* bound = nullptr) {
        const auto request = motionRequest.load(std::memory_order_acquire);
        if (!stateSlot && bool(request & 1) != motionPhoto) throw std::runtime_error("Tail mode changed");
        if (!stateSlot) {
            bakePreempt.fetch_add(1);if(bakeRequested.load())bakeWaitReason=cancelOnPose&&extraCancel?7:5;
        }
        TailConv& t = srcs[s]->tail;
        bool sparse = false;
        const auto rebuildPose=livePose();
        const auto cancelled = [&]{return !running || motionRequest.load(std::memory_order_relaxed)!=request || geomSerial.load()!=sceneRevision || traceQualitySerial.load(std::memory_order_acquire)!=workerTraceQuality || (!decayOnly && qualitySerial.load(std::memory_order_acquire)!=workerQuality) || (cfg.cancelled && cfg.cancelled()) || (extraCancel && extraCancel()) || (cancelOnPose && livePoseFar(rebuildPose,cfg.motionDeadbandM,cfg.motionDeadbandDeg));};
        const auto execution = bound && bound->sampleLimit ? tailExecution(cancelled, 4u) : tailExecution(cancelled);
        TailHist h;
        if (stateSlot) {
            int used = 0;
            h = traceTailAdaptive(scn, st, rc, cfg.erOrder, cfg.tailRays, rayLimit(cfg.tailRays), scn.seed+131*s, used, &sparse, cancelled, execution);
        } else if (decayOnly && !srcHist[s].h.empty()) {
            h = srcHist[s];
            sparse = histSparse[s];
            const int curIdx = t.curAtomic.load(std::memory_order_acquire);
            auto& bakeSlot = t.slot[slotIdx];
            const auto& curSlot = t.slot[curIdx];
            bakeSlot.bakeEnergy = curSlot.bakeEnergy;
            bakeSlot.bakeWinEnergy = curSlot.bakeWinEnergy;
            bakeSlot.bakeWinEss = curSlot.bakeWinEss;
            bakeSlot.bakeEqGain.assign((size_t)R, {});
            for (auto& g : bakeSlot.bakeEqGain) for (auto& wg : g) wg = {{1, 1, 1, 1, 1, 1, 1}};
            bakeSlot.bakeEqLp.assign((size_t)R, {});
            bakeSlot.bakeEqSeen.assign((size_t)R, ~0ull); bakeSlot.bakeJumpSeen = 0; bakeSlot.bakeInvalidSince = ~0ull;
            bakeSlot.bakePose = curSlot.bakePose;
            srcs[s]->lastQuality = workerQuality;
        } else {
            TailHist rawH;
            h = traceTailAdaptive(scn, st, rc, cfg.erOrder, cfg.tailRays, rayLimit(cfg.tailRays), scn.seed+131*s, histRays[s], &sparse, cancelled, execution, &rawH);
            auto& bakeSlot=t.slot[slotIdx];
            bakeSlot.bakeEnergy.assign((size_t)R*NB,0.);
            bakeSlot.bakeWinEnergy.assign((size_t)kBakeWinCount*R*NB,0.);
            bakeSlot.bakeWinEss.assign((size_t)kBakeWinCount*R*NB,0.);
            bakeSlot.bakeEqGain.assign((size_t)R,{});
            for(auto& g:bakeSlot.bakeEqGain)for(auto& wg:g)wg={{1,1,1,1,1,1,1}};
            bakeSlot.bakeEqLp.assign((size_t)R,{});
            bakeSlot.bakeEqSeen.assign((size_t)R,~0ull);bakeSlot.bakeJumpSeen=0;bakeSlot.bakeInvalidSince=~0ull;
            for(int r=0;r<R;++r)for(int b=0;b<NB;++b){
                double totE=0.,sum1[kBakeWinCount]={},sum2[kBakeWinCount]={};
                const size_t nK=h.h[r][b].size();
                const bool has2=!rawH.h2.empty()&&rawH.h2[r][b].size()>=nK;
                for(size_t k=0;k<nK;++k){
                    const double e=h.h[r][b][k];
                    totE+=e;
                    const double tSec=((double)k+0.5)*h.binDur;
                    int w=0;while(w+1<kBakeWinCount&&tSec>=kBakeWinEndSec[w])++w;
                    sum1[w]+=e;
                    if(has2)sum2[w]+=rawH.h2[r][b][k];
                }
                bakeSlot.bakeEnergy[(size_t)r*NB+b]=totE;
                for(int w=0;w<kBakeWinCount;++w){
                    const size_t wk=((size_t)w*R+r)*NB+b;
                    bakeSlot.bakeWinEnergy[wk]=sum1[w];
                    bakeSlot.bakeWinEss[wk]=(sum2[w]>0.&&sum1[w]>0.)?(sum1[w]*sum1[w]/sum2[w]):0.;
                }
            }
            double bl[4];for(int k=0;k<4;++k)bl[k]=params[S*4+k].load();bakeSlot.bakePose={st.pos.x,st.pos.y,st.pos.z,st.azimuthDeg,bl[0],bl[1],bl[2],bl[3]};
            histSparse[s] = sparse;
            srcHist[s] = h;
            srcs[s]->lastQuality = workerQuality;
            srcs[s]->lastTraceQuality = workerTraceQuality;
        }
        if (photoEnergy) {
            for (int r = 0; r < R; ++r)
                for (int b = 0; b < NB; ++b) {
                    double sum[kBakeWinCount]{};
                    const auto& bins = h.h[(size_t)r][(size_t)b];
                    for (size_t k = 0; k < bins.size(); ++k) {
                        const double tSec = ((double)k + .5) * h.binDur;
                        int w = 0;
                        while (w + 1 < kBakeWinCount && tSec >= kBakeWinEndSec[w]) ++w;
                        sum[w] += bins[k];
                    }
                    for (int w = 0; w < kBakeWinCount; ++w)
                        photoEnergy[r][w][b] = (float)sum[w];
                }
        }
        reshapeTailDecay(h, cfg.decayMultipliers);
        if (!stateSlot) {
            shapedHist[s] = h;
            updateAutoPoint(s,scn,st,rc,h);
            publishAutoEnergy();
        }
        size_t N = cfg.decayMultipliers == std::array<double,3>{{1,1,1}} ? (size_t)std::ceil(scn.length * sr) : (size_t)std::ceil(h.nBins*h.binDur*sr);
        if (bound && bound->sampleLimit) N = std::min(N, bound->sampleLimit);
        const int channels = bound ? bound->tailChannels(R) : R;
        if (stateBudget) {
            std::lock_guard<std::mutex> budgetLock(stateBudgetMx);
            reserveStateSpectra(*stateBudget, N, (size_t)R);
        }
        if (!stateSlot) {
            sourceSeconds[s] = N/sr;
            renderedSeconds.store(*std::max_element(sourceSeconds.begin(),sourceSeconds.end()));
        }
        BandBuf buf(channels);
        for (auto& r : buf)
            for (auto& b : r) b.assign(N, 0.0);
        addTailNoise(scn, h, scn.seed, buf, execution);
        auto ir = combineBands(buf, sr, execution);
        fadeTailEnd(ir, N, sr);
        Slot& sl = stateSlot ? *stateSlot : t.slot[slotIdx];
        std::unique_lock<std::mutex> snapshotLock(irSnapshotMx, std::defer_lock);
        if (!stateSlot) snapshotLock.lock();
        sl.samples=N;
        sl.revision = workerQuality; sl.sceneRevision = sceneRevision;
        sl.partitions = std::min(t.P, (int)((N-1)/B));
        sl.re.resize((size_t)R*sl.partitions*t.bins); sl.im.resize(sl.re.size());
        const size_t count=(size_t)channels*sl.partitions;
        if (channels < R) {
            std::fill(sl.re.begin() + count * t.bins, sl.re.end(), 0.f);
            std::fill(sl.im.begin() + count * t.bins, sl.im.end(), 0.f);
        }
        const size_t chunks=count<64?1:std::min<size_t>(count,rebuildWidth());
        rebuildFor(chunks,[&](size_t chunk){
            FFTf wf(2*B);std::vector<cf> tmp(2*B);
            for(size_t index=count*chunk/chunks;index<count*(chunk+1)/chunks;++index){
                if(cancelled())throw std::runtime_error("Tail rebuild cancelled");
                const int r=(int)(index/sl.partitions),k=(int)(index%sl.partitions);
                for(int i=0;i<2*B;++i)tmp[i]={0,0};
                for(int i=0;i<B;++i){size_t idx=(size_t)(k+1)*B+i;if(idx<N)tmp[i].re=ir[r][idx];}
                wf.run(tmp.data(),false);
                size_t o=((size_t)r*sl.partitions+k)*t.bins;
                for(int b=0;b<=B;++b){sl.re[o+b]=tmp[b].re;sl.im[o+b]=tmp[b].im;}
                for(int b=B+1;b<t.bins;++b){sl.re[o+b]=0.f;sl.im[o+b]=0.f;}
            }
        });
        if(cancelled())throw std::runtime_error("Tail rebuild cancelled");
        if (stateSlot) return;
        sourcePhysicalSeconds[s]=scn.length;
        publishSourceDiagnostics();
        ++refreshCount;
    }

    static void resolvePose4(const Geo& g, uint64_t worldSerial, SurfaceSideHist& hist, const double raw[4], double out[4]) {
        const Vec3 p = resolveWallLinePose(g, {raw[0], raw[1], raw[2]}, hist, worldSerial);
        out[0] = p.x; out[1] = p.y; out[2] = p.z; out[3] = raw[3];
    }
    const DirectivityState& workerState(int s) const {
        auto& source=*srcs[(size_t)s];
        const auto epoch=source.directivitySerial.load(std::memory_order_acquire);
        if(source.workerDirectivitySerial!=epoch) {
            source.workerDirectivity=source.directivityState.controlRead();
            source.workerDirectivitySerial=epoch;
        }
        return source.workerDirectivity;
    }
    Transducer currentSource(int s) const {
        if((size_t)s>=srcs.size()) return sc.sources[(size_t)s]; // initial resolved-pose length probe precedes Src allocation
        auto t = srcs[(size_t)s]->t;
        const auto& state = workerState(s);
        t.directivity = state.profile; t.instrument = state.profile ? "custom" : "";
        t.instrumentAmount = state.amount;
        t.aimAzDeg = state.aimAzDeg; t.aimElDeg = state.aimElDeg; t.aimRollDeg = state.aimRollDeg;
        t.pattern = state.fixedPattern ? state.pattern : params[S*4+8+s].load();
        return t;
    }
    double workerPattern(int s) const {
        const auto& state=workerState(s);
        return state.fixedPattern?state.pattern:params[S*4+8+s].load();
    }

    void resolvedReceivers(const Geo& g, const double* effLst, std::vector<Transducer>& out, bool exactYaw0 = false) const {
        listenerReceivers(effLst, out);
        if (exactYaw0 && effLst[3] == yaw0) {
            for (int r = 0; r < R; ++r)
                out[(size_t)r].pos = sc.receivers[(size_t)r].pos + Vec3{effLst[0] - l0.x, effLst[1] - l0.y, effLst[2] - l0.z};
        }
        containCapsulesInRoom(g, {effLst[0], effLst[1], effLst[2]}, out.data(), R);
    }
    std::vector<double> workerResolvedPose(const World& w) {
        std::vector<double> P((size_t)(S + 1) * 4);
        double raw[4], eff[4];
        for (int i = 0; i < 4; ++i) raw[i] = params[S * 4 + i].load();
        resolvePose4(w.geo, w.serial, workerLstHist, raw, eff);
        for (int i = 0; i < 4; ++i) P[(size_t)i] = eff[i];
        for (int s = 0; s < S; ++s) {
            for (int i = 0; i < 4; ++i) raw[i] = params[s * 4 + i].load();
            resolvePose4(w.geo, w.serial, workerSrcHist[(size_t)s], raw, eff);
            for (int i = 0; i < 4; ++i) P[(size_t)(4 + 4 * s + i)] = eff[i];
        }
        return P;
    }

    Scene buildLengthProbe(const World& world,const double* listener,const std::vector<Transducer>& receivers,const std::vector<std::array<double, 4>>* effSrcs = nullptr) const {
        Scene probe=world.lengthProbe;
        Vec3 origin=probe.listenerPos;
        if(!probe.hasListener){origin={};for(const auto& r:probe.receivers)origin=origin+r.pos;origin=origin*(1./probe.receivers.size());}
        if(listener[3]==probe.listenerYaw) {
            const Vec3 delta{listener[0]-origin.x,listener[1]-origin.y,listener[2]-origin.z};
            bool capsSame = probe.receivers.size() == receivers.size();
            for(size_t r=0;capsSame && r<receivers.size();++r) {
                const Vec3 d = probe.receivers[r].pos + delta - receivers[r].pos;
                capsSame &= (std::fabs(d.x) <= 1e-6 && std::fabs(d.y) <= 1e-6 && std::fabs(d.z) <= 1e-6);
            }
            if (capsSame) for(auto& r:probe.receivers)r.pos=r.pos+delta;
            else probe.receivers=receivers;
        } else probe.receivers=receivers;
        probe.hasListener=true;probe.listenerPos={listener[0],listener[1],listener[2]};probe.listenerYaw=listener[3];
        for(int s=0;s<S;++s){
            if (effSrcs) {
                probe.sources[s].pos={(*effSrcs)[(size_t)s][0],(*effSrcs)[(size_t)s][1],(*effSrcs)[(size_t)s][2]};
                probe.sources[s].azimuthDeg=(*effSrcs)[(size_t)s][3];
            } else {
                probe.sources[s].pos={params[s*4].load(),params[s*4+1].load(),params[s*4+2].load()};
                probe.sources[s].azimuthDeg=params[s*4+3].load();
            }
            auto state=currentSource(s);probe.sources[s].directivity=state.directivity;probe.sources[s].instrument=state.instrument;probe.sources[s].instrumentAmount=state.instrumentAmount;probe.sources[s].aimAzDeg=state.aimAzDeg;probe.sources[s].aimElDeg=state.aimElDeg;probe.sources[s].aimRollDeg=state.aimRollDeg;probe.sources[s].pattern=state.pattern;
        }
        return probe;
    }
    double settledTailLength(const World& world,const double* listener,const std::vector<Transducer>& receivers,const std::function<bool()>& cancel,const std::vector<std::array<double, 4>>* effSrcs = nullptr) {
        return cachedTailSeconds(buildLengthProbe(world,listener,receivers,effSrcs),cfg.erOrder,world.tailAbsorption,cancel,tailExecution(cancel));
    }
    // R080-F5: the pose graph of a new world, built from the same lengthProbe and listener as motionDoor. Only
    // under EngineConfig::motionGraphBank (F6 drops the switch); before the world is published.
    void attachMotionGraph(World& world) const {
        if (cfg.motionGraphBank && world.pauseBake && world.sc.hasListener)
            world.motionGraph = std::make_shared<const MotionPoseGraph>(
                buildMotionPoseGraph(world.lengthProbe, world.sc.listenerPos));
    }
    double jumpTailLength(const World& world,const double* listener,const std::vector<Transducer>& receivers,bool& cacheHit,const std::vector<std::array<double, 4>>* effSrcs = nullptr) {
        const auto cached = cachedEffectiveTailSeconds(buildLengthProbe(world, listener, receivers, effSrcs),
            cfg.erOrder, world.tailAbsorption, false);
        cacheHit = cached.has_value();
        if (cached) return *cached;
        return std::min(std::max(std::max(world.sc.length, roomTailLength.load(std::memory_order_relaxed)), 0.2), 20.0);
    }
    void publishTailLength(const std::shared_ptr<World>& old,double length) {
        if(length==old->sc.length)return;
        Scene modeled=old->sc;modeled.length=length;
        auto updated=std::make_shared<World>(World::AlreadyModeled{},std::move(modeled),*old);
        std::lock_guard<std::mutex> lock(worldMx);
        if(latest!=old)return; // a newer geometry request owns the publication
        worlds.push_back(updated);latest=updated;
        std::atomic_store(&analysisScene,std::shared_ptr<const Scene>(updated,&updated->sc));
    }

    // ---- shared late field (worker, or the constructor with initial = true) ----
    // Re-traces the sources that moved, rebuilds the common per-receiver tail IRs from the average energy
    // envelope and publishes the per-source/per-receiver/per-band gains. Returns false if nothing changed.
    // E4a: with `settle` (the pose snapshot [listener 4][source 4 each] a move came to rest at) it re-traces every source
    // whose pose differs from the one its histogram was traced at (all of them when the listener moved) on copies, so a
    // cancelled re-trace changes nothing, and publishes a Transition (long crossfade, then the normalization handover)
    // instead of the short swap. The IR and gains it ends with are computed exactly as the constructor computes them.
    bool sharedRebuild(bool initial, const std::vector<double>* settle = nullptr, const std::function<bool()>& settleCancel = {}, bool jumpRebuild = false, uint64_t jumpTag = 0, MotionPhoto* photo = nullptr,
                       StateKeyTail* stateKey = nullptr, const World* keyWorld = nullptr, size_t* stateBudget = nullptr,
                       const std::vector<double>* statePose = nullptr) {
        const auto request = motionRequest.load(std::memory_order_acquire);
        if (!stateKey && bool(request & 1) != (photo != nullptr)) return false;
        std::shared_ptr<World> snapshot;
        if (!stateKey) {
            bakePreempt.fetch_add(1);if(bakeRequested.load())bakeWaitReason=jumpRebuild?1:settle?7:2;
            std::lock_guard<std::mutex> lk(worldMx);
            snapshot = latest;
        }
        const World* wsnap = stateKey ? keyWorld : snapshot.get();
        const auto* fixedPose = statePose ? statePose : settle;
        if(!initial&&poseScaleReady.load(std::memory_order_acquire)!=wsnap->constructionPoseScale)return false;
        Scene scn = wsnap->sc;
        double lst[4];
        {
            double rawLst[4];
            for (int i = 0; i < 4; ++i) rawLst[i] = fixedPose ? (*fixedPose)[(size_t)i] : params[S * 4 + i].load();
            SurfaceSideHist stateHist;
            resolvePose4(wsnap->geo, wsnap->serial, stateKey ? stateHist : workerLstHist, rawLst, lst);
            if (photo) {
                lst[0] = photo->listener.x; lst[1] = photo->listener.y; lst[2] = photo->listener.z;
                lst[3] = wsnap->sc.hasListener ? wsnap->sc.listenerYaw : yaw0;
                scn.length = photo->length;
            }
        }
        std::vector<Transducer> rc;
        resolvedReceivers(wsnap->geo, lst, rc, false);
        std::vector<std::array<double, 4>> poses((size_t)S);
        for (int s = 0; s < S; ++s) {
            if (photo) {
                const auto& st = photo->sources[(size_t)s];
                poses[(size_t)s] = {st.pos.x, st.pos.y, st.pos.z, st.azimuthDeg};
                continue;
            }
            double rawS[4], effS[4];
            for (int i = 0; i < 4; ++i) rawS[i] = fixedPose ? (*fixedPose)[(size_t)(4 + 4 * s + i)] : params[s * 4 + i].load();
            SurfaceSideHist stateHist;
            resolvePose4(wsnap->geo, wsnap->serial, stateKey ? stateHist : workerSrcHist[(size_t)s], rawS, effS);
            for (int i = 0; i < 4; ++i) poses[(size_t)s][(size_t)i] = effS[i];
        }
        struct SharedBusyGuard {
            std::atomic<bool>& flag;
            bool armed = false;
            void arm() noexcept {
                if (!armed) {
                    flag.store(true, std::memory_order_release);
                    armed = true;
                }
            }
            ~SharedBusyGuard() noexcept {
                if (armed) flag.store(false, std::memory_order_release);
            }
        } busyGuard{sharedBusy};
        if (settle) {
            busyGuard.arm();
            scn.length = settledTailLength(*wsnap, lst, rc, [&]{return !running||geomSerial.load()!=wsnap->serial||qualitySerial.load()!=workerQuality||(settleCancel&&settleCancel())||(cfg.cancelled&&cfg.cancelled());}, &poses);
            sharedLengthCheck = false;
        } else if (jumpRebuild) {
            busyGuard.arm();
            bool cacheHit = false;
            scn.length = jumpTailLength(*wsnap, lst, rc, cacheHit, &poses);
            sharedLengthCheck = !cacheHit;
        }
        const bool durationChanged=photo || scn.length!=wsnap->sc.length;
        const double dl = std::hypot(std::hypot(lst[0] - sLastLst[0], lst[1] - sLastLst[1]), lst[2] - sLastLst[2]);
        const double dYawL = std::fabs(std::remainder(lst[3] - sLastLst[3], 360.0));
        const int tsStart = transState.load(std::memory_order_acquire);
        const bool all = settle ? (lst[0] != sLastLst[0] || lst[1] != sLastLst[1] || lst[2] != sLastLst[2] || lst[3] != sLastLst[3])
                                : (jumpRebuild ? (initial || tsStart != 0 || !pubIsRef || wsnap->serial != sLastGeom || workerTraceQuality != sLastTraceQuality || dl > 0.001 || dYawL > 0.1)
                                               : (initial || wsnap->serial != sLastGeom || workerTraceQuality != sLastTraceQuality || dl > 0.05 || std::fabs(lst[3] - sLastLst[3]) > 2));
        const int rays = std::max(1500, cfg.tailRays / std::max(1, S));
        std::vector<int> dirty;
        for (int s = 0; s < S; ++s) {
            Src& sp = *srcs[(size_t)s];
            const auto& p = poses[(size_t)s];
            if (settle) {
                if (all || p[0] != sp.lastPose[0] || p[1] != sp.lastPose[1] || p[2] != sp.lastPose[2] || p[3] != sp.lastPose[3]) dirty.push_back(s);
                continue;
            }
            const double dp = std::hypot(std::hypot(p[0] - sp.lastPose[0], p[1] - sp.lastPose[1]), p[2] - sp.lastPose[2]);
            const double dYawS = std::fabs(std::remainder(p[3] - sp.lastPose[3], 360.0));
            if (jumpRebuild ? (all || dp > 0.001 || dYawS > 0.1 || workerPattern(s) != sp.lastPattern)
                            : (all || dp > 0.05 || std::fabs(p[3] - sp.lastPose[3]) > 2 || workerPattern(s) != sp.lastPattern)) dirty.push_back(s);
        }
        if (durationChanged) { dirty.clear(); for (int s = 0; s < S; ++s) dirty.push_back(s); }
        const bool decayOnly = (!initial && !settle && !jumpRebuild && dirty.empty() && workerQuality != sLastQuality && !cachedFinalizedAvg.h.empty());
        if (dirty.empty() && !decayOnly) return false;
        const auto rebuildPose=livePose();
        const bool cancelOnPose = !stateKey && !photo && ((settle != nullptr) || (!jumpRebuild && cfg.motionMode <= 0));
        const auto cancelled=[&]{return !running||motionRequest.load(std::memory_order_relaxed)!=request||geomSerial.load()!=wsnap->serial||traceQualitySerial.load(std::memory_order_acquire)!=workerTraceQuality||(!decayOnly&&qualitySerial.load(std::memory_order_acquire)!=workerQuality)||(cfg.cancelled&&cfg.cancelled())||(settleCancel&&settleCancel())||(cancelOnPose&&livePoseFar(rebuildPose,cfg.motionDeadbandM,cfg.motionDeadbandDeg));};
        // Give the audio callback cache and core headroom during a bounded multi-photo build.
        const unsigned maxWidth = photo && photo->sampleLimit ? 4u : std::numeric_limits<unsigned>::max();
        const auto execution=tailExecution(cancelled,maxWidth);
        if (!stateKey) busyGuard.arm();
        // Settle and jump re-traces work on copies and commit only when complete.
        const bool useCopies = (settle != nullptr) || jumpRebuild || stateKey;
        std::vector<TailHist> work;
        std::vector<int> workRays;
        if (stateKey) { work.resize((size_t)S); workRays.resize((size_t)S); }
        else if (useCopies) { work = srcHist; workRays = histRays; }
        std::vector<TailHist>& hist = useCopies ? work : srcHist;
        std::vector<int>& hRays = useCopies ? workRays : histRays;
        TailHist avg;
        std::vector<double> E((size_t)S * R * NB, 0.0), Eavg((size_t)R * NB, 0.0);
        bool sparse = false;
        int usedRays = 0;
        if (decayOnly) {
            avg = cachedFinalizedAvg;
            E = cachedE;
            usedRays = cachedUsedRays;
            sparse = cachedSparse;
        } else {
            // Retain raw moments in the cache; assess confidence only after pooling.
            auto traceSources = [&](const std::vector<int>& ids, int count) {
                std::vector<TailTraceSource> requests;
                requests.reserve(ids.size());
                for (int id : ids) {
                    const auto s = static_cast<size_t>(id);
                    Transducer st = photo ? photo->sources[s] : currentSource(id);
                    st.pos = {poses[s][0], poses[s][1], poses[s][2]};
                    st.azimuthDeg = poses[s][3];
                    if (!photo) st.pattern = workerPattern(id);
                    requests.push_back({std::move(st), scn.seed + 131 * id});
                }
                auto traced = traceTailBatch(scn, requests, rc, cfg.erOrder, count, execution);
                for (size_t i = 0; i < ids.size(); ++i) {
                    const auto s = static_cast<size_t>(ids[i]);
                    hist[s] = std::move(traced[i]);
                    hRays[s] = count;
                    if (!useCopies) {
                        srcs[s]->lastPattern = requests[i].source.pattern;
                        for (int p = 0; p < 4; ++p) srcs[s]->lastPose[p] = poses[s][p];
                    }
                }
            };
            if(durationChanged){dirty.clear();for(int s=0;s<S;++s)dirty.push_back(s);}
            traceSources(dirty, rays);
            const size_t nBins = hist[0].nBins;
            int targetRays = rays;
            for (;;) {
                avg = TailHist{};
                avg.nBins = nBins; avg.binDur = hist[0].binDur;
                avg.h.resize(R); avg.h2.resize(R);
                for (int r = 0; r < R; ++r)
                    for (int b = 0; b < NB; ++b) {
                        auto& dst = avg.h[r][b]; auto& dst2 = avg.h2[r][b];
                        dst.assign(nBins, 0.0); dst2.assign(nBins, 0.0);
                        for (int s = 0; s < S; ++s) {
                            const auto& h = hist[s].h[r][b]; const auto& h2 = hist[s].h2[r][b];
                            double e = 0;
                            for (size_t k = 0; k < nBins; ++k) {
                                dst[k] += h[k] / S; dst2[k] += h2[k] / ((double)S * S); e += h[k];
                            }
                            E[((size_t)s * R + r) * NB + b] = e;
                        }
                    }
                TailHist raw = avg;
                finalizeTail(avg, true, execution); // R081-F3: on the pool, bit-identical
                sparse = tailNeedsMoreRays(raw, avg);
                if (!sparse || targetRays >= rayLimit(rays)) break;
                targetRays = std::min(rayLimit(rays), targetRays * 2);
                std::vector<int> refine;
                for (int s = 0; s < S; ++s) if (hRays[s] < targetRays) {
                    if (useCopies && std::find(dirty.begin(), dirty.end(), s) == dirty.end()) dirty.push_back(s);
                    refine.push_back(s);
                }
                traceSources(refine, targetRays);
            }
            for (int count : hRays) usedRays += count;
            if (!useCopies) {
                cachedFinalizedAvg = avg;
                cachedE = E;
                cachedUsedRays = usedRays;
                cachedSparse = sparse;
            }
        }
        if (!stateKey) publishDiagnostics(avg, usedRays, S * rayLimit(rays), sparse);
        // Normalize against the finalized IR, preserving each source's measured
        // band energy even when extrapolation changes the common envelope area.
        for (int r = 0; r < R; ++r)
            for (int b = 0; b < NB; ++b) {
                double e = 0;
                for (double v : avg.h[(size_t)r][(size_t)b]) e += v;
                Eavg[(size_t)r * NB + b] = e;
            }
        if (photo && photo->zonedFeed) {
            photo->zonedRays = hRays.front();
            for (int r = 0; r < R; ++r)
                for (int b = 0; b < NB; ++b) {
                    const double energy = Eavg[(size_t)r * NB + b];
                    photo->zonedFeedNorm[(size_t)r][b] = energy > 0. ? (float)(1. / std::sqrt(energy)) : 0.f;
                }
        }
        const int inactive = 1 - lateGcur.load();
        auto& bakeRef=bakeRefPoseBuffers[(size_t)inactive];
        if (!photo && !stateKey) {
            bakeRef.resize((size_t)(S+1)*4);for(int k=0;k<4;++k)bakeRef[(size_t)k]=lst[k];for(int s=0;s<S;++s)for(int k=0;k<4;++k)bakeRef[(size_t)(4+4*s+k)]=poses[(size_t)s][(size_t)k];if(initial)bakeAudioRefPose=bakeRef;
            bakeNormBuffers[(size_t)inactive]=Eavg;
            if(initial)bakeAudioNorm=Eavg;
        }
        std::unique_lock<std::mutex> snapshotLock(irSnapshotMx, std::defer_lock);
        if (!stateKey) snapshotLock.lock();
        std::vector<float> G((size_t)R * S * 8, 0.f);
        for (int r = 0; r < R; ++r)
            for (int s = 0; s < S; ++s)
                for (int b = 0; b < 8; ++b) {
                    const double ea = b < NB ? Eavg[(size_t)r * NB + b] : 0.0;
                    G[((size_t)r * S + s) * 8 + b] = (b < NB && ea > 0) ? (float)std::sqrt(E[((size_t)s * R + r) * NB + b] / ea) : 0.f;
                }
        // Apply AFTER computing the physical source/average gain ratio. Renormalizing
        // against a boosted tail would cancel its onset-preserving decay change.
        const TailHist unshapedAvg = avg;
        reshapeTailDecay(avg, cfg.decayMultipliers);
        size_t N = cfg.decayMultipliers == std::array<double,3>{{1,1,1}} ? (size_t)std::ceil(scn.length * sr) : (size_t)std::ceil(avg.nBins*avg.binDur*sr);
        if (photo && photo->sampleLimit) N = std::min(N, photo->sampleLimit);
        const int tailChannels = photo ? photo->tailChannels(R) : R;
        if (stateBudget) reserveMotionSpectra(*stateBudget, N, stateKey && photo, tailChannels);
        if (!stateKey) renderedSeconds.store(N/sr);
        // common IRs
        BandBuf buf((size_t)tailChannels);
        for (auto& r : buf)
            for (auto& b : r) b.assign(N, 0.0);
        addTailNoise(scn, avg, scn.seed, buf, execution);
        // E4a: the same IR expressed in the current normalization (band b of receiver r scaled by sqrt(Nold / Nnew)):
        // with the gains of the new pose in the old normalization it sounds exactly like the new IR with the new gains.
        std::vector<float> cmul((size_t)R * 8, 1.f);
        if (settle) {
            for (int r = 0; r < R; ++r)
                for (int b = 0; b < NB; ++b) {
                    const double o = mref.N[(size_t)r * NB + b], nn = Eavg[(size_t)r * NB + b];
                    cmul[(size_t)r * 8 + b] = (o > 0 && nn > 0) ? (float)std::sqrt(o / nn) : 1.f;
                }
        }
        auto ir = combineBands(buf, sr, execution);
        fadeTailEnd(ir, N, sr);
        const int bins = (B + 1 + 15) & ~15;
        auto writeSlot = [&](Slot& sl, size_t receiver) {
            sl.samples = receiver < (size_t)tailChannels ? N : 0;
            sl.revision = workerQuality; sl.sceneRevision = wsnap->serial;
            if (!sl.samples) {
                std::vector<float>().swap(sl.re);
                std::vector<float>().swap(sl.im);
                sl.partitions = 0;
                return;
            }
            const auto& x = ir[receiver];
            FFTf wf(2*B);std::vector<cf> tmp(2*B);
            sl.partitions = std::min(tailPartitionsMax, (int)((N-1)/B));
            sl.re.resize((size_t)sl.partitions*bins); sl.im.resize(sl.re.size());
            for (int k = 0; k < sl.partitions; ++k) {
                if(cancelled())throw std::runtime_error("Tail rebuild cancelled");
                for (int i = 0; i < 2 * B; ++i) tmp[(size_t)i] = {0, 0};
                for (int i = 0; i < B; ++i) {
                    const size_t idx = (size_t)(k + 1) * B + i;  // drop the first B samples: latency compensation
                    if (idx < N) tmp[(size_t)i].re = x[idx];
                }
                wf.run(tmp.data(), false);
                const size_t o = (size_t)k * bins;
                for (int b = 0; b <= B; ++b) { sl.re[o + (size_t)b] = tmp[(size_t)b].re; sl.im[o + (size_t)b] = tmp[(size_t)b].im; }
                for (int b = B + 1; b < bins; ++b) { sl.re[o + (size_t)b] = 0.f; sl.im[o + (size_t)b] = 0.f; }
            }
        };
        if (stateKey) {
            auto write = [&](size_t r) { writeSlot(stateKey->slots[r], r); };
            if (N >= 65536) rebuildFor((size_t)R, write, maxWidth);
            else for (int r = 0; r < R; ++r) write((size_t)r);
            if (cancelled()) throw std::runtime_error("State key superseded");
            if (photo) {
                photo->feed = std::move(G);
                storeSharedMotionWindows(*photo, hist);
            } else stateKey->gain = std::move(G);
            return true;
        }
        const uint64_t epoch = ++epochCounter;
        std::vector<int> wslot((size_t)R);
        const int ts = transState.load(std::memory_order_acquire);
        auto finishSlot=[&](size_t receiver){
            const int r=(int)receiver;
            TailConv& t = *sconv[(size_t)r];
            int w = initial ? 0 : (t.curAtomic.load() == 0 ? 1 : 0);
            if (!initial && (ts == 2 || ts == 3)) w = trans.slotX[(size_t)r];  // handover: the third slot is free
            if (settle) {
                const int cur = t.curAtomic.load();
                trans.slotX[(size_t)r] = (cur + 1) % 3;
                trans.slotH[(size_t)r] = (cur + 2) % 3;
                const int fresh = trans.slotH[(size_t)r];
                writeSlot(t.slot[fresh], receiver);
                for (int row = r; row < groupRows; row += R) {
                    auto& conv = *sconv[(size_t)row];
                    if (row >= R) conv.slot[fresh].shareImpulse(t.slot[fresh]);
                    std::fill(conv.freshRe.begin(),conv.freshRe.end(),0.f);std::fill(conv.freshIm.begin(),conv.freshIm.end(),0.f);
                    std::fill(conv.freshPrev.begin(),conv.freshPrev.end(),0.f);std::fill(conv.freshIn.begin(),conv.freshIn.end(),0.f);
                    std::fill(conv.freshNz.begin(),conv.freshNz.end(),uint8_t(0));
                }
                handoverCorrelation(t,t.slot[cur],t.slot[fresh]);
                return;
            }
            wslot[(size_t)r] = w;
            writeSlot(t.slot[w], receiver);
            for (int row = r + R; row < groupRows; row += R)
                sconv[(size_t)row]->slot[w].shareImpulse(t.slot[w]);
        };
        if (N >= 65536) rebuildFor((size_t)R, finishSlot, maxWidth);
        else for (size_t receiver = 0; receiver < (size_t)R; ++receiver) finishSlot(receiver);
        if(cancelled()){
            renderedSeconds.store(sconv.front()->slot[sconv.front()->curAtomic.load()].samples/sr);
            throw std::runtime_error("Tail rebuild cancelled");
        }
        if (photo) {
            photo->slots = std::move(wslot);
            photo->feed = std::move(G);
            ++refreshCount;
            return true;
        }
        if (settle) {
            // the gains of the new pose in the old normalization, published first (exact), then the transition
            std::vector<float> Gp((size_t)R * S * 8, 0.f);
            for (int r = 0; r < R; ++r)
                for (int s = 0; s < S; ++s)
                    for (int b = 0; b < NB; ++b) {
                        const double o = mref.N[(size_t)r * NB + b];
                        Gp[((size_t)r * S + s) * 8 + b] = o > 0 ? (float)std::sqrt(E[((size_t)s * R + r) * NB + b] / o) : 0.f;
                    }
            if(cancelled())throw std::runtime_error("Tail rebuild cancelled");
            publishMotion(Gp, true, mref.epoch);
            trans.gNew = G; trans.cmul = cmul; trans.epoch = epoch;bakeTransNorm=Eavg;bakeTransRefPose=bakeRef;
            trans.fadeBlocks = std::max(1, (int)std::lround(cfg.motionFadeSec * sr / B));
            lateGjumpSerial[(size_t)inactive] = 0;
            lateGbuf[(size_t)inactive] = G;  // what copyTailForOffline copies (no serial: the audio takes it from the transition)
            lateGepoch[(size_t)inactive] = epoch;
            lateGcur.store(inactive);
            transState.store(1, std::memory_order_release);
            srcHist.swap(work);
            histRays.swap(workRays);
            cachedFinalizedAvg = unshapedAvg;
            cachedE = E;
            cachedUsedRays = usedRays;
            cachedSparse = sparse;
            for (int s : dirty)
                for (int i = 0; i < 4; ++i) srcs[(size_t)s]->lastPose[i] = poses[(size_t)s][(size_t)i];
        } else {
            if(cancelled())throw std::runtime_error("Tail rebuild cancelled");
            lateGjumpSerial[(size_t)inactive] = jumpRebuild ? jumpTag : 0;
            lateGbuf[(size_t)inactive] = G;
            lateGepoch[(size_t)inactive] = epoch;
            lateGcur.store(inactive);
            ++lateGserial;
            if (initial) {
                bakeReferenceGain=G;
                lateGuse = G;  // nothing is playing yet: no easing
                lateGlocal = G;
                lateGtarget = lateGlocal.data();
                lateGseen = lateGserial.load();
                lateGseenPub.store(lateGseen);
                audioEpoch.store(epoch);
            } else {
                for (int r = 0; r < R; ++r) sconv[(size_t)r]->pending.store(wslot[(size_t)r]);
            }
            if (jumpRebuild) {
                srcHist.swap(work);
                histRays.swap(workRays);
                cachedFinalizedAvg = unshapedAvg;
                cachedE = E;
                cachedUsedRays = usedRays;
                cachedSparse = sparse;
                for (int s : dirty) {
                    srcs[(size_t)s]->lastPattern = std::min(std::max(workerPattern(s), 0.0), 1.0);
                    for (int i = 0; i < 4; ++i) srcs[(size_t)s]->lastPose[i] = poses[(size_t)s][(size_t)i];
                }
            }
        }
        // the reference of the motion estimates: the poses, energies and normalization of this build
        mref.epoch = epoch; mref.E = E; mref.N = Eavg; mref.G = G;
        if (!decayOnly) {
            for (int i = 0; i < 4; ++i) mref.lst[i] = lst[i];
            mref.pose.resize((size_t)S);
            for (int s = 0; s < S; ++s) for (int i = 0; i < 4; ++i) mref.pose[(size_t)s][(size_t)i] = srcs[(size_t)s]->lastPose[i];
            mref.recValid = false;
        }
        prevPub = G; pubIsRef = true;
        {
            std::lock_guard<std::mutex> lk(epochMx);
            epochN.push_back({epoch, Eavg});
            if (epochN.size() > 6) epochN.erase(epochN.begin());
        }
        if (!decayOnly) {
            for (int i = 0; i < 4; ++i) { sLastLst[i] = lst[i]; stRefLst[(size_t)i].store(lst[i]); }
        }
        sLastGeom = wsnap->serial;
        sLastQuality = workerQuality;
        sLastTraceQuality = workerTraceQuality;
        if (!decayOnly) {
            for(int s=0;s<S;++s) {
                auto source=scn.sources[s]; source.pos={poses[s][0],poses[s][1],poses[s][2]}; source.azimuthDeg=poses[s][3];
                source.pattern=srcs[s]->lastPattern;
                updateAutoPoint(s,scn,source,rc,srcHist[s]);
            }
            publishAutoEnergy();
        }
        if(settle||jumpRebuild)publishTailLength(snapshot,scn.length);
        sharedBusy.store(false,std::memory_order_release);
        ++refreshCount;
        return true;
    }

    // E4a: motion targets to the audio thread. G is in the normalization of mref; it is converted to the epoch the audio
    // thread is in (or `epoch`), whose IR the gains feed. Worker only.
    bool publishMotion(const std::vector<float>& G, bool exact, uint64_t epoch = 0) {
        const uint64_t te = epoch ? epoch : audioEpoch.load(std::memory_order_acquire);
        std::vector<float>& dst = mBuf[(size_t)mBack];
        if (te == mref.epoch) dst = G;
        else {
            std::vector<double> Nt;
            {
                std::lock_guard<std::mutex> lk(epochMx);
                for (const auto& e : epochN) if (e.first == te) Nt = e.second;
            }
            if (Nt.empty()) return false;
            for (int r = 0; r < R; ++r)
                for (int s = 0; s < S; ++s)
                    for (int b = 0; b < 8; ++b) {
                        const size_t i = ((size_t)r * S + s) * 8 + b;
                        const double nt = b < NB ? Nt[(size_t)r * NB + b] : 0.0, nm = b < NB ? mref.N[(size_t)r * NB + b] : 0.0;
                        dst[i] = (nt > 0 && nm > 0) ? (float)(G[i] * std::sqrt(nm / nt)) : 0.f;
                    }
        }
        mEpoch[(size_t)mBack] = te;
        mJumpSerial[(size_t)mBack] = workerJumpSeen.load(std::memory_order_relaxed);
        mExact[(size_t)mBack] = exact;
        mBack = mMid.exchange(mBack | 4, std::memory_order_acq_rel) & 3;
        ++stPublished;
        return true;
    }

    static bool poseFar(const double* a, const double* b, double dm, double ddeg) {
        return std::hypot(std::hypot(a[0] - b[0], a[1] - b[1]), a[2] - b[2]) > dm || std::fabs(std::remainder(a[3] - b[3], 360.0)) > ddeg;
    }
    bool posesFar(const std::vector<double>& a, const std::vector<double>& b, double dm, double ddeg) const {
        for (int k = 0; k <= S; ++k) if (poseFar(&a[(size_t)4 * k], &b[(size_t)4 * k], dm, ddeg)) return true;
        return false;
    }
    bool livePoseFar(const std::vector<double>& reference,double dm,double ddeg)const{
        if(reference.size()!=(size_t)(S+1)*4)return true;
        for(int object=0;object<=S;++object){double p[4];int offset=object==0?S*4:(object-1)*4;for(int k=0;k<4;++k)p[k]=params[offset+k].load();if(poseFar(p,reference.data()+object*4,dm,ddeg))return true;}
        return false;
    }
    std::vector<double> livePose() const {
        std::vector<double> P((size_t)(S + 1) * 4);
        for (int i = 0; i < 4; ++i) P[(size_t)i] = params[S * 4 + i].load();
        for (int s = 0; s < S; ++s) for (int i = 0; i < 4; ++i) P[(size_t)(4 + 4 * s + i)] = params[s * 4 + i].load();
        return P;
    }
    std::vector<double> refPose() const {
        std::vector<double> P((size_t)(S + 1) * 4);
        for (int i = 0; i < 4; ++i) P[(size_t)i] = sLastLst[i];
        for (int s = 0; s < S; ++s) for (int i = 0; i < 4; ++i) P[(size_t)(4 + 4 * s + i)] = srcs[(size_t)s]->lastPose[i];
        return P;
    }

    // E4a motion estimate of the late gains at pose P (worker). Per source, receiver and band the late energy relative to
    // the reference build is fused in the log domain from (a) the prior "no change" (standard deviation 6 dB per metre
    // moved), (b) a forward trace of motionForwardRays rays with per-ray random streams (absolute, against the
    // reference's full trace) and (c) one reciprocal trace from the listener to all sources (ratio to the same trace at
    // the reference), each weighted by its inverse variance from the per-ray sums of squares. A value whose measured
    // variance says it is unreliable (standard deviation above motionHoldDb) keeps the previous gain.
    void motionEstimate(const std::vector<double>& P, const World& w) {
        std::vector<uint8_t> bakeCovered((size_t)S, 0);
        if(bakeEnabled.load()) {
            auto tables=std::atomic_load(&bakeDiagnosticList);
            if(tables){
                for(const auto& t:*tables){
                    if(!bakeContextTable(t,true))continue;
                    double u=0;bool covered=false;
                    if(t.path.recorded){
                        covered=t.projectJoint(P.data(),u);
                    }else if(t.hasDeclaredJoint()){
                        covered=t.projectDeclared(P.data(),u);
                    }else{
                        const int moving=t.path.object<0?0:4+4*t.path.object;
                        covered=t.path.project(P.data()+moving,u);
                        if(covered)for(size_t j=1;j<t.movingPaths.size();++j){
                            const auto&path=t.movingPaths[j];
                            const int off=path.object<0?0:4+4*path.object;
                            covered=covered&&path.matchesAt(P.data()+off,u);
                        }
                    }
                    if(covered)for(int s:t.groupSources)if(s>=0&&s<S)bakeCovered[(size_t)s]=1;
                }
            }
        }
        const double dm = cfg.motionDeadbandM, dd = cfg.motionDeadbandDeg;
        const bool lmoved = poseFar(P.data(), mref.lst, dm, dd);
        bool allCovered=true;
        for(int s=0;s<S;++s){
            const bool smoved=lmoved||poseFar(&P[(size_t)(4+4*s)],mref.pose[(size_t)s].data(),dm,dd);
            if(smoved&&!bakeCovered[(size_t)s]){allCovered=false;break;}
        }
        if(allCovered)return;

        const auto t0 = std::chrono::steady_clock::now();
        const Scene& scn = w.sc;
        long long work = 0, wk = 0;
        const auto cancel = [&]{ return !running || geomSerial.load() != w.serial || qualitySerial.load() != workerQuality || jumpSerial.load(std::memory_order_acquire) != workerJumpSeen.load(std::memory_order_relaxed); };
        const double stopDb = -20;
        const int KF = std::max(8, cfg.motionForwardRays), KR = std::max(64, cfg.motionReciprocalRays);
        auto srcAt = [&](int s, const double* p) {
            Transducer t = currentSource(s);
            t.pos = {p[0], p[1], p[2]}; t.azimuthDeg = p[3]; t.pattern = workerPattern(s);
            return t;
        };
        if (!mref.recValid) {
            std::vector<Transducer> rc0, st0;
            resolvedReceivers(w.geo, mref.lst, rc0, false);
            for (int s = 0; s < S; ++s) st0.push_back(srcAt(s, mref.pose[(size_t)s].data()));
            mref.rec = traceLateReciprocal(scn, Vec3{mref.lst[0], mref.lst[1], mref.lst[2]}, rc0, st0, cfg.erOrder, KR, scn.seed + 4242, stopDb, cancel, &wk, &mref.recSq);
            work += wk; mref.recValid = true;
        }
        std::vector<Transducer> rc, st1;
        resolvedReceivers(w.geo, P.data(), rc, false);
        for (int s = 0; s < S; ++s) st1.push_back(srcAt(s, &P[(size_t)(4 + 4 * s)]));
        std::vector<std::array<double, NB>> recSq1;
        const auto rec1 = traceLateReciprocal(scn, Vec3{P[0], P[1], P[2]}, rc, st1, cfg.erOrder, KR, scn.seed + 4242, stopDb, cancel, &wk, &recSq1);
        work += wk;
        const double dl = std::hypot(std::hypot(P[0] - mref.lst[0], P[1] - mref.lst[1]), P[2] - mref.lst[2]) + 0.5 * std::fabs(std::remainder(P[3] - mref.lst[3], 360.0)) / 90;
        const double vHold = (cfg.motionHoldDb / 4.343) * (cfg.motionHoldDb / 4.343);  // variance of ln(energy)
        std::vector<float> G = prevPub;
        unsigned long long held = 0;
        for (int s = 0; s < S; ++s) {
            const double* ps = &P[(size_t)(4 + 4 * s)];
            const auto& p0 = mref.pose[(size_t)s];
            if (!lmoved && !poseFar(ps, p0.data(), dm, dd)) {
                for (int r = 0; r < R; ++r) for (int b = 0; b < 8; ++b) G[((size_t)r * S + s) * 8 + b] = mref.G[((size_t)r * S + s) * 8 + b];
                continue;
            }
            if (!lmoved && bakeCovered[(size_t)s]) continue;
            const double dist = dl + std::hypot(std::hypot(ps[0] - p0[0], ps[1] - p0[1]), ps[2] - p0[2]) + 0.5 * std::fabs(std::remainder(ps[3] - p0[3], 360.0)) / 90;
            std::vector<std::array<double, NB>> sqF;
            const auto F1 = traceTailEnergyCRN(scn, st1[(size_t)s], rc, cfg.erOrder, KF, scn.seed + 131 * s, stopDb, cancel, &wk, &sqF);
            work += wk;
            const double sd = std::max(1e-4, 6.0 * dist / 4.343), vA = sd * sd;
            for (int r = 0; r < R; ++r)
                for (int b = 0; b < NB; ++b) {
                    const size_t gi = ((size_t)r * S + s) * 8 + b, ei = ((size_t)s * R + r) * NB + b, ki = (size_t)s * R + r;
                    const double F = mref.E[ei], Nn = mref.N[(size_t)r * NB + b], f1 = F1[(size_t)r][(size_t)b];
                    if (Nn <= 0) { ++held; continue; }
                    double est;
                    if (F <= 0) {  // nothing at the reference: only the absolute forward trace can say something
                        const double vF = f1 > 0 ? sqF[(size_t)r][(size_t)b] / (f1 * f1) + 1e-6 : 1e30;
                        if (f1 > 0 && vF > vHold) { ++held; continue; }
                        est = f1;
                    } else {
                        double lB = 0, vB = 1e30, lr = 0, vr = 1e30;
                        if (f1 > 0) { lB = std::log(f1 / F); vB = sqF[(size_t)r][(size_t)b] / (f1 * f1) + 1e-6; }
                        const double c0 = mref.rec[ki][(size_t)b], c1 = rec1[ki][(size_t)b];
                        if (c0 > 0 && c1 > 0) { lr = std::log(c1 / c0); vr = recSq1[ki][(size_t)b] / (c1 * c1) + mref.recSq[ki][(size_t)b] / (c0 * c0) + 1e-6; }
                        const double vm = 1.0 / (1.0 / vB + 1.0 / vr);
                        if (vm > vHold) { ++held; continue; }
                        const double l = std::min(6.9, std::max(-6.9, (lB / vB + lr / vr) / (1.0 / vA + 1.0 / vB + 1.0 / vr)));
                        est = F * std::exp(l);
                    }
                    G[gi] = (float)std::sqrt(est / Nn);
                }
        }
        if (publishMotion(G, false)) { prevPub = G; pubIsRef = false; }
        const double ms = 1000 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        stLastEstMs.store(ms); if (ms > stMaxEstMs.load()) stMaxEstMs.store(ms);
        stLastWork.store(work);
        ++stEstimates; stHeld += held;
    }

#include "baked_worker.inc"
#include "motion_worker.inc"
#include "motion_audio.inc"

    bool stateBankCurrent(const StateBank& bank) const noexcept {
        return bank.matches(geomSerial.load(std::memory_order_acquire),
                            qualitySerial.load(std::memory_order_acquire),
                            motionRequest.load(std::memory_order_acquire));
    }

    size_t stateSpectrumBytes(size_t samples, size_t rows) const noexcept {
        samples = std::max(size_t{1}, samples);
        const size_t parts = std::min((size_t)tailPartitionsMax, (samples - 1) / (size_t)B);
        const size_t bins = (size_t)((B + 1 + 15) & ~15);
        return rows * parts * bins * 2 * sizeof(float);
    }

    void reserveStateSpectra(size_t& remaining, size_t samples, size_t rows) const {
        const size_t bytes = stateSpectrumBytes(samples, rows);
        if (bytes > remaining) throw StateMemoryBudgetExceeded{};
        remaining -= bytes;
    }

    bool buildStateKey(StateBank& bank, int index, const std::function<bool()>& cancelled) {
        const auto& base = *bank.world;
        const auto& rawPose = bank.pose;
        const auto& axis = base.lengthProbe.stateAxes.front();
        if (axis.keys[(size_t)index].overrides.empty()) return true;
        Scene authored = buildStateKeyScene(base.lengthProbe, axis.id, axis.keys[(size_t)index].index);
        const double minimum = authored.length;
        const size_t voices = (size_t)(shared ? R : S);
        const size_t overhead = voices * sizeof(Slot) + (shared ? (size_t)R * S * 8 * sizeof(float) : 0u);
        const size_t used = bank.bytes + bank.earlyBytes;
        if (used + overhead > bank.memoryLimit) return false;
        const size_t remaining = bank.memoryLimit - used - overhead;
        const size_t rows = (size_t)R * (shared ? 1u : (size_t)S);
        if (stateSpectrumBytes((size_t)std::ceil(std::clamp(minimum, .2, 20.) * sr), rows) > remaining) return false;
        authored.length = cachedTailSeconds(authored, cfg.erOrder, base.tailAbsorption, cancelled, tailExecution(cancelled));
        World keyWorld(authored, maxWalls, base.tailAbsorption, minimum);
        keyWorld.serial = base.serial;
        keyWorld.constructionPoseScale = base.constructionPoseScale;

        double lst[4];
        SurfaceSideHist lstHist;
        resolvePose4(keyWorld.geo, base.serial, lstHist, rawPose.data(), lst);
        std::vector<Transducer> receivers;
        resolvedReceivers(keyWorld.geo, lst, receivers, !shared);
        std::vector<std::array<double, 4>> poses((size_t)S);
        const Vec3 listener = authored.hasListener ? authored.listenerPos : l0;
        bool probeMoved = lst[0] != listener.x || lst[1] != listener.y || lst[2] != listener.z || lst[3] != authored.listenerYaw;
        for (int r = 0; r < R; ++r) {
            const Vec3 delta = receivers[(size_t)r].pos - authored.receivers[(size_t)r].pos;
            probeMoved |= norm(delta) > 1e-6;
        }
        for (int s = 0; s < S; ++s) {
            SurfaceSideHist hist;
            auto& pose = poses[(size_t)s];
            resolvePose4(keyWorld.geo, base.serial, hist, &rawPose[(size_t)4 * (s + 1)], pose.data());
            const auto& t = authored.sources[(size_t)s];
            probeMoved |= pose[0] != t.pos.x || pose[1] != t.pos.y || pose[2] != t.pos.z || pose[3] != t.azimuthDeg;
        }
        if (probeMoved)
            keyWorld.sc.length = settledTailLength(keyWorld, lst, receivers, cancelled, &poses);
        if (stateSpectrumBytes((size_t)std::ceil(keyWorld.sc.length * sr), rows) > remaining) return false;

        StateKeyTail key;
        key.slots.resize(voices);
        size_t budget = remaining;
        if (shared) {
            if (!sharedRebuild(true, nullptr, cancelled, false, 0, nullptr, &key, &keyWorld, &budget, &rawPose))
                throw std::runtime_error("State key superseded");
        } else {
            for (int s = 0; s < S; ++s) {
                const auto& p = poses[(size_t)s];
                auto source = currentSource(s);
                source.pos = {p[0], p[1], p[2]};
                source.azimuthDeg = p[3];
                buildTail(s, keyWorld.sc, source, receivers, 0, base.serial, cancelled, false, false, false, &key.slots[(size_t)s], &budget);
            }
        }
        if (cancelled()) throw std::runtime_error("State key superseded");
        size_t bytes = key.slots.capacity() * sizeof(Slot) + key.gain.capacity() * sizeof(float);
        for (const auto& slot : key.slots) {
            bytes += (slot.re.capacity() + slot.im.capacity()) * sizeof(float);
            key.samples = std::max(key.samples, slot.samples);
        }
        if (bytes > bank.memoryLimit - used) return false;
        bank.bytes += bytes;
        bank.keys[(size_t)index] = std::move(key);
        return true;
    }

#include "state_early_worker.inc"
#include "state_worker.inc"

    bool stateBaseReady(uint64_t scene, uint64_t quality, uint64_t motion) {
        if (ackSerial.load(std::memory_order_acquire) != scene) return false;
        // Motion publishes the base slot and its material/anchor bank together.
        if (motion & 1)
            return motionReadyRequest.load(std::memory_order_acquire) == motion
                && motionReadyScene.load(std::memory_order_relaxed) == scene
                && motionReadyQuality.load(std::memory_order_relaxed) == quality
                && motionPending.load(std::memory_order_acquire) < 0;
        const auto ready = [=](const TailConv& tail) {
            return tail.pending.load(std::memory_order_acquire) < 0
                && tail.publishedHandover.load(std::memory_order_acquire) < 0
                && tail.appliedScene.load(std::memory_order_acquire) == scene
                && tail.appliedRevision.load(std::memory_order_acquire) == quality;
        };
        if (shared) {
            std::lock_guard<std::mutex> lock(irSnapshotMx);
            if (transState.load(std::memory_order_acquire) != 0
                || lateGseenPub.load(std::memory_order_acquire) != lateGserial.load(std::memory_order_acquire))
                return false;
            for (int r = 0; r < R; ++r) if (!ready(*sconv[(size_t)r])) return false;
        } else {
            for (const auto& s : srcs) if (!ready(s->tail)) return false;
        }
        return true;
    }

    void publishStateStatus(const World& world, StateTailPhase phase, const char* reason,
                            unsigned ready, size_t bytes, bool poseUpdate = false,
                            int motionAnchorCount = 0, bool motionAnchorsLimited = false,
                            const MotionStateSet* motionSet = nullptr, size_t motionBase = 0,
                            int motionGraphNodes = 0, int motionGraphNodesReady = 0) {
        constexpr double mib = 1024. * 1024.;
        StateTailStatus status;
        status.phase = phase;
        status.reasonCode = reason;
        status.motionGraphNodes = motionGraphNodes;
        status.motionGraphNodesReady = motionGraphNodesReady;
        status.extraMemoryMB = (double)bytes / mib;
        status.motionAnchorCount = motionAnchorCount;
        status.motionAnchorsLimited = motionAnchorsLimited;
        if (motionSet && motionSet->anchors) status.motionAnchorMemoryMB = motionSet->anchors->bytes / mib;
        else if (motionSet && motionSet->graph) status.motionAnchorMemoryMB = motionSet->graph->bytes / mib;
        const auto& keys = world.sc.stateAxes.front().keys;
        status.keyCount = (int)keys.size();
        for (size_t i = 0; i < keys.size(); ++i) {
            status.keys[i] = {keys[i].index, keys[i].pos, (ready & (1u << i)) != 0};
            if (motionSet && motionSet->world->serial == world.serial)
                status.keys[i].motionMemoryMB = (i == 0 ? motionBase : motionSet->keyBytes[i]) / mib;
        }
        std::lock_guard<std::mutex> lock(stateStatusMx);
        const auto now = std::chrono::steady_clock::now();
        if (stateStatusScene != world.serial || stateStatus.phase != phase || std::strcmp(stateStatus.reasonCode, reason) != 0) {
            if (poseUpdate && !cfg.manualWorker && (stateStatusScene == world.serial
                    || ((motionRequest.load(std::memory_order_relaxed) & 1) && stateStatus.keyCount > 0))
                && now - statePhaseSince < std::chrono::milliseconds(250)) {
                status.phase = stateStatus.phase;
                status.reasonCode = stateStatus.reasonCode;
            } else {
                statePhaseSince = now;
            }
        }
        stateStatus = status;
        stateStatusScene = world.serial;
    }

    bool prepareStateTailKey(StateBank& bank, int index) {
        const auto cancelled = [&] { return !running || !stateBankCurrent(bank); };
        try {
            if (buildStateKey(bank, index, cancelled)) {
                publishStateKey(bank, index);
                return true;
            }
        } catch (const StateMemoryBudgetExceeded&) {
            return false;
        } catch (const std::exception&) {
            bank.buildFailed = !cancelled();
        }
        return false;
    }

    std::unique_ptr<StateBank> newStateBank(std::shared_ptr<const World> world, uint64_t quality, uint64_t motion) {
        auto bank = std::make_unique<StateBank>();
        bank->world = std::move(world);
        bank->quality = quality;
        bank->motion = motion;
        bank->baseBuild = refreshCount.load(std::memory_order_acquire);
        if (!(motion & 1)) {
            bank->pose = livePose();
            bank->bytes += bank->pose.capacity() * sizeof(double);
        }
        return bank;
    }

    bool prepareStateReplacement(StateBank& current, unsigned ready) {
        auto next = newStateBank(current.world, current.quality, current.motion);
        next->early = current.early;
        next->earlyBytes = current.earlyBytes;
        next->earlyMemoryLimited = current.earlyMemoryLimited;
        next->earlyPrepared = true;
        next->skipped = current.skipped;
        next->buildFailed = current.buildFailed;
        next->memoryLimit -= stateBankBytes(current) - current.earlyBytes;
        const auto& axis = next->world->sc.stateAxes.front();
        unsigned remaining = ready & ~1u;
        while (remaining) {
            const int key = selectStateWeights(axis, statePosition.load(std::memory_order_relaxed), remaining).selected;
            if (!prepareStateTailKey(*next, key)) return false;
            remaining &= ~(1u << key);
        }
        if (!stateBankCurrent(*next)) return false;
        if (next->early) next->pendingEarly.store(next->early.get(), std::memory_order_relaxed);
        stateBankReplacement = std::move(next);
        pendingStateReplacement.store(stateBankReplacement.get(), std::memory_order_release);
        return true;
    }

    void publishMotionStateStatus(const World& world, uint64_t quality, uint64_t motion, bool earlyLimited) {
        const int active = motionPublished.load(std::memory_order_acquire);
        const auto* set = active >= 0 ? motionStateSets[active].get() : nullptr;
        const bool baseReady = stateBaseReady(world.serial, quality, motion);
        const bool rejected = rejectedMotionState == std::array<uint64_t, 3>{{world.serial, quality, motion}};
        const bool havePhoto = active >= 0 && motionPhotos[active].request == motion;
        if (motionSceneStatesCpuLimited(world)) {
            publishStateStatus(world, StateTailPhase::Unavailable, "motion-scene-states-cpu-limit-use-512-sample-buffer",
                               havePhoto ? 1u : 0u, motionStateBytes(), true, havePhoto ? 1 : 0);
            return;
        }
        unsigned ready = havePhoto ? 1u : 0u;
        if (set && havePhoto) {
            const auto& current = world.sc.stateAxes.front().keys;
            const auto& previous = set->world->sc.stateAxes.front().keys;
            for (size_t k = 1; k < current.size(); ++k)
                for (size_t j = 1; j < previous.size(); ++j)
                    if (current[k].index == previous[j].index && (set->ready & (1u << j))) ready |= 1u << k;
        }
        const bool anchorLimited = (set && havePhoto && (set->anchorsLimited || set->graphLimited))
            || (rejected && motionAnchorBudgetRejected);
        const bool boundedPhoto = set && havePhoto && motionPhotos[active].sampleLimit;
        const bool budgetLimited = earlyLimited || (baseReady && anchorLimited && (!boundedPhoto || world.exteriorMotionDoor()));
        // R080-F5: with the graph bank on, one code for every refused graph (limit, cycle, outside the plan) of a
        // scene with several openings; a usable graph replaces the single-anchor code; other codes stay.
        const auto graphReason = world.motionGraph && world.motionGraph->apertureTotal >= 2
            ? world.motionGraph->reason : MotionGraphReason::None;
        const bool graphRefused = graphReason == MotionGraphReason::GraphLimit || graphReason == MotionGraphReason::Cycle
            || graphReason == MotionGraphReason::RoomOutsidePlan;
        const bool topologyLimited = baseReady && (graphRefused || (world.motionDoorTopologyReason && !world.motionPoseGraph()));
        const auto phase = rejected || budgetLimited || topologyLimited ? StateTailPhase::Unavailable : baseReady ? StateTailPhase::Ready
            : havePhoto || motionReadyRequest.load(std::memory_order_acquire) != 0 ? StateTailPhase::Stale : StateTailPhase::Preparing;
        const bool firstOrderTail = boundedPhoto && motionPhotos[active].channelLimit != 0;
        const char* profileReason = firstOrderTail
            ? (anchorLimited ? "motion-ambix-first-order-short-tail-single-anchor" : "motion-ambix-first-order-short-tail")
            : ambisonicReceivers ? (anchorLimited ? "motion-ambix-short-tail-single-anchor" : "motion-ambix-short-tail")
            : (anchorLimited ? "motion-stereo-short-tail-single-anchor" : "motion-stereo-short-tail");
        const char* reason = rejected ? motionStateFailure : budgetLimited ? "state-memory-budget"
            : topologyLimited ? (graphRefused ? "motion-door-topology-graph-limit" : world.motionDoorTopologyReason)
            : phase == StateTailPhase::Stale ? "state-rebuilding" : phase == StateTailPhase::Ready && boundedPhoto ? profileReason : "";
        const int anchors = !havePhoto ? 0 : set && set->anchors ? set->anchors->layout.poseCount
            : set && set->graph ? set->graph->graph.nodeCount : 1;
        // R081-F2: a planned graph bank that is neither complete nor limited is still being built (one node per worker
        // step, motionGraphStep). Worker thread, as motionGraphStaging. The phase is not changed by it.
        int graphNodes = 0, graphNodesReady = 0;
        if (set && havePhoto && set->graphPlan && !set->graph && !set->graphLimited) {
            const auto& staging = motionGraphStaging;
            const bool staged = staging.set == set && staging.bank;
            graphNodes = staged ? staging.bank->graph.nodeCount : set->graphPlan->graph.nodeCount;
            graphNodesReady = staged ? std::clamp(staging.node, 1, graphNodes) : 1;
            if (graphNodes < 2) graphNodes = graphNodesReady = 0;
        }
        publishStateStatus(world, phase, reason, ready,
                           motionStateBytes() + (stateBankOwner ? stateBankBytes(*stateBankOwner) : 0u),
                           true, anchors, anchorLimited || topologyLimited, havePhoto ? set : nullptr,
                           havePhoto && set && set->alternate ? motionBaseBytes(motionPhotos[active]) : 0u,
                           graphNodes, graphNodesReady);
    }

    void updatePreparedStateBank(StateBank& bank, unsigned ready, unsigned all) {
        if (bank.motion & 1) {
            publishMotionStateStatus(*bank.world, bank.quality, bank.motion, bank.earlyMemoryLimited);
            return;
        }
        const auto baseBuild = refreshCount.load(std::memory_order_acquire);
        const bool changed = bank.world->pauseBake && baseBuild != bank.baseBuild;
        if (changed && !stateBankReplacement && baseBuild != stateRejectedBuild
            && stateBaseReady(bank.world->serial, bank.quality, bank.motion)) {
            if (!prepareStateReplacement(bank, ready)) stateRejectedBuild = baseBuild;
        }
        if (!stateBankCurrent(bank)) return;
        if (!stateBankReplacement && !changed) updateStateCollapse(bank);
        const bool outside = changed || (bank.world->pauseBake
            && livePoseFar(bank.pose, cfg.motionDeadbandM, cfg.motionDeadbandDeg));
        const auto now = std::chrono::steady_clock::now();
        if (outside) statePoseLastOutside = now;
        const bool updating = outside || (!cfg.manualWorker && now - statePoseLastOutside < std::chrono::milliseconds(250));
        const bool limited = bank.earlyMemoryLimited || ready != all || (changed && baseBuild == stateRejectedBuild);
        const auto phase = limited ? StateTailPhase::Unavailable : updating ? StateTailPhase::Stale : StateTailPhase::Ready;
        const char* reason = limited ? (bank.buildFailed ? "state-build-failed" : "state-memory-budget")
            : updating ? "state-rebuilding" : "";
        const size_t extra = stateBankReplacement ? stateBankBytes(*stateBankReplacement) - bank.earlyBytes : 0u;
        publishStateStatus(*bank.world, phase, reason, ready, stateBankBytes(bank) + extra, true);
    }

    void stateWorkerStep() {
        if (!stateBankOwner && !stateAxisPresent.load(std::memory_order_acquire)) return;
        // If audio retired the replacement right after its fade, the retire
        // acknowledgement observes the earlier swap acknowledgement as well.
        auto* retired = retiredStateBank.exchange(nullptr, std::memory_order_acq_rel);
        if (swappedStateBank.exchange(nullptr, std::memory_order_acq_rel)) {
            stateBankOwner = std::move(stateBankReplacement);
            stateBankOwner->memoryLimit = kStateBankMemoryBudget;
        }
        if (retired) stateBankOwner.reset();
        const bool stale = stateBankOwner && !stateBankCurrent(*stateBankOwner);
        if ((!stateBankOwner || stale) && pendingStateReplacement.exchange(nullptr, std::memory_order_acq_rel))
            stateBankReplacement.reset();
        if (stale && pendingStateBank.exchange(nullptr, std::memory_order_acq_rel)) stateBankOwner.reset();
        if (stateBankOwner && !stale) {
            auto& bank = *stateBankOwner;
            if (!reclaimDisabledEarly(bank)) return;
            const unsigned all = (1u << bank.world->sc.stateAxes.front().keys.size()) - 1;
            const unsigned ready = bank.ready.load(std::memory_order_relaxed);
            if ((ready | bank.skipped) == all) {
                updatePreparedStateBank(bank, ready, all);
                return;
            }
        }
        std::shared_ptr<World> world;
        { std::lock_guard<std::mutex> lock(worldMx); world = latest; }
        if (world->sc.stateAxes.empty()) return;
        const auto quality = qualitySerial.load(std::memory_order_acquire);
        const auto motion = motionRequest.load(std::memory_order_acquire);
        const bool fixedTail = (motion & 1) != 0;
        // A new live bundle acknowledges its authored world at construction.
        // Physics must anchor to the first host pose, including listener yaw.
        if (!fixedTail && cfg.tailThread && !cfg.manualWorker
            && streamPos.load(std::memory_order_acquire) == 0) return;
        const bool baseReady = stateBaseReady(world->serial, quality, motion);
        const bool canPrepare = fixedTail ? ackSerial.load(std::memory_order_acquire) == world->serial : baseReady;
        if (!canPrepare || (stale && stateBankOwner)) {
            if (fixedTail) publishMotionStateStatus(*world, quality, motion, false);
            else publishStateStatus(*world, stale ? StateTailPhase::Stale : StateTailPhase::Preparing,
                                    stale ? "state-rebuilding" : "", baseReady ? 1u : 0u, stateBankOwner ? stateBankBytes(*stateBankOwner) : 0);
            return;
        }
        if (!stateBankOwner) {
            stateRejectedBuild = -1;
            statePoseLastOutside = {};
            stateBankOwner = newStateBank(world, quality, motion);
            pendingStateBank.store(stateBankOwner.get(), std::memory_order_release);
        }
        auto& bank = *stateBankOwner;
        const bool cpuLimited = fixedTail && motionSceneStatesCpuLimited(*world);
        if (!bank.earlyPrepared) {
            bank.earlyPrepared = true;
            if (fixedTail) bank.memoryLimit -= std::min(bank.memoryLimit, motionStateBytes());
            try { if (!cpuLimited) prepareStateEarly(bank); }
            catch (const std::bad_alloc&) { disableStateEarly(bank); }
        }
        const auto& axis = world->sc.stateAxes.front();
        const unsigned all = (1u << axis.keys.size()) - 1;
        if (fixedTail) {
            // Early geometry follows the new world while the old photos drain.
            if (cpuLimited) bank.skipped = all & ~1u;
            bank.ready.store(cpuLimited ? 1u : all, std::memory_order_release);
            publishMotionStateStatus(*world, quality, motion, bank.earlyMemoryLimited);
            return;
        }
        unsigned ready = bank.ready.load(std::memory_order_relaxed);
        const unsigned remaining = all & ~(ready | bank.skipped);
        if (remaining) {
            publishStateStatus(*world, StateTailPhase::Preparing, "", ready, stateBankBytes(bank));
            const double x = statePosition.load(std::memory_order_relaxed);
            const int index = selectStateWeights(axis, x, remaining).selected;
            if (!prepareStateTailKey(bank, index)) {
                if (!stateBankCurrent(bank)) return;
                if (!bank.buildFailed && bank.early) { disableStateEarly(bank); return; }
                else bank.skipped |= 1u << index;
            }
            ready = bank.ready.load(std::memory_order_relaxed);
        }
        if (!stateBankCurrent(bank)) return;
        const bool done = (ready | bank.skipped) == all;
        const auto phase = !done ? StateTailPhase::Preparing
            : ready == all && !bank.earlyMemoryLimited ? StateTailPhase::Ready : StateTailPhase::Unavailable;
        const char* reason = phase != StateTailPhase::Unavailable ? "" : bank.buildFailed ? "state-build-failed" : "state-memory-budget";
        publishStateStatus(*world, phase, reason, ready, stateBankBytes(bank));
    }

    void runBakeWorker() {
        if (!stateBakePaused.load(std::memory_order_acquire)) {
            if (std::exchange(bakeWorkerPausedForStates, false)) {
                std::lock_guard<std::mutex> lock(bakeRequestMx);
                bakeRestoreTriedKey = 0;
            }
            bakeWorkerStep();
        } else if (!std::exchange(bakeWorkerPausedForStates, true)) {
            const auto action = bakeAction.load();
            stopBakeTasks();
            if (bakeRequested.load()) endBake(BakeState::Outdated, 0, action);
        }
    }

    // One pass of the shared-tail worker (every 10 ms on the worker thread, or Engine::runWorkerStep()).
    bool sharedTailHandoverWaiting = false; // coordinator only
    void sharedWorkerStep() {
        sharedTailHandoverWaiting = false;
        if (p7Enabled) p7.workerStepCalls.fetch_add(1, std::memory_order_relaxed);
        syncQuality();
        {
            std::lock_guard<std::mutex> lk(worldMx);
            const uint64_t ack = ackSerial.load();
            worlds.erase(std::remove_if(worlds.begin(), worlds.end(), [&](const std::shared_ptr<World>& w) { return w->serial <= ack && w != latest && w.get()!=audioWorld.load(std::memory_order_acquire); }), worlds.end());
        }
        if (motionWorkerStep()) return;
        for (int r = 0; r < R; ++r) if (sconv[(size_t)r]->pending.load() >= 0) { sharedTailHandoverWaiting = true; return; }
        const uint64_t jser = jumpSerial.load(std::memory_order_acquire);
        const bool jumpPending = (jser != workerJumpSeen.load(std::memory_order_relaxed));
        const auto now = std::chrono::steady_clock::now();
        if (cfg.motionMode <= 0) {  // as before E4a
            if (!jumpPending && std::chrono::duration_cast<std::chrono::milliseconds>(now - lastLegacy).count() < cfg.tailRefreshMs) return;
            if (jumpPending && jser != workerHistJumpSeen) {
                std::shared_ptr<World> wsnapLegacy;
                { std::lock_guard<std::mutex> lk(worldMx); wsnapLegacy = latest; }
                workerLstHist.reset(wsnapLegacy->serial);
                for (int s = 0; s < S; ++s) workerSrcHist[(size_t)s].reset(wsnapLegacy->serial);
                workerHistJumpSeen = jser;
            }
            try {
                sharedRebuild(false, nullptr, jumpPending ? std::function<bool()>([this, jser]{ return jumpSerial.load(std::memory_order_acquire) != jser; }) : std::function<bool()>{}, jumpPending, jser);
                if (jumpPending && jumpSerial.load(std::memory_order_acquire) == jser) workerJumpSeen.store(jser, std::memory_order_release);
                lastLegacy = std::chrono::steady_clock::now();
            }
            catch(const std::runtime_error&) {sharedBusy=false;if(!jumpPending){sLastGeom=0;for(auto& sp:srcs)sp->lastGeom=0;}}
            return;
        }
        if (lateGseenPub.load(std::memory_order_acquire) != lateGserial.load(std::memory_order_acquire)) {
            sharedTailHandoverWaiting = true;
            return; // audio has yet to take the new gains
        }
        const int ts = transState.load(std::memory_order_acquire);
        std::shared_ptr<World> wsnap;
        {std::lock_guard<std::mutex> lk(worldMx);wsnap=latest;}
        if (poseScaleReady.load(std::memory_order_acquire) != wsnap->constructionPoseScale) return;
        if (jumpPending) {
            if (p7Enabled) p7.workerJumpTriggers.fetch_add(1, std::memory_order_relaxed);
            anchorValid = false; lastEstEpoch = ~0ull; mref.recValid = false;
            if (jser != workerHistJumpSeen) {
                workerLstHist.reset(wsnap->serial);
                for (int s = 0; s < S; ++s) workerSrcHist[(size_t)s].reset(wsnap->serial);
                workerHistJumpSeen = jser;
            }
            int exp = 1;
            transState.compare_exchange_strong(exp, 0, std::memory_order_acq_rel);
            const auto t0 = std::chrono::steady_clock::now();
            try {
                if (p7Enabled) p7.workerRebuilds.fetch_add(1, std::memory_order_relaxed);
                if (sharedRebuild(false, nullptr, [this, jser] { return jumpSerial.load(std::memory_order_acquire) != jser; }, true, jser)) {
                    const double ms = 1000 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    stLastRetraceMs.store(ms); if (ms > stMaxRetraceMs.load()) stMaxRetraceMs.store(ms);
                }
                if (p7Enabled) p7.workerRebuildNs.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
                if (jumpSerial.load(std::memory_order_acquire) == jser) {
                    workerJumpSeen.store(jser, std::memory_order_release);
                    anchor = workerResolvedPose(*wsnap); rawAnchor = livePose(); anchorStream = streamPos.load(std::memory_order_acquire);
                    anchorWall = std::chrono::steady_clock::now(); anchorValid = true;
                    lastLegacy = anchorWall;
                }
            } catch (const std::runtime_error&) {
                sharedBusy = false; ++stCancelled;
                if (p7Enabled) {
                    p7.workerRebuildsCancelled.fetch_add(1, std::memory_order_relaxed);
                    p7.workerRebuildNs.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
                }
            }
            return;
        }
        // geometry, materials, quality, decay, directivity: the immediate re-trace and short swap, as before
        bool legacy = wsnap->serial != sLastGeom || workerQuality != sLastQuality;
        for (int s = 0; s < S; ++s) legacy |= std::min(std::max(workerPattern(s), 0.0), 1.0) != srcs[(size_t)s]->lastPattern;
        if (legacy) {
            if (ts == 1 || ts == 2) { sharedTailHandoverWaiting = true; return; } // finish the audio crossfade
            if (std::chrono::duration_cast<std::chrono::milliseconds>(now - lastLegacy).count() < cfg.tailRefreshMs) return;
            if (p7Enabled) p7.workerLegacyTriggers.fetch_add(1, std::memory_order_relaxed);
            const auto t0 = std::chrono::steady_clock::now();
            try {
                if (p7Enabled) p7.workerRebuilds.fetch_add(1, std::memory_order_relaxed);
                if (sharedRebuild(false, nullptr, [this, jser]{ return jumpSerial.load(std::memory_order_acquire) != jser; })) lastLegacy = std::chrono::steady_clock::now();
                if (p7Enabled) p7.workerRebuildNs.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
            }
            catch(const std::runtime_error&) {
                sharedBusy=false;sLastGeom=0;for(auto& sp:srcs)sp->lastGeom=0;
                if (p7Enabled) {
                    p7.workerRebuildsCancelled.fetch_add(1, std::memory_order_relaxed);
                    p7.workerRebuildNs.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
                }
            }
            return;
        }
        const double dm = cfg.motionDeadbandM, dd = cfg.motionDeadbandDeg;
        const std::vector<double> rawP = livePose();
        const std::vector<double> P = workerResolvedPose(*wsnap), ref = refPose();
        const uint64_t pos = streamPos.load(std::memory_order_acquire);
        if (!anchorValid || posesFar(P, anchor, dm, dd)) { anchor = P; rawAnchor = rawP; anchorStream = pos; anchorWall = now; anchorValid = true; }
        else rawAnchor = rawP;
        if (!posesFar(P, ref, dm, dd) && !sharedLengthCheck) {  // at the reference (or back at it): its exact gains
            if (!pubIsRef && publishMotion(mref.G, false)) { prevPub = mref.G; pubIsRef = true; }
            return;
        }
        const bool settled = (double)(pos - anchorStream) >= cfg.motionSettleSec * sr
            || (!cfg.manualWorker && std::chrono::duration<double>(now - anchorWall).count() >= cfg.motionSettleSec);
        if (settled) {
            if (ts != 0) { sharedTailHandoverWaiting = true; return; } // finish the audio transition
            if (p7Enabled) p7.workerSettleTriggers.fetch_add(1, std::memory_order_relaxed);
            const auto t0 = std::chrono::steady_clock::now();
            const std::vector<double> ra = rawAnchor.empty() ? rawP : rawAnchor;
            try {
                if (p7Enabled) p7.workerRebuilds.fetch_add(1, std::memory_order_relaxed);
                if (sharedRebuild(false, &ra, [this, ra, dm, dd, jser] { return livePoseFar(ra,dm,dd) || jumpSerial.load(std::memory_order_acquire) != jser; })) {
                    const double ms = 1000 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    stLastRetraceMs.store(ms); if (ms > stMaxRetraceMs.load()) stMaxRetraceMs.store(ms);
                }
                if (p7Enabled) p7.workerRebuildNs.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
            } catch (const std::runtime_error&) {
                sharedBusy = false; ++stCancelled;
                if (p7Enabled) {
                    p7.workerRebuildsCancelled.fetch_add(1, std::memory_order_relaxed);
                    p7.workerRebuildNs.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
                }
            }
            return;
        }
        if (cfg.motionMode < 2) return;
        if (lastEstEpoch == mref.epoch && !posesFar(P, lastEstPose, 0.001, 0.1)) return;  // nothing new
        const bool due = cfg.manualWorker ? (double)(pos - lastEstStream) >= cfg.motionIntervalMs * 1e-3 * sr
                                          : std::chrono::duration<double>(now - lastEstWall).count() >= cfg.motionIntervalMs * 1e-3;
        if (!due && lastEstEpoch == mref.epoch) return;
        const auto est0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        try {
            motionEstimate(P, *wsnap);
            // the interval counts from the end of an estimate: the worker rests at least motionIntervalMs between two
            lastEstPose = P; lastEstEpoch = mref.epoch; lastEstStream = pos; lastEstWall = std::chrono::steady_clock::now();
            if (p7Enabled) {
                p7.workerMotionEsts.fetch_add(1, std::memory_order_relaxed);
                p7.workerMotionEstNs.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - est0).count(), std::memory_order_relaxed);
            }
        } catch (const std::runtime_error&) {}
    }

    void workerLoopShared() {
        while (running) {
            if ((motionRequest.load(std::memory_order_relaxed) & 1) ||
                jumpSerial.load(std::memory_order_acquire) == workerJumpSeen.load(std::memory_order_relaxed))
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            sharedWorkerStep();
            if (p7Enabled) {
                const auto t0 = std::chrono::steady_clock::now();
                runBakeWorker();
                p7.workerBakeStepNs.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(), std::memory_order_relaxed);
            } else {
                runBakeWorker();
            }
            stateWorkerStep();
        }
    }

    void workerLoop() {
        while (running) {
            if ((motionRequest.load(std::memory_order_relaxed) & 1) ||
                jumpSerial.load(std::memory_order_acquire) == workerJumpSeen.load(std::memory_order_relaxed))
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            perSourceWorkerStep();
            runBakeWorker();
            stateWorkerStep();
        }
    }

    // One pass of the per-source late-field worker. E4a (motionMode >= 1): a move of the listener or a source re-traces
    // nothing while it goes on (the tail keeps its level); once every pose has settled each source whose pose changed
    // beyond the dead-band is re-traced once and crossfaded in over motionFadeSec. Geometry, quality, decay and
    // directivity changes re-trace at once with the short swap, as before.
    std::vector<std::chrono::steady_clock::time_point> psLast;
    std::vector<uint64_t> psLastStream;  // manualWorker: the refresh interval in stream time (deterministic tests)
    std::vector<bool> psLengthCheck;
    int psRR = 0;
    static bool tailHandoverWaiting(const TailConv& tail) {
        const int pending = tail.pending.load(std::memory_order_acquire);
        return pending >= 0 && pending != tail.publishedHandover.load(std::memory_order_acquire);
    }
    void perSourceWorkerStep() {
        if (psLast.empty()) { psLast.assign((size_t)S, std::chrono::steady_clock::now()); psLastStream.assign((size_t)S, streamPos.load()); }
        if (psLengthCheck.empty()) psLengthCheck.assign((size_t)S, false);
        syncQuality();
        {   // free geometry snapshots the audio thread has moved past
            std::lock_guard<std::mutex> lk(worldMx);
            const uint64_t ack = ackSerial.load();
            worlds.erase(std::remove_if(worlds.begin(), worlds.end(), [&](const std::shared_ptr<World>& w) { return w->serial <= ack && w != latest && w.get()!=audioWorld.load(std::memory_order_acquire); }), worlds.end());
        }
        if (motionWorkerStep()) return;
        const uint64_t jser = jumpSerial.load(std::memory_order_acquire);
        const bool jumpPending = (jser != workerJumpSeen.load(std::memory_order_relaxed));
        if (jumpPending) anchorValid = false;
        std::shared_ptr<World> wsnap0;
        if (cfg.motionMode > 0 || jumpPending) {
            std::lock_guard<std::mutex> lk(worldMx);
            wsnap0 = latest;
        }
        if (jumpPending && jser != workerHistJumpSeen) {
            workerLstHist.reset(wsnap0->serial);
            for (int s = 0; s < S; ++s) workerSrcHist[(size_t)s].reset(wsnap0->serial);
            workerHistJumpSeen = jser;
        }
        const double dm = cfg.motionDeadbandM, dd = cfg.motionDeadbandDeg;
        bool settled = true;
        std::vector<double> anchorNow, rawAnchorNow;
        if (cfg.motionMode > 0) {
            const auto nowA = std::chrono::steady_clock::now();
            const std::vector<double> rawP = livePose();
            const std::vector<double> P = workerResolvedPose(*wsnap0);
            const uint64_t pos = streamPos.load(std::memory_order_acquire);
            if (!anchorValid || posesFar(P, anchor, dm, dd)) { anchor = P; rawAnchor = rawP; anchorStream = pos; anchorWall = nowA; anchorValid = true; }
            else rawAnchor = rawP;
            settled = (double)(pos - anchorStream) >= cfg.motionSettleSec * sr
                || (!cfg.manualWorker && std::chrono::duration<double>(nowA - anchorWall).count() >= cfg.motionSettleSec);
            anchorNow = anchor;
            rawAnchorNow = rawAnchor.empty() ? rawP : rawAnchor;
        }
        bool jumpDeferred = false;
        for (int k = 0; k < S && running; ++k) {
            int s = (psRR + k) % S;
            Src& sp = *srcs[s];
            if (tailHandoverWaiting(sp.tail)) {
                jumpDeferred = true; continue;
            }
            auto now = std::chrono::steady_clock::now();
            if (!jumpPending && (cfg.manualWorker ? (double)(streamPos.load() - psLastStream[(size_t)s]) < cfg.tailRefreshMs * 1e-3 * sr
                                                  : std::chrono::duration_cast<std::chrono::milliseconds>(now - psLast[s]).count() < cfg.tailRefreshMs)) continue;
            std::shared_ptr<World> wsnap;
            {std::lock_guard<std::mutex> lk(worldMx);wsnap=latest;}
            // Size geometry may arrive before the next host block. Wait for
            // the audio thread to publish ALL matching source/listener poses.
            if(poseScaleReady.load(std::memory_order_acquire)!=wsnap->constructionPoseScale) {
                jumpDeferred = true; continue;
            }
            const auto taskPose=livePose();
            double rawPose[4], rawLst[4], pose[4], lst[4];
            for (int i = 0; i < 4; ++i) { rawPose[i] = params[s * 4 + i].load(); rawLst[i] = params[S * 4 + i].load(); }
            resolvePose4(wsnap->geo, wsnap->serial, workerSrcHist[(size_t)s], rawPose, pose);
            resolvePose4(wsnap->geo, wsnap->serial, workerLstHist, rawLst, lst);
            double dp = std::hypot(std::hypot(pose[0] - sp.lastPose[0], pose[1] - sp.lastPose[1]), pose[2] - sp.lastPose[2]);
            double dl = std::hypot(std::hypot(lst[0] - sp.lastLst[0], lst[1] - sp.lastLst[1]), lst[2] - sp.lastLst[2]);
            const uint64_t gser = geomSerial.load();
            const double pat = std::min(std::max(workerPattern(s), 0.0), 1.0);
            const bool other = jumpPending || gser != sp.lastGeom || pat != sp.lastPattern || sp.lastQuality != workerQuality;
            const bool durationChanged=sourcePhysicalSeconds[s]!=wsnap->sc.length;
            bool moved = false, longFade = false, poseMoved = false;
            if (jumpPending) {
                poseMoved = dp > 0.001 || dl > 0.001 || std::fabs(std::remainder(pose[3] - sp.lastPose[3], 360.0)) > 0.1
                    || std::fabs(std::remainder(lst[3] - sp.lastLst[3], 360.0)) > 0.1;
                moved = poseMoved || durationChanged || gser != sp.lastGeom || pat != sp.lastPattern || sp.lastQuality != workerQuality;
            } else if (cfg.motionMode <= 0) {
                moved = dp > 0.05 || dl > 0.05 || std::fabs(pose[3] - sp.lastPose[3]) > 2 || std::fabs(lst[3] - sp.lastLst[3]) > 2 || other;
            } else {
                poseMoved = dp > dm || dl > dm || std::fabs(std::remainder(pose[3] - sp.lastPose[3], 360.0)) > dd
                    || std::fabs(std::remainder(lst[3] - sp.lastLst[3], 360.0)) > dd;
                if (other) moved = true;
                else if ((poseMoved || durationChanged || psLengthCheck[(size_t)s]) && settled) moved = longFade = true;
            }
            if ((sp.tail.publishedHandover.load(std::memory_order_acquire) >= 0 || sp.tail.cleanSynced.load(std::memory_order_acquire) < sp.tail.P) && !other) continue;
            if (!moved) continue;
            if (p7Enabled) {
                auto& trigger = longFade ? p7.workerSettleTriggers :
                    jumpPending ? p7.workerJumpTriggers : p7.workerLegacyTriggers;
                trigger.fetch_add(1, std::memory_order_relaxed);
            }
            Transducer st = currentSource(s);
            st.pattern = pat;
            st.pos = {pose[0], pose[1], pose[2]};
            st.azimuthDeg = pose[3];
            std::vector<Transducer> rc;
            resolvedReceivers(wsnap->geo, lst, rc, longFade);
            std::vector<std::array<double, 4>> effSrcs((size_t)S);
            if (longFade || jumpPending) {
                for (int s2 = 0; s2 < S; ++s2) {
                    if (s2 == s) { for (int i = 0; i < 4; ++i) effSrcs[(size_t)s2][(size_t)i] = pose[i]; }
                    else {
                        double rp2[4], ep2[4];
                        for (int i = 0; i < 4; ++i) rp2[i] = params[s2 * 4 + i].load();
                        resolvePose4(wsnap->geo, wsnap->serial, workerSrcHist[(size_t)s2], rp2, ep2);
                        for (int i = 0; i < 4; ++i) effSrcs[(size_t)s2][(size_t)i] = ep2[i];
                    }
                }
            }
            int cur = sp.tail.curAtomic.load();
            const int active=sp.tail.publishedHandover.load(std::memory_order_acquire);
            int w=0;while(w==cur||w==active)++w;
            sp.tail.workerBusy.store(true,std::memory_order_release);
            const auto t0 = std::chrono::steady_clock::now();
            Scene settledScene=wsnap->sc;
            bool cacheHit = false;
            try {
                if(longFade) {
                    bakePreempt.fetch_add(1);if(bakeRequested.load())bakeWaitReason=7;
                    settledScene.length=settledTailLength(*wsnap,lst,rc,[&]{return !running||geomSerial.load()!=wsnap->serial||qualitySerial.load()!=workerQuality||livePoseFar(rawAnchorNow,dm,dd)||jumpSerial.load(std::memory_order_acquire)!=workerJumpSeen.load(std::memory_order_relaxed)||(cfg.cancelled&&cfg.cancelled());}, &effSrcs);
                    if (!poseMoved && !durationChanged && settledScene.length == wsnap->sc.length) {
                        psLengthCheck[(size_t)s] = false;
                        sp.tail.workerBusy.store(false, std::memory_order_release);
                        psLast[s] = std::chrono::steady_clock::now();
                        psLastStream[(size_t)s] = streamPos.load();
                        psRR = (s + 1) % S;
                        break;
                    }
                    buildTail(s, settledScene, st, rc, w, wsnap->serial, [this, rawAnchorNow, dm, dd, jser] { return livePoseFar(rawAnchorNow,dm,dd) || jumpSerial.load(std::memory_order_acquire) != jser; }, true);
                    psLengthCheck[(size_t)s] = false;
                } else if (jumpPending) {
                    settledScene.length = jumpTailLength(*wsnap, lst, rc, cacheHit, &effSrcs);
                    buildTail(s, settledScene, st, rc, w, wsnap->serial, [this, jser] { return jumpSerial.load(std::memory_order_acquire) != jser; }, false, false);
                    psLengthCheck[(size_t)s] = !cacheHit;
                } else {
                    const bool psTraceDirty = durationChanged || gser != sp.lastGeom || pat != sp.lastPattern || sp.lastTraceQuality != workerTraceQuality
                        || dp > (cfg.motionMode <= 0 ? 0.05 : dm) || dl > (cfg.motionMode <= 0 ? 0.05 : dm)
                        || std::fabs(std::remainder(pose[3] - sp.lastPose[3], 360.0)) > (cfg.motionMode <= 0 ? 2.0 : dd)
                        || std::fabs(std::remainder(lst[3] - sp.lastLst[3], 360.0)) > (cfg.motionMode <= 0 ? 2.0 : dd);
                    const bool psDecayOnly = !psTraceDirty && !srcHist[s].h.empty() && (sp.lastQuality != workerQuality);
                    buildTail(s, wsnap->sc, st, rc, w, wsnap->serial, {}, cfg.motionMode <= 0, psDecayOnly);
                }
            }
            catch(const std::runtime_error&) {
                sp.tail.workerBusy=false;if(longFade||jumpPending)++stCancelled;else sp.lastGeom=0;if(jumpPending){jumpDeferred=true;break;}continue;
            }
            sp.tail.longReq = 0;
            sp.tail.slot[w].isJump = jumpPending;
            if(longFade){std::fill(sp.tail.freshRe.begin(),sp.tail.freshRe.end(),0.f);std::fill(sp.tail.freshIm.begin(),sp.tail.freshIm.end(),0.f);std::fill(sp.tail.freshPrev.begin(),sp.tail.freshPrev.end(),0.f);std::fill(sp.tail.freshIn.begin(),sp.tail.freshIn.end(),0.f);std::fill(sp.tail.freshNz.begin(),sp.tail.freshNz.end(),uint8_t(0));}
            if(longFade)handoverCorrelation(sp.tail,sp.tail.slot[cur],sp.tail.slot[w]);
            if (longFade) {  // correlation of the old and the new IR (white input) for the first block of the crossfade
                const Slot& a = sp.tail.slot[cur]; const Slot& x = sp.tail.slot[w];
                double ax = 0, aa = 0, xx = 0;
                const int bins = sp.tail.bins;
                for (int r = 0; r < R; ++r)
                    for (int k2 = 0; k2 < std::max(a.partitions, x.partitions); ++k2)
                        for (int b = 0; b <= B; ++b) {
                            const double wgt = (b == 0 || b == B) ? 1.0 : 2.0;
                            const bool ha = k2 < a.partitions, hx = k2 < x.partitions;
                            const size_t oa = ((size_t)r * a.partitions + k2) * bins + b, ox = ((size_t)r * x.partitions + k2) * bins + b;
                            if (ha) aa += wgt * ((double)a.re[oa] * a.re[oa] + (double)a.im[oa] * a.im[oa]);
                            if (hx) xx += wgt * ((double)x.re[ox] * x.re[ox] + (double)x.im[ox] * x.im[ox]);
                            if (ha && hx) ax += wgt * ((double)a.re[oa] * x.re[ox] + (double)a.im[oa] * x.im[ox]);
                        }
                sp.tail.rhoReq = (aa > 0 && xx > 0) ? (float)std::min(1.0, std::max(0.0, ax / std::sqrt(aa * xx))) : 0.f;
                sp.tail.longReq = std::max(1, (int)std::lround(cfg.motionFadeSec * sr / B));

            }
            // A jump or settle builds for a specific pose. Legacy refreshes
            // in motion mode may complete while the listener keeps moving.
            const bool poseSensitive = jumpPending || longFade || cfg.motionMode <= 0;
            if(!running||geomSerial.load()!=wsnap->serial||traceQualitySerial.load(std::memory_order_acquire)!=workerTraceQuality||jumpSerial.load()!=jser||(poseSensitive&&livePoseFar(taskPose,dm,dd))){
                sp.tail.workerBusy=false;sp.lastGeom=0;++stCancelled;
                if(jumpPending){jumpDeferred=true;break;}continue;
            }
            if (longFade || jumpPending) {
                publishTailLength(wsnap,settledScene.length);
                const double ms = 1000 * std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                stLastRetraceMs.store(ms); if (ms > stMaxRetraceMs.load()) stMaxRetraceMs.store(ms);
            }
            sp.lastPattern = pat;
            for (int i = 0; i < 4; ++i) sp.lastPose[i] = pose[i];
            for (int i = 0; i < 4; ++i) sp.lastLst[i] = lst[i];
            sp.lastGeom = wsnap->serial;
            psLast[s] = std::chrono::steady_clock::now();
            psLastStream[(size_t)s] = streamPos.load();
            if(longFade)for(int i=0;i<4;++i)stRefLst[(size_t)i].store(lst[i]);
            sp.tail.pending.store(w);
            sp.tail.workerBusy.store(false,std::memory_order_release);
            if (!jumpPending) { psRR = (s + 1) % S; break; }
            if (jumpSerial.load(std::memory_order_acquire) != jser) { jumpDeferred = true; break; }
        }
        if (jumpPending && !jumpDeferred && jumpSerial.load(std::memory_order_acquire) == jser) {
            std::shared_ptr<World> wsnapEnd;
            { std::lock_guard<std::mutex> lk(worldMx); wsnapEnd = latest; }
            workerJumpSeen.store(jser, std::memory_order_release);
            anchor = workerResolvedPose(*wsnapEnd); rawAnchor = livePose(); anchorStream = streamPos.load(std::memory_order_acquire);
            anchorWall = std::chrono::steady_clock::now(); anchorValid = true;
        }
    }
    // ---- Echo portals (0.6 P1) ----
    // A portal is not part of the traced world. It is a small DSP network per (portal, active group), fed from the
    // per-source band rings (the same history the early taps read) and rendered into the early-reflection bus after the
    // velvet diffuser: 200 Hz high-pass, damping low-pass, 4 Schroeder all-passes and a feedback loop (modulated, soft
    // ceiling) inside, multi-tap read-out spread over the aperture, two aperture edges spatialised to every receiver.
    // State (zeroed) is allocated off the audio thread when a new portal id appears and is kept by id across edits;
    // without portals nothing is allocated and process() does not touch the output.
    // 0.6.1 FX portal (R061-D4): the portal is a chain of modules between the sources and the aperture. Two paths:
    //   Echo path   = the 0.6.0 network above (sources -> loop -> taps), run while Echo is on;
    //   bypass path = geometry only, run while Echo is off: sources -> physical travel (source -> portal -> receiver, 3D,
    //                 whatever the Echo delay mode) -> one arrival from the aperture centre (the two edges collapse).
    // The Dispersion cascade (src/dispersion.hpp) sits on the Echo path before the loop (order dispersion -> echo), in the
    // loop after the diffuser (Build-up: every repeat chirps once more, the R061-D1 placement) or after the taps on both
    // edge signals (order echo -> dispersion); on the bypass path it filters the single arrival. Echo on / off crossfades the
    // two paths (30 ms; the path that starts ramps its input from zeroed state, the one that stops fades its output and is
    // cleared once silent). A cascade change crossfades two coefficient banks (30 ms warm-up + 30 ms); a change of its
    // place fades it out where it is, moves it and fades it in. All of this state lives in a PortalFx, allocated off the
    // audio thread only for a portal that ever had Echo off or Dispersion on: a plain Echo portal keeps exactly the 0.6.0
    // memory and arithmetic.
    static constexpr int kPortalAp = 4;
    static constexpr int kPortalTaps = 8;
    struct PortalSlot {
        struct Group {
            std::vector<float> line, ap, outL, outR;
            std::vector<float> feedG0, feedG1;   // [S*8] band gains at the start / end of the period
            std::vector<double> feedD0, feedD1;  // [S] read delay into the source ring, samples
            double d00 = 1, d01 = 1;             // first-tap read delay into `line`, samples
            double loop0 = 1, loop1 = 1;         // feedback read delay, samples
            float hpX = 0.f, hpY = 0.f, lpY = 0.f;
        };
        std::vector<Group> grp;
        size_t lineMask = 0, outMask = 0, apMask = 0;
        int apLen[kPortalAp] = {};
        double apTotal = 0;
        std::vector<float> outG0, outG1;     // [R*2] receiver gain per aperture edge
        std::vector<double> outD0, outD1;    // [R*2] residual delay per aperture edge, samples
        std::vector<double> outDist;         // [R*2] scratch: edge distance, metres
        float tapOff0[kPortalTaps] = {}, tapOff1[kPortalTaps] = {};
        float tapW0[2][kPortalTaps] = {}, tapW1[2][kPortalTaps] = {};
        int taps = 1;
        float fb0 = 0.f, fb1 = 0.f, fade0 = 0.f, fade1 = 0.f, mod0 = 0.f, mod1 = 0.f;
        float hpA = 0.f, lpA = 1.f, apG = 0.f;
        double levelDeltaDb = 0.0;
        bool init = false, active = false;
    };
    enum : int { kFxPre = 0, kFxLoop = 1, kFxPost = 2 };
    struct PortalFx {
        struct Chain {  // one dispersion cascade: [group][channel 0..1][bank 0..1] x kDispStateStride
            DispersionDesign bank[2];
            std::vector<double> st;
            int cur = 0, pos = kFxPre;
            bool fading = false;
            // transition phase at the start / end of the period: 0..1 the new bank runs silently (its zero state settles
            // on the signal, no onset click), 1..2 a smoothstep crossfade old -> new; 30 ms each (a transparent target
            // skips the warm-up)
            float xf0 = 0.f, xf1 = 0.f;
            float warmStep = 1.f;  // per-period advance of the warm-up phase: 30 ms + 1.2 x the new bank's peak group delay (<= 0.3 s)
            uint64_t samples[3] = {};  // diagnostics: samples processed per position
            bool on() const { return fading || bank[cur].n > 0; }
        };
        struct Path { float in0 = 1.f, in1 = 1.f, out0 = 1.f, out1 = 1.f; bool live = false; };
        struct Byp {
            std::vector<float> line;
            std::vector<double> feedD0, feedD1;  // [S] read delay into the source ring, samples (always physical travel)
            double d00 = 1, d01 = 1;             // read delay of the single arrival into `line`, samples
        };
        Chain echoD, bypD;
        Path echo, byp;
        std::vector<Byp> grp;
        // bypass output geometry, its own (the Echo path keeps the aperture edges while it fades): per receiver the gain and
        // the relative delay of the single arrival from the aperture centre
        std::vector<float> bG0, bG1;
        std::vector<double> bD0, bD1, bDist;
        size_t lineMask = 0;
        bool init = false, bypStarted = false;
    };
    static constexpr size_t kFxChainGroupStride = 4 * (size_t)kDispStateStride;  // 2 channels x 2 banks
    struct PortalRun {
        Portal p; std::shared_ptr<PortalSlot> slot; double modRate = 0.3, modPhase = 0.0;
        std::shared_ptr<PortalFx> fx;  // null for a portal that always was a plain Echo
        DispersionDesign design;       // target cascade (n = 0: Dispersion off or Length 0)
    };
    struct PortalSet {
        uint64_t serial = 0;
        std::vector<PortalRun> runs;
        mutable std::vector<float> mix, feed, feedB;  // audio scratch: [groupRows*ctrl] portal sum per row, [ctrl] feed of one group (Echo / bypass)
    };
    std::mutex portalMx;  // control threads only; never acquired by process()
    std::vector<std::shared_ptr<const PortalSet>> portalSets;
    std::shared_ptr<const PortalSet> portalLatest;
    uint64_t portalSerialCounter = 0;
    std::atomic<const PortalSet*> portalPending{nullptr};
    std::atomic<uint64_t> portalAck{0};
    std::atomic<double> portalTailSec{0.0};
    uint64_t dispDesignCounter = 0;  // control threads (under portalMx)
    const PortalSet* portalCur = nullptr;  // audio thread
    bool portalLevelResetPending = false;
    bool directivityResetPending = false;
    bool portalsActive = false;            // audio thread: some portal renders in the current period

    static double portalTapOffsetSec(int k, double spread) {
        if (k <= 0) return 0.0;
        const double golden = 0.7548776662466927 * k;
        return k * (0.008 + 0.010 * spread) + 0.004 * (golden - std::floor(golden));
    }
    static float portalRead(const float* buf, size_t mask, double pos) {  // linear read at an absolute (fractional) sample index
        const double fl = std::floor(pos);
        const int64_t i0 = (int64_t)fl;
        const float fr = (float)(pos - fl);
        const float a = buf[(size_t)i0 & mask], b = buf[(size_t)(i0 + 1) & mask];
        return a + fr * (b - a);
    }
    PortalSlot::Group makePortalGroup(const PortalSlot& sl) const {
        PortalSlot::Group g;
        g.line.assign(sl.lineMask + 1, 0.f);
        g.ap.assign((sl.apMask + 1) * kPortalAp, 0.f);
        g.outL.assign(sl.outMask + 1, 0.f);
        g.outR.assign(sl.outMask + 1, 0.f);
        g.feedG0.assign((size_t)S * 8, 0.f); g.feedG1 = g.feedG0;
        g.feedD0.assign((size_t)S, 1.0); g.feedD1 = g.feedD0;
        return g;
    }
    PortalFx::Byp makePortalFxGroup(const PortalFx& fx) const {
        PortalFx::Byp g;
        g.line.assign(fx.lineMask + 1, 0.f);
        g.feedD0.assign((size_t)S, 1.0); g.feedD1 = g.feedD0;
        return g;
    }
    std::shared_ptr<PortalSlot> makePortalSlot() const {
        auto sl = std::make_shared<PortalSlot>();
        const int ctrl = cfg.ctrlInterval;
        const size_t lineLen = nextPow2((size_t)std::ceil(4.0 * sr) + (size_t)ctrl * 4);  // 1.5 s depth + long travel + taps
        const size_t outLen = nextPow2((size_t)std::ceil(0.25 * sr) + (size_t)ctrl * 2 + 16);
        static constexpr double kApMs[kPortalAp] = {1.9, 3.1, 4.7, 7.3};
        int apMax = 1;
        for (int k = 0; k < kPortalAp; ++k) {
            sl->apLen[k] = std::max(1, (int)std::lround(kApMs[k] * 1e-3 * sr));
            apMax = std::max(apMax, sl->apLen[k]);
            sl->apTotal += sl->apLen[k];
        }
        const size_t apSize = nextPow2((size_t)apMax + 2);
        sl->lineMask = lineLen - 1; sl->outMask = outLen - 1; sl->apMask = apSize - 1;
        sl->grp.reserve((size_t)EngineConfig::maxGroups);
        sl->grp.resize(groupIds.size());
        for (auto& g : sl->grp) g = makePortalGroup(*sl);
        sl->outG0.assign((size_t)R * 2, 0.f); sl->outG1 = sl->outG0;
        sl->outD0.assign((size_t)R * 2, 0.0); sl->outD1 = sl->outD0;
        sl->outDist.assign((size_t)R * 2, 0.0);
        return sl;
    }
    std::shared_ptr<PortalFx> makePortalFx() const {
        auto fx = std::make_shared<PortalFx>();
        const int ctrl = cfg.ctrlInterval;
        const size_t lineLen = nextPow2((size_t)std::ceil(4.0 * sr) + (size_t)ctrl * 4);
        fx->lineMask = lineLen - 1;
        fx->grp.reserve((size_t)EngineConfig::maxGroups);
        fx->grp.resize(groupIds.size());
        for (auto& g : fx->grp) g = makePortalFxGroup(*fx);
        fx->bG0.assign((size_t)R, 0.f); fx->bG1 = fx->bG0;
        fx->bD0.assign((size_t)R, 0.0); fx->bD1 = fx->bD0; fx->bDist = fx->bD0;
        fx->echoD.st.assign(groupIds.size() * kFxChainGroupStride, 0.0);
        fx->bypD.st.assign(groupIds.size() * kFxChainGroupStride, 0.0);
        return fx;
    }
    // Where the Echo-path cascade runs for these parameters.
    static int portalFxPos(const Portal& p) {
        if (p.disp.buildUp) return kFxLoop;
        return portalModuleIndex(p.order, PortalModule::Dispersion) < portalModuleIndex(p.order, PortalModule::Echo) ? kFxPre : kFxPost;
    }
    // Deterministic length of the audible output of one enabled portal (first arrival + taps + 60 dB of feedback + travel).
    double portalTailEstimate(const Portal& p, double speed, Vec3 lis, double chirp = 0.0) const {
        double maxS = 0.0;
        for (int s = 0; s < S; ++s) {
            const Vec3 sp{params[s * 4 + 0].load(), params[s * 4 + 1].load(), params[s * 4 + 2].load()};
            maxS = std::max(maxS, norm(sp - p.pos));
        }
        const double dl = norm(lis - p.pos), delay = p.echo.delayMs * 1e-3;
        if (!p.echo.enabled) return (maxS + dl) / speed + chirp + 0.1 + p.widthM / speed;  // one (dispersed) arrival
        const bool timeMode = p.echo.delayMode == EchoDelayMode::Time;
        double first = timeMode ? std::max(0.02, delay) : (maxS + dl) / speed + delay;
        double loop = timeMode ? std::max(0.02, delay) : std::max(0.02, delay + 2.0 * dl / speed);
        if (chirp > 0.0) {  // the last edge arrives one chirp later; with Build-up once more per pass
            first += chirp;
            if (p.disp.buildUp) loop += chirp;
        }
        const double fb = p.echo.feedback;
        const double decay = fb > 1e-4 ? loop * 3.0 / -std::log10(fb) : 0.0;
        return first + portalTapOffsetSec(p.echo.taps - 1, p.echo.spread) + decay + 0.1 + p.widthM / speed;
    }
    void setPortalsImpl(std::vector<Portal> list) {
        sanitizePortals(list);
        double speed;
        { std::lock_guard<std::mutex> lk(worldMx); speed = latest ? latest->c : speedOfSound(sc.tempC); }
        const Vec3 lis{params[S * 4 + 0].load(), params[S * 4 + 1].load(), params[S * 4 + 2].load()};
        std::lock_guard<std::mutex> lk(portalMx);
        auto ns = std::make_shared<PortalSet>();
        ns->serial = ++portalSerialCounter;
        double tail = 0.0;
        for (const Portal& p : list) {
            PortalRun run;
            run.p = p;
            const PortalRun* prev = nullptr;
            if (portalLatest)  // same id keeps its DSP state; a portal switched back on starts from silence
                for (const auto& old : portalLatest->runs)
                    if (old.p.id == p.id && (old.p.enabled || !p.enabled)) { prev = &old; run.slot = old.slot; run.fx = old.fx; break; }
            if (!run.slot) run.slot = makePortalSlot();
            if (p.disp.enabled) {
                const DispersionParams& d = p.disp;
                auto same = [&](const DispersionParams& o) {
                    return o.enabled && o.lengthMs == d.lengthMs && o.centreHz == d.centreHz && o.widthOct == d.widthOct && o.direction == d.direction;
                };
                if (prev && same(prev->p.disp)) run.design = prev->design;
                else {
                    run.design = designDispersion(d.lengthMs, d.centreHz, d.widthOct, d.direction == DispersionDirection::Up, sr);
                    if (run.design.n > 0) run.design.id = ++dispDesignCounter;
                }
            }
            // zeroed state for a portal that leaves plain Echo: a live switch fades the new path / cascade in
            if (!run.fx && (!p.echo.enabled || p.disp.enabled)) run.fx = makePortalFx();
            const uint32_t h = (uint32_t)p.id * 2654435761u;
            run.modRate = 0.21 + 0.17 * (double)((h >> 8) & 1023u) / 1023.0;  // Hz
            run.modPhase = (double)((h >> 20) & 4095u) / 4096.0;
            if (p.enabled) tail = std::max(tail, portalTailEstimate(p, speed, lis, run.design.chirpSec));
            ns->runs.push_back(std::move(run));
        }
        if (!ns->runs.empty()) {
            ns->mix.assign((size_t)groupRows * cfg.ctrlInterval, 0.f);
            ns->feed.assign((size_t)cfg.ctrlInterval, 0.f);
            ns->feedB.assign((size_t)cfg.ctrlInterval, 0.f);
        }
        portalTailSec.store(std::min(8.0, tail));
        const uint64_t ack = portalAck.load(std::memory_order_acquire);
        portalSets.erase(std::remove_if(portalSets.begin(), portalSets.end(), [&](const std::shared_ptr<const PortalSet>& set) {
            return set->serial < ack && set != portalLatest; }), portalSets.end());
        portalSets.push_back(ns);
        portalLatest = ns;
        portalPending.store(ns.get(), std::memory_order_release);
    }
    // Start of a control period (audio thread): accept a new set, glide every parameter from the last period's end value
    // to this period's target (delays slew-limited), so the output does not depend on the host block size.
    bool portalLevelAvailable(int id) const noexcept {
        if (!portalCur) return false;
        for (const auto& run : portalCur->runs)
            if (run.p.enabled && (id == 0 || run.p.id == id)) return true;
        return false;
    }

    bool portalFxProbe(int id, PortalFxProbe& o) const noexcept {
        o = PortalFxProbe{};
        if (!portalCur) return false;
        for (const auto& run : portalCur->runs) {
            if (run.p.id != id) continue;
            if (const PortalFx* fx = run.fx.get()) {
                o.fx = true;
                o.echoLive = fx->echo.live; o.bypassLive = fx->byp.live;
                o.echoChainPos = fx->echoD.pos;
                o.echoChainSections = fx->echoD.bank[fx->echoD.cur].n; o.bypassChainSections = fx->bypD.bank[fx->bypD.cur].n;
                o.echoChainFading = fx->echoD.fading; o.bypassChainFading = fx->bypD.fading;
                o.preSamples = fx->echoD.samples[kFxPre]; o.loopSamples = fx->echoD.samples[kFxLoop]; o.postSamples = fx->echoD.samples[kFxPost];
                o.bypassSamples = fx->bypD.samples[kFxPre];
            } else {
                o.echoLive = run.slot && run.slot->active;
            }
            return true;
        }
        return false;
    }
    // One control period of an FX portal's path fades and cascades (audio thread, no allocation).
    void portalFxPeriod(const PortalRun& run, PortalSlot& sl, bool first) {
        PortalFx& fx = *run.fx;
        const Portal& p = run.p;
        const size_t ng = std::min(groupIds.size(), sl.grp.size());
        const float step = (float)std::min(1.0, cfg.ctrlInterval / (0.03 * sr));
        auto zeroChain = [&](PortalFx::Chain& c) {
            std::fill(c.st.begin(), c.st.end(), 0.0);
            c.bank[0].n = c.bank[1].n = 0;
            c.bank[0].id = c.bank[1].id = 0;
            c.cur = 0; c.fading = false; c.xf0 = c.xf1 = 0.f;
        };
        auto zeroBank = [&](PortalFx::Chain& c, int b) {
            for (size_t gi = 0; gi < ng; ++gi)
                for (int ch = 0; ch < 2; ++ch)
                    std::fill_n(c.st.data() + gi * kFxChainGroupStride + (size_t)(ch * 2 + b) * kDispStateStride, kDispStateStride, 0.0);
        };
        // the cascade of one path towards (design, position): bank crossfade, or fade out -> move -> fade in
        auto chainPeriod = [&](PortalFx::Chain& c, const DispersionDesign& target, int pos) {
            if (c.fading && c.xf1 >= 2.f) { c.cur = 1 - c.cur; c.fading = false; c.xf0 = c.xf1 = 0.f; }
            if (!c.fading) {
                if (c.pos != pos) {
                    if (c.bank[c.cur].n == 0) { c.pos = pos; zeroBank(c, c.cur); }
                    else { c.bank[1 - c.cur].n = 0; c.bank[1 - c.cur].id = 0; zeroBank(c, 1 - c.cur); c.fading = true; c.xf1 = 1.f; }
                } else if (c.bank[c.cur].id != target.id) {
                    c.bank[1 - c.cur] = target;
                    zeroBank(c, 1 - c.cur);
                    c.fading = true;
                    c.xf1 = target.n == 0 ? 1.f : 0.f;
                    c.warmStep = (float)std::min(1.0, cfg.ctrlInterval / (std::min(0.3, 0.03 + 1.2 * target.peakSec) * sr));
                }
            }
            if (c.fading) { c.xf0 = c.xf1; c.xf1 = c.xf1 < 1.f ? std::min(1.f, c.xf1 + c.warmStep) : std::min(2.f, c.xf1 + step); }
            else c.xf0 = c.xf1 = 0.f;
            for (size_t gi = 0; gi < ng; ++gi)
                for (int ch = 0; ch < 2; ++ch)
                    for (int b = 0; b < 2; ++b) dispersionFlush(c.bank[b], c.st.data() + gi * kFxChainGroupStride + (size_t)(ch * 2 + b) * kDispStateStride);
        };
        auto startChain = [&](PortalFx::Chain& c, const DispersionDesign& target, int pos) {  // zeroed path: no warm-up needed
            c.bank[c.cur] = target; c.pos = pos; c.fading = false; c.xf0 = c.xf1 = 0.f;
        };
        // a path that starts ramps its input in from zeroed state; one that stops fades its output and is cleared when silent
        auto pathPeriod = [&](PortalFx::Path& P, bool on, bool start) -> int {  // 1 started, -1 stopped, 0 otherwise
            P.in0 = P.in1; P.out0 = P.out1;
            if (on) {
                if (!P.live) {
                    P.live = true;
                    P.in0 = P.in1 = start ? 1.f : 0.f;
                    P.out0 = P.out1 = 1.f;
                    P.in1 = std::min(1.f, P.in1 + step);
                    return 1;
                }
                P.in1 = std::min(1.f, P.in1 + step);
                P.out1 = std::min(1.f, P.out1 + step);
            } else if (P.live) {
                P.out1 = std::max(0.f, P.out1 - step);
                if (P.out0 <= 0.f && P.out1 <= 0.f) { P.live = false; return -1; }
            }
            return 0;
        };
        static const DispersionDesign kNone{};
        const int pos = portalFxPos(p);
        if (!fx.init) {
            fx.init = true;
            if (!first) {  // attached to a running plain Echo: its network is live, the cascade fades in from transparent
                fx.echo.live = true;
                startChain(fx.echoD, kNone, pos);
            }
        }
        const bool fresh = first;
        // Echo path
        const int e = pathPeriod(fx.echo, p.echo.enabled, fresh);
        if (e > 0) {  // (re)start: the network is zeroed (fresh, or cleared when it stopped)
            zeroChain(fx.echoD);
            startChain(fx.echoD, run.design, pos);
        } else if (e < 0) {  // Echo fully off: its state is cleared (a later Echo on starts from silence)
            for (auto& g : sl.grp) { std::fill(g.line.begin(), g.line.end(), 0.f); std::fill(g.ap.begin(), g.ap.end(), 0.f); g.hpX = g.hpY = g.lpY = 0.f; }
            zeroChain(fx.echoD);
        } else if (fx.echo.live && p.echo.enabled) {
            chainPeriod(fx.echoD, run.design, pos);
        }
        // bypass path (geometry only; its cascade is always "before")
        const int b = pathPeriod(fx.byp, !p.echo.enabled, fresh);
        fx.bypStarted = b > 0;
        if (b > 0) {
            for (auto& g : fx.grp) std::fill(g.line.begin(), g.line.end(), 0.f);
            zeroChain(fx.bypD);
            startChain(fx.bypD, run.design, kFxPre);
        } else if (b < 0) {
            for (auto& g : fx.grp) std::fill(g.line.begin(), g.line.end(), 0.f);
            zeroChain(fx.bypD);
        } else if (fx.byp.live && !p.echo.enabled) {
            chainPeriod(fx.bypD, run.design, kFxPre);
        }
    }

    void portalPeriod(const double* lst, double allDb, const PortalLevelDelta* levels, int levelCount) {
        const bool resetLevels = std::exchange(portalLevelResetPending, false);
        if (const PortalSet* ps = portalPending.exchange(nullptr, std::memory_order_acq_rel)) {
            portalCur = ps;
            portalAck.store(ps->serial, std::memory_order_release);
        }
        portalsActive = false;
        if (!portalCur || portalCur->runs.empty()) return;
        const int ctrl = cfg.ctrlInterval;
        const double ringCap = (double)(ringMask + 1) - 2.0 * ctrl - 16.0;
        const double slew = 0.5 * ctrl;
        double logAir[NB];
        for (int b = 0; b < NB; ++b) logAir[b] = std::log(std::max(1e-12, (double)airAmp[(size_t)b]));
        const Vec3 L0{lst[0], lst[1], lst[2]};
        const float fadeStep = (float)std::min(1.0, ctrl / (0.02 * sr));
        Transducer st;
        for (const PortalRun& run : portalCur->runs) {
            PortalSlot& sl = *run.slot;
            const Portal& p = run.p;
            const float fadeT = p.enabled ? 1.f : 0.f;
            const bool first = !sl.init;
            if (first) sl.fade1 = fadeT;
            sl.fade0 = sl.fade1;
            sl.fade1 = sl.fade1 < fadeT ? std::min(fadeT, sl.fade1 + fadeStep) : std::max(fadeT, sl.fade1 - fadeStep);
            sl.active = sl.fade0 > 0.f || sl.fade1 > 0.f;
            if (!sl.active) {
                sl.levelDeltaDb = 0.0;
                continue;
            }
            portalsActive = true;
            sl.init = true;
            auto glide = [&](double prev, double target) { return first ? target : prev + std::min(slew, std::max(-slew, target - prev)); };
            const EchoPortalParams& e = p.echo;
            const bool timeMode = e.delayMode == EchoDelayMode::Time;
            const double az = p.azimuthDeg * kPi / 180.0;
            const Vec3 nrm{std::cos(az), std::sin(az), 0.0}, tng{-std::sin(az), std::cos(az), 0.0};
            // the two aperture edges of the Echo network (the bypass path of an FX portal returns from the centre instead)
            const double halfAp = 0.5 * p.widthM * e.spread;
            const Vec3 edge[2] = {p.pos + tng * halfAp, p.pos - tng * halfAp};
            // filters, feedback, modulation
            sl.hpA = (float)std::exp(-2.0 * kPi * 200.0 / sr);
            const double lpHz = std::min(8500.0 * std::pow(1400.0 / 8500.0, e.damping), 0.45 * sr);
            sl.lpA = (float)(1.0 - std::exp(-2.0 * kPi * lpHz / sr));
            sl.apG = (float)(0.70 * e.diffusion);
            sl.fb0 = first ? (float)e.feedback : sl.fb1;
            sl.fb1 = (float)e.feedback;
            if (run.fx) portalFxPeriod(run, sl, first);
            const double modSmp = e.modDepth * 0.0025 * sr;
            auto modAt = [&](uint64_t n) {
                const double ph = run.modPhase + std::fmod(run.modRate * (double)n / sr, 1.0);
                return (float)(modSmp * std::sin(2.0 * kPi * ph));
            };
            sl.mod0 = modAt(gcount);
            sl.mod1 = modAt(gcount + (uint64_t)ctrl);
            // taps: positions along the aperture (golden-ratio spread), power-normalised gains, weights to the two edges
            sl.taps = e.taps;
            double tg[kPortalTaps], norm2 = 0.0;
            for (int k = 0; k < e.taps; ++k) { tg[k] = std::pow(0.75, k); norm2 += tg[k] * tg[k]; }
            const double tn = 1.0 / std::sqrt(norm2);
            double maxTapOff = 0.0;
            for (int k = 0; k < kPortalTaps; ++k) {
                const double fu = 0.5 + 0.6180339887498949 * k;
                const double u = e.taps == 1 ? 0.0 : 2.0 * (fu - std::floor(fu)) - 1.0;
                const double off = k < e.taps ? portalTapOffsetSec(k, e.spread) * sr : 0.0;
                const float w0 = k < e.taps ? (float)(tg[k] * tn * std::sqrt(0.5 * (1.0 + u))) : 0.f;
                const float w1 = k < e.taps ? (float)(tg[k] * tn * std::sqrt(0.5 * (1.0 - u))) : 0.f;
                sl.tapOff0[k] = first ? (float)off : sl.tapOff1[k];
                sl.tapOff1[k] = (float)glide(sl.tapOff1[k], off);
                sl.tapW0[0][k] = first ? w0 : sl.tapW1[0][k];
                sl.tapW0[1][k] = first ? w1 : sl.tapW1[1][k];
                sl.tapW1[0][k] = w0;
                sl.tapW1[1][k] = w1;
                maxTapOff = std::max({maxTapOff, (double)sl.tapOff0[k], (double)sl.tapOff1[k]});
            }
            // aperture edges -> receivers. An aperture returns the sum of about widthM / 2 m Fresnel-strip-sized patches
            // (incoherent, so sqrt in amplitude), split over two edges (1/sqrt 2); a long treeline spreads cylindrically.
            double deltaGoal = 0.0;
            if (p.enabled) {
                deltaGoal = allDb;
                for (int i = 0; i < levelCount; ++i)
                    if (levels[i].id == p.id) deltaGoal += levels[i].db;
                if (deltaGoal != 0.0)
                    deltaGoal = std::clamp(p.levelDb + deltaGoal, -36.0, 12.0) - p.levelDb;
            }
            const bool resetGain = resetLevels && sl.levelDeltaDb != 0.0;
            if (resetLevels) sl.levelDeltaDb = 0.0;
            if (deltaGoal != sl.levelDeltaDb) {
                const double alpha = 1.0 - std::exp(-ctrl / (0.020 * sr));
                sl.levelDeltaDb += (deltaGoal - sl.levelDeltaDb) * alpha;
                if (std::abs(deltaGoal - sl.levelDeltaDb) < 1e-6) sl.levelDeltaDb = deltaGoal;
            }
            const double levelDb = sl.levelDeltaDb == 0.0 ? p.levelDb
                : std::clamp(p.levelDb + sl.levelDeltaDb, -36.0, 12.0);
            const double level = std::pow(10.0, levelDb / 20.0) * 0.7071067811865476 * std::sqrt(p.widthM / 2.0);
            double dlMin = 1e300;
            for (int r = 0; r < R; ++r) {
                const Transducer& rc = rcvBase[(size_t)r];
                for (int ed = 0; ed < 2; ++ed) {
                    const Vec3 w = edge[ed] - rc.pos;
                    const double d = norm(w);
                    const Vec3 dir = d > 1e-9 ? w * (1.0 / d) : nrm * -1.0;
                    double rg[NB];
                    dirGainBands(rc, dir, rg);
                    const double emit = std::max(0.15, 0.5 - 0.5 * dot(nrm, dir));
                    const double g = level * (rg[2] + rg[3] + rg[4]) / 3.0 * emit / std::sqrt(std::max(1.0, d / 10.0)) * std::exp(d * logAir[3]);
                    const size_t i = (size_t)(r * 2 + ed);
                    sl.outG0[i] = resetGain ? (float)(g * std::pow(10.0, (p.levelDb - levelDb) / 20.0))
                                            : (first ? (float)g : sl.outG1[i]);
                    sl.outG1[i] = (float)g;
                    sl.outDist[i] = d;
                    dlMin = std::min(dlMin, d);
                }
            }
            // bypass path (Echo off): one arrival from the aperture centre, same gain law as an edge (the two edges of the
            // network carry half each, so the level matches)
            double dlMinB = dlMin;
            if (run.fx && run.fx->byp.live) {
                PortalFx& fx = *run.fx;
                const bool bf = first || fx.bypStarted;
                dlMinB = 1e300;
                for (int r = 0; r < R; ++r) {
                    const Transducer& rc = rcvBase[(size_t)r];
                    const Vec3 w = p.pos - rc.pos;
                    const double d = norm(w);
                    const Vec3 dir = d > 1e-9 ? w * (1.0 / d) : nrm * -1.0;
                    double rg[NB];
                    dirGainBands(rc, dir, rg);
                    const double emit = std::max(0.15, 0.5 - 0.5 * dot(nrm, dir));
                    const double g = level * (rg[2] + rg[3] + rg[4]) / 3.0 * emit / std::sqrt(std::max(1.0, d / 10.0)) * std::exp(d * logAir[3]);
                    fx.bG0[(size_t)r] = resetGain ? (float)(g * std::pow(10.0, (p.levelDb - levelDb) / 20.0)) : (bf ? (float)g : fx.bG1[(size_t)r]);
                    fx.bG1[(size_t)r] = (float)g;
                    fx.bDist[(size_t)r] = d;
                    dlMinB = std::min(dlMinB, d);
                }
                for (int r = 0; r < R; ++r) {
                    const double res = std::min(1.0 * sr, (fx.bDist[(size_t)r] - dlMinB) / c * sr);
                    fx.bD0[(size_t)r] = bf ? res : fx.bD1[(size_t)r];
                    fx.bD1[(size_t)r] = bf ? res : glide(fx.bD1[(size_t)r], res);
                }
            }
            const double outCap = (double)(sl.outMask + 1) - 2.0 * ctrl - 8.0;
            for (size_t i = 0; i < sl.outDist.size(); ++i) {
                const double res = std::min(outCap, (sl.outDist[i] - dlMin) / c * sr);
                sl.outD0[i] = first ? res : sl.outD1[i];
                sl.outD1[i] = glide(sl.outD1[i], res);
            }
            // sources -> portal, per group
            const double delaySmp = e.delayMs * 1e-3 * sr;
            const double lineCap = (double)(sl.lineMask + 1) - 4.0 * ctrl - maxTapOff - modSmp - 8.0;
            const double loopT = std::min(lineCap, std::max(1.0, std::max(0.02 * sr, timeMode ? delaySmp : delaySmp + 2.0 * norm(p.pos - L0) / c * sr) - sl.apTotal));
            const size_t ng = std::min(groupIds.size(), sl.grp.size());
            for (size_t gi = 0; gi < ng; ++gi) {
                auto& g = sl.grp[gi];
                double excess = 0.0;  // travel the source ring cannot hold moves into the portal's own line
                if (!timeMode)
                    for (int s : groupSources[gi]) excess = std::max(excess, norm(spPnowCache[(size_t)s] - p.pos) / c * sr - ringCap);
                for (int s : groupSources[gi]) {
                    const Src& sp = *srcs[(size_t)s];
                    const Vec3 v = spPnowCache[(size_t)s] - p.pos;
                    const double ds = norm(v);
                    const Vec3 u = ds > 1e-9 ? v * (1.0 / ds) : nrm;
                    const double recv = std::max(0.15, 0.5 + 0.5 * dot(nrm, u));
                    st.elevationDeg = sp.t.elevationDeg; st.patternHf = sp.t.patternHf; st.gainDb = sp.t.gainDb;
                    st.pattern = spPatCache[(size_t)s]; st.instrumentAmount = spAmtCache[(size_t)s];
                    st.aimAzDeg = spAimAzCache[(size_t)s]; st.aimElDeg = spAimElCache[(size_t)s]; st.aimRollDeg = spAimRollCache[(size_t)s];
                    st.directivityView = spDirCache[(size_t)s];
                    st.pos = spPnowCache[(size_t)s];
                    st.azimuthDeg = sp.solvedPose[3];
                    double sg[NB];
                    dirGainBands(st, u * -1.0, sg);
                    const double base = recv / std::max(ds, 1.0);
                    float* g0 = &g.feedG0[(size_t)s * 8];
                    float* g1 = &g.feedG1[(size_t)s * 8];
                    for (int b = 0; b < NB; ++b) {
                        const float target = (float)(base * sg[b] * std::exp(ds * logAir[b]));
                        g0[b] = first ? target : g1[b];
                        g1[b] = target;
                    }
                    const double raw = timeMode ? 1.0 : ds / c * sr;
                    const double feedD = std::min(ringCap, std::max(1.0, raw - excess));
                    g.feedD0[(size_t)s] = first ? feedD : g.feedD1[(size_t)s];
                    g.feedD1[(size_t)s] = glide(g.feedD1[(size_t)s], feedD);
                }
                const double d0T = timeMode ? std::max(0.02 * sr, delaySmp) : excess + delaySmp + dlMin / c * sr;
                const double firstTap = std::min(lineCap - maxTapOff, std::max(1.0, d0T - sl.apTotal));
                g.d00 = first ? firstTap : g.d01;
                g.d01 = glide(g.d01, firstTap);
                g.loop0 = first ? loopT : g.loop1;
                g.loop1 = glide(g.loop1, loopT);
                if (run.fx && run.fx->byp.live) {  // bypass path: physical travel source -> portal -> receiver, whatever the Echo mode
                    PortalFx& fx = *run.fx;
                    auto& bg = fx.grp[gi];
                    const bool bf = first || fx.bypStarted;
                    double exB = 0.0;
                    for (int s : groupSources[gi]) exB = std::max(exB, norm(spPnowCache[(size_t)s] - p.pos) / c * sr - ringCap);
                    for (int s : groupSources[gi]) {
                        const double fd = std::min(ringCap, std::max(1.0, norm(spPnowCache[(size_t)s] - p.pos) / c * sr - exB));
                        bg.feedD0[(size_t)s] = bf ? fd : bg.feedD1[(size_t)s];
                        bg.feedD1[(size_t)s] = bf ? fd : glide(bg.feedD1[(size_t)s], fd);
                    }
                    const double bCap = (double)(fx.lineMask + 1) - 4.0 * ctrl - 8.0 - 1.0 * sr;  // + up to 1 s receiver spread
                    const double d0 = std::min(bCap, std::max(1.0, exB + dlMinB / c * sr));
                    bg.d00 = bf ? d0 : bg.d01;
                    bg.d01 = bf ? d0 : glide(bg.d01, d0);
                }
            }
        }
    }
    // Renders every active portal for samples [ph, ph+m) of the period into portalCur->mix (audio thread, no allocation).
    // A plain Echo portal (no PortalFx) runs exactly the 0.6.0 arithmetic; every FX branch below is off for it.
    static float smooth01(float x) { x = std::min(1.f, std::max(0.f, x)); return x * x * (3.f - 2.f * x); }
    // One sample of a cascade (channel ch of group state stG) with the bank crossfade.
    static double chainTick(PortalFx::Chain& c, double* stG, int ch, double v, float f) {
        double* s0 = stG + (size_t)(ch * 2) * kDispStateStride;
        const int cb = c.cur;
        double y = dispersionTick(c.bank[cb], s0 + (size_t)cb * kDispStateStride, v);
        if (c.fading) {
            const double yn = dispersionTick(c.bank[1 - cb], s0 + (size_t)(1 - cb) * kDispStateStride, v);
            const double x = std::min(1.0, std::max(0.0, (double)(c.xf0 + (c.xf1 - c.xf0) * f) - 1.0));
            const double w = x * x * (3.0 - 2.0 * x);
            y += w * (yn - y);
        }
        return y;
    }
    static void chainTick2(PortalFx::Chain& c, double* stG, double& l, double& r, float f) {  // both aperture edges
        const int cb = c.cur;
        double* sL = stG + (size_t)(0 * 2) * kDispStateStride;
        double* sR = stG + (size_t)(1 * 2) * kDispStateStride;
        double yl = l, yr = r;
        dispersionTick2(c.bank[cb], sL + (size_t)cb * kDispStateStride, sR + (size_t)cb * kDispStateStride, yl, yr);
        if (c.fading) {
            double nl = l, nr = r;
            dispersionTick2(c.bank[1 - cb], sL + (size_t)(1 - cb) * kDispStateStride, sR + (size_t)(1 - cb) * kDispStateStride, nl, nr);
            const double x = std::min(1.0, std::max(0.0, (double)(c.xf0 + (c.xf1 - c.xf0) * f) - 1.0));
            const double w = x * x * (3.0 - 2.0 * x);
            yl += w * (nl - yl); yr += w * (nr - yr);
        }
        l = yl; r = yr;
    }
    // Sum of the sources into x[0..m) for one group (band gains g0 -> g1, read delays dd0 -> dd1 per source).
    void portalFeed(const PortalSlot::Group& g, const std::vector<double>& feedD0, const std::vector<double>& feedD1, size_t gi,
                    float* x, int ph, int m) const {
        const float invC = 1.f / (float)cfg.ctrlInterval;
        std::fill_n(x, m, 0.f);
        for (int s : groupSources[gi]) {
            const float* g0 = &g.feedG0[(size_t)s * 8];
            const float* g1 = &g.feedG1[(size_t)s * 8];
            bool any = false;
            for (int b = 0; b < NB; ++b) any |= g0[b] != 0.f || g1[b] != 0.f;
            if (!any) continue;
            const double dd0 = feedD0[(size_t)s], dd1 = feedD1[(size_t)s];
            const float* ring = srcs[(size_t)s]->ring.data();
            for (int j = 0; j < m; ++j) {
                const float f = (float)(ph + j + 1) * invC;
                const double pos = (double)(gcount + (uint64_t)j) - (dd0 + (dd1 - dd0) * f);
                const double fl = std::floor(pos);
                const int64_t i0 = (int64_t)fl;
                const float fr = (float)(pos - fl);
                const float* A = ring + ((size_t)i0 & ringMask) * 8;
                const float* Bf = ring + ((size_t)(i0 + 1) & ringMask) * 8;
                float v = 0.f;
                for (int b = 0; b < NB; ++b) v += (g0[b] + (g1[b] - g0[b]) * f) * (A[b] + fr * (Bf[b] - A[b]));
                x[j] += v;
            }
        }
    }
    void renderPortals(int ph, int m) {
        const PortalSet& ps = *portalCur;
        const int ctrl = cfg.ctrlInterval;
        float* mix = ps.mix.data();
        for (int row = 0; row < groupRows; ++row) std::fill_n(mix + (size_t)row * ctrl, m, 0.f);
        float* x = ps.feed.data();
        float* xb = ps.feedB.data();
        const float invC = 1.f / (float)ctrl;
        for (const PortalRun& run : ps.runs) {
            PortalSlot& sl = *run.slot;
            if (!sl.active) continue;
            const size_t apSize = sl.apMask + 1;
            PortalFx* fx = run.fx.get();
            // FX switches, constant over the block (all off for a plain Echo portal)
            const bool eLive = !fx || fx->echo.live;
            const bool bLive = fx && fx->byp.live;
            const bool eRampIn = fx && (fx->echo.in0 < 1.f || fx->echo.in1 < 1.f);
            const bool eRampOut = fx && (fx->echo.out0 < 1.f || fx->echo.out1 < 1.f);
            const bool bRampIn = bLive && (fx->byp.in0 < 1.f || fx->byp.in1 < 1.f);
            const bool bRampOut = bLive && (fx->byp.out0 < 1.f || fx->byp.out1 < 1.f);
            PortalFx::Chain* ce = fx && eLive && fx->echoD.on() ? &fx->echoD : nullptr;
            PortalFx::Chain* cb = bLive && fx->bypD.on() ? &fx->bypD : nullptr;
            const int cePos = ce ? ce->pos : -1;
            const size_t ng = std::min(groupIds.size(), sl.grp.size());
            for (size_t gi = 0; gi < ng; ++gi) {
                auto& g = sl.grp[gi];
                if (eLive) portalFeed(g, g.feedD0, g.feedD1, gi, x, ph, m);
                if (bLive) portalFeed(g, fx->grp[gi].feedD0, fx->grp[gi].feedD1, gi, xb, ph, m);
                double* stE = ce ? ce->st.data() + gi * kFxChainGroupStride : nullptr;
                double* stB = cb ? cb->st.data() + gi * kFxChainGroupStride : nullptr;
                float* line = g.line.data();
                float* ap = g.ap.data();
                float* oL = g.outL.data();
                float* oR = g.outR.data();
                for (int j = 0; j < m; ++j) {
                    const float f = (float)(ph + j + 1) * invC;
                    const uint64_t t = gcount + (uint64_t)j;
                    float yL = 0.f, yR = 0.f;
                    if (eLive) {
                        float xin = x[j];
                        if (eRampIn) xin *= smooth01(fx->echo.in0 + (fx->echo.in1 - fx->echo.in0) * f);
                        if (cePos == kFxPre) xin = (float)chainTick(*ce, stE, 0, (double)xin, f);
                        const double loopD = g.loop0 + (g.loop1 - g.loop0) * f + (sl.mod0 + (sl.mod1 - sl.mod0) * f);
                        float fbv = portalRead(line, sl.lineMask, (double)t - loopD);
                        const float afb = std::fabs(fbv);
                        if (afb > 1.f) fbv = std::copysign(1.f + 0.5f * std::tanh(2.f * (afb - 1.f)), fbv);  // gentle ceiling at 1.5
                        float u = xin + (sl.fb0 + (sl.fb1 - sl.fb0) * f) * fbv;
                        g.hpY = sl.hpA * (g.hpY + u - g.hpX);
                        g.hpX = u;
                        g.lpY += sl.lpA * (g.hpY - g.lpY);
                        u = g.lpY;
                        for (int k = 0; k < kPortalAp; ++k) {
                            float* buf = ap + (size_t)k * apSize;
                            const float v = buf[(size_t)(t - (uint64_t)sl.apLen[k]) & sl.apMask];
                            float w = u + sl.apG * v;
                            if (std::fabs(w) < 1e-25f) w = 0.f;
                            buf[(size_t)t & sl.apMask] = w;
                            u = v - sl.apG * w;
                        }
                        if (cePos == kFxLoop) u = (float)chainTick(*ce, stE, 0, (double)u, f);  // Build-up
                        if (std::fabs(u) < 1e-25f) u = 0.f;
                        line[(size_t)t & sl.lineMask] = u;
                        const double d0 = g.d00 + (g.d01 - g.d00) * f;
                        for (int k = 0; k < sl.taps; ++k) {
                            const float v = portalRead(line, sl.lineMask, (double)t - (d0 + sl.tapOff0[k] + (sl.tapOff1[k] - sl.tapOff0[k]) * f));
                            yL += (sl.tapW0[0][k] + (sl.tapW1[0][k] - sl.tapW0[0][k]) * f) * v;
                            yR += (sl.tapW0[1][k] + (sl.tapW1[1][k] - sl.tapW0[1][k]) * f) * v;
                        }
                        if (cePos == kFxPost) {
                            double l = yL, r = yR;
                            chainTick2(*ce, stE, l, r, f);
                            yL = (float)l; yR = (float)r;
                        }
                        if (eRampOut) {
                            const float w = smooth01(fx->echo.out0 + (fx->echo.out1 - fx->echo.out0) * f);
                            yL *= w; yR *= w;
                        }
                    }
                    if (bLive) {  // geometry only: one arrival from the aperture centre (read per receiver below)
                        float v = xb[j];
                        if (bRampIn) v *= smooth01(fx->byp.in0 + (fx->byp.in1 - fx->byp.in0) * f);
                        if (cb) v = (float)chainTick(*cb, stB, 0, (double)v, f);
                        if (std::fabs(v) < 1e-25f) v = 0.f;
                        fx->grp[gi].line[(size_t)t & fx->lineMask] = v;
                    }
                    const float fade = sl.fade0 + (sl.fade1 - sl.fade0) * f;
                    oL[(size_t)t & sl.outMask] = yL * fade;
                    oR[(size_t)t & sl.outMask] = yR * fade;
                }
                if (std::fabs(g.hpY) < 1e-25f) g.hpY = 0.f;
                if (std::fabs(g.hpX) < 1e-25f) g.hpX = 0.f;
                if (std::fabs(g.lpY) < 1e-25f) g.lpY = 0.f;
                for (int r = 0; r < R; ++r) {
                    float* dst = mix + ((size_t)gi * R + r) * ctrl;
                    for (int ed = 0; ed < 2; ++ed) {
                        const size_t i = (size_t)(r * 2 + ed);
                        const float a0 = sl.outG0[i], a1 = sl.outG1[i];
                        if (a0 == 0.f && a1 == 0.f) continue;
                        const double r0 = sl.outD0[i], r1 = sl.outD1[i];
                        const float* src = ed ? oR : oL;
                        for (int j = 0; j < m; ++j) {
                            const float f = (float)(ph + j + 1) * invC;
                            dst[j] += (a0 + (a1 - a0) * f) * portalRead(src, sl.outMask, (double)(gcount + (uint64_t)j) - (r0 + (r1 - r0) * f));
                        }
                    }
                    if (bLive) {  // the bypass arrival: group line -> receiver at centre geometry, with the path fade and portal fade
                        const auto& bg = fx->grp[gi];
                        const float a0 = fx->bG0[(size_t)r], a1 = fx->bG1[(size_t)r];
                        if (a0 == 0.f && a1 == 0.f) continue;
                        const double q0 = bg.d00 + fx->bD0[(size_t)r], q1 = bg.d01 + fx->bD1[(size_t)r];
                        for (int j = 0; j < m; ++j) {
                            const float f = (float)(ph + j + 1) * invC;
                            float w = (a0 + (a1 - a0) * f) * (sl.fade0 + (sl.fade1 - sl.fade0) * f);
                            if (bRampOut) w *= smooth01(fx->byp.out0 + (fx->byp.out1 - fx->byp.out0) * f);
                            dst[j] += w * portalRead(bg.line.data(), fx->lineMask, (double)(gcount + (uint64_t)j) - (q0 + (q1 - q0) * f));
                        }
                    }
                }
            }
            if (ce) ce->samples[cePos] += (uint64_t)m * ng * (cePos == kFxPost ? 2u : 1u);
            if (cb) cb->samples[kFxPre] += (uint64_t)m * ng;
        }
    }

    // Publishes new walls/materials/floor/ceiling/height (sources, receivers and length stay). Any thread.
    bool setScene(const Scene& ns, double absorption, const std::function<bool()>& cancelled, double constructionPoseScale=1.) {
        if (!ns.stateAxes.empty() && !validateSceneStates(ns).ok) return false;
        if ((int)ns.walls.size() > maxWalls || ns.floorMat < 0 || ns.floorMat >= (int)ns.mats.size() || ns.ceilMat >= (int)ns.mats.size()) return false;
        for (auto& w : ns.walls)
            if (w.mat < 0 || w.mat >= (int)ns.mats.size()) return false;
        for (auto& z : ns.floorZones) if (z.mat < 0 || z.mat >= (int)ns.mats.size() || z.poly.size() < 3) return false;
        for (auto& z : ns.ceilZones) if (z.mat >= (int)ns.mats.size() || z.poly.size() < 3) return false;
        {
            int plates = 0;
            for (auto* zl : {&ns.floorZones, &ns.ceilZones}) for (auto& z : *zl) plates += z.z >= 0 && z.mat >= 0;
            if (plates > kMaxPlates) return false;
        }
        const auto releaseRt = estimateRoomRT60(ns);
        const auto releaseFit = FreezeDecayExchange::compute(sr, releaseRt);  // published with the world below
        Scene n = sc;
        // Preserve construction anchors for ordinary edits, and scale those same
        // anchors with Size. Mic capsule offsets remain physical distances.
        if(constructionPoseScale!=1.) {
            for(auto& t:n.sources)t.pos=t.pos*constructionPoseScale;
            const auto centre=sc.hasListener?sc.listenerPos:l0;
            const auto scaledCentre=centre*constructionPoseScale;
            for(auto& r:n.receivers)r.pos=scaledCentre+(r.pos-centre);
            if(n.hasListener)n.listenerPos=scaledCentre;
        }
        n.walls = ns.walls; n.mats = ns.mats; n.floorMat = ns.floorMat; n.ceilMat = ns.ceilMat; n.ceilingInfinite = ns.ceilingInfinite; n.height = ns.height;
        n.tempC = ns.tempC; n.humidity = ns.humidity; n.clutter = ns.clutter;
        n.floorZones = ns.floorZones; n.ceilZones = ns.ceilZones;
        n.roughness = ns.roughness; n.roughSeed = ns.roughSeed; n.diffraction = ns.diffraction;
        n.length = ns.length;
        n.portals = ns.portals;
        n.stateAxes = ns.stateAxes;
        if (!n.stateAxes.empty()) {
            n.floorEditor = ns.floorEditor;
            n.ceilEditor = ns.ceilEditor;
        }
        if (!(motionRequest.load(std::memory_order_acquire) & 1)) {
            if (!n.stateAxes.empty() || stateAxisPresent.load(std::memory_order_acquire)) {
                // The loader can prepare a new world while the state worker traces the old one.
                // Retain the existing worker pool without replacing it from the loader.
                const auto pool = std::atomic_load(&bakePool);
                n.length = cachedTailSeconds(n, cfg.erOrder, absorption, cancelled, {pool.get(), rebuildWidth(), cancelled});
            } else {
                n.length = cachedTailSeconds(n, cfg.erOrder, absorption, cancelled, tailExecution(cancelled));
            }
        }
        roomTailLength.store(n.length, std::memory_order_relaxed);
        auto w = std::make_shared<World>(n, maxWalls, absorption,ns.length);
        attachMotionGraph(*w);
        w->constructionPoseScale=constructionPoseScale;
        {
            std::lock_guard<std::mutex> lk(worldMx);
            w->serial = ++serialCounter;
            worlds.push_back(w);
            latest = w;
            currentAbsorption = absorption;
            freezeDecay.publish(releaseFit);  // before pendingWorld: the audio thread installs it with the world
            std::atomic_store(&analysisScene, std::shared_ptr<const Scene>(w, &w->sc));
            stateBakePaused.store(w->pauseBake, std::memory_order_release);
            geomSerial.store(w->serial, std::memory_order_release);
            stateAxisPresent.store(!n.stateAxes.empty(), std::memory_order_release);
            pendingWorld.store(w.get(), std::memory_order_release);
        }
        setPortalsImpl(ns.portals);  // portals follow the room (Size scaling); kept by id, never re-traced
        return true;
    }

    void listenerReceivers(const double* lst, std::vector<Transducer>& out) const {
        double cy = std::cos(lst[3] * kPi / 180), sy = std::sin(lst[3] * kPi / 180);
        out = rcvLocal;
        for (int r = 0; r < R; ++r) {
            const Vec3& d = rcvLocal[r].pos;
            out[r].pos = {lst[0] + d.x * cy - d.y * sy, lst[1] + d.x * sy + d.y * cy, lst[2] + d.z};
            out[r].azimuthDeg = rcvLocal[r].azimuthDeg + lst[3];
        }
    }

    // ---- early-field path solver ----
    static constexpr size_t kHist = 2048;  // control periods of source-position history

    // Source position `u` control periods ago (linear between periods).
    Vec3 histPos(const Src& sp, double u) const {
        const uint64_t avail = sp.period >= sp.histMinPeriod ? (sp.period - sp.histMinPeriod) : 0;
        const double maxU = std::min((double)(kHist - 3), (double)avail);
        u = std::min(std::max(u, 0.0), maxU);
        if (u <= 0.0) return sp.hist[sp.period & (kHist - 1)];
        uint64_t j = (uint64_t)u;
        if (j >= avail) return sp.hist[sp.histMinPeriod & (kHist - 1)];
        double fr = u - (double)j;
        Vec3 a = sp.hist[(sp.period - j) & (kHist - 1)], b = sp.hist[(sp.period - j - 1) & (kHist - 1)];
        return a + (b - a) * fr;
    }

    // Vector from the image source to the receiver, with the image taken where the source *was* when the
    // sound that arrives now was emitted (retarded time, solved from the position history; no velocity needed).
    Vec3 retardedD(const Src& sp, int idx, Vec3 R) const {
        if (sp.stillPeriods >= (int)kHist - 2) return R - nodes[idx].pos;
        // The image chain depends on the link, not on the retarded-time iteration.
        int surfaces[8], count = 0;
        for (int node = idx; nodes[node].order >= 1; node = nodes[node].parent)
            surfaces[count++] = nodes[node].surf;
        Vec3 D = R - nodes[idx].pos;
        for (int it = 0; it < 3; ++it) {
            const double u = norm(D) / c * sr / cfg.ctrlInterval;
            Vec3 pos = histPos(sp, u);
            for (int j = count - 1; j >= 0; --j) pos = mirror(G(), pos, surfaces[j]);
            D = R - pos;
        }
        return D;
    }

    uint32_t buildImages(Vec3 srcPos) {
        nodes.clear();
        nodes.push_back({srcPos, -1, -1, 0, 0});
        for (size_t i = 0; i < nodes.size(); ++i) {
            if (nodes[i].order >= cfg.erOrder) continue;
            for (int s = 0; s < G().nSurf(); ++s) {
                if (s == nodes[i].surf) continue;
                if (s == G().ceilId() && !G().hasCeil) continue;
                if (nodes.size() == nodes.capacity()) return 0;
                Node n;
                n.pos = mirror(G(), nodes[i].pos, s);
                n.parent = (int)i; n.surf = s; n.order = nodes[i].order + 1;
                n.key = nodes[i].key | ((uint32_t)(s + 1) << (8 * (n.order - 1)));
                nodes.push_back(n);
            }
        }
        return 1;
    }

    template<bool Profile>
    bool validateProfile(int idx, const Src& sp, const Transducer& rc, const Transducer& src, Found& f,int source,int receiver) {
        if (p7Enabled && !warmingSoft) ++p7.validateCalls;
        Vec3 cur = rc.pos, first{}, last{};
        int prevSurf = -1, n = idx;
        float amp[NB];
        for (int b = 0; b < NB; ++b) amp[b] = 1.f;
        Vec3 pts[16];  // the reflection points, receiver side first (order <= 4; stack only)
        int np = 0;
        while (nodes[n].order >= 1) {
            const Node& nd = nodes[n];
            Vec3 P;
            if (!(nodes[idx].order==1 ? cachedSupport(source,receiver,nd.surf,cur,nd.pos,P,amp) : crossSurfaceLegacy(earlyGeo(),cur,nd.pos,nd.surf,P,c,amp))) return false;
            if(nodes[idx].order==1 && earlyWorld().sc.diffraction)softEdgeUnitsNow+=softEdgeWorkBound(earlyGeo());
            if (!(nodes[idx].order==1 ? cachedSoftLeg(source,receiver,nd.surf,0,cur,P,amp,false,src.pos) : transmitLeg(earlyGeo(), cur, P, nd.surf, prevSurf, amp))) return false;
            if (np < 16) pts[np++] = P;
            if (n == idx) first = P;
            last = P;
            cur = P;
            prevSurf = nd.surf;
            const float* rf = earlyWorld().reflAt(nd.surf, P.x, P.y);
            for (int b = 0; b < NB; ++b) amp[b] *= rf[b];
            n = nd.parent;
        }
        if(nodes[idx].order==1 && earlyWorld().sc.diffraction)softEdgeUnitsNow+=softEdgeWorkBound(earlyGeo());
        if (!(nodes[idx].order==1 ? cachedSoftLeg(source,receiver,prevSurf,1,cur,src.pos,amp) : transmitLeg(earlyGeo(), cur, src.pos, prevSurf, -1, amp))) return false;
        for (int j = 0; j < np; ++j)  // a reflection exactly on another wall's plane (wall foot, corner) is a crossing
            if (!touchCross(earlyGeo(), j > 0 ? pts[j - 1] : rc.pos, pts[j], j + 1 < np ? pts[j + 1] : src.pos, amp)) return false;
        const Vec3 D=retardedD(sp,idx,rc.pos);const double length=norm(D);
        AmpMemo* memo=nullptr;
        if(nodes[idx].order==1 && earlyWorld().sc.diffraction && (!earlyGeo().freeScreenWalls.empty()||!earlyGeo().screenRims.empty()||earlyGeo().freeReflectorHeights||!earlyGeo().legWelds.empty())){
            const size_t mi=solverLink(source, receiver)*earlySolve->stride+nodes[idx].surf;
            memo=&earlySolve->amp[mi];const size_t slot=mi*4+3;
            const size_t base=mi*4;
            const uint64_t revision=earlySolve->soft[base].generation+earlySolve->soft[base+1].generation+earlySolve->soft[base+2].generation;
            const bool same=memo->serial==earlyWorld().serial&&memo->speed==c&&memo->epoch==sp.earlyEpoch&&memo->revision==revision&&memo->len==length&&memo->early==earlyG;
            if(same){if(p7Enabled&&!warmingSoft)++p7.validateAmpMemoHit;f=memo->value;++softHits;return true;}
            if(!warmingSoft && (slot<earlySolve->cursor || earlySolve->spent>=earlySoftLimit)){
                if(p7Enabled)++p7.validateAmpMemoDeferred;
                diffPendingNow=true;if(slot>=earlySolve->cursor&&!earlySolve->deferred){earlySolve->deferred=true;earlySolve->next=slot;}++softHits;
                if(memo->serial!=earlyWorld().serial||memo->speed!=c)return false;
                f=memo->value;f.delay=std::max(2.,length/c*sr);
                const float cap=(float)(pathPeakGain[(size_t)source*RM+receiver]*earlyG/std::max(.05,length));
                for(int band=0;band<NB;++band)f.amp[band]=std::clamp(f.amp[band],-cap,cap);
                return true;
            }
            if(p7Enabled&&!warmingSoft)++p7.validateAmpMemoEval;
            earlySolve->spent+=NB*8+16;++softEvals;
            memo->serial=earlyWorld().serial;memo->speed=c;memo->epoch=sp.earlyEpoch;memo->revision=revision;memo->len=length;memo->early=earlyG;
        }
        const Vec3 inDir = unit(first - rc.pos);
        if (coincidentOmni) {
            f.arrival = inDir;
            evalCoincidentRg(inDir, f.rg);
        } else {
            double rg[NB];
            dirGainBands(rc, inDir, rg);  // the receiver's pattern may depend on frequency
            for (int b = 0; b < NB; ++b) amp[b] *= (float)rg[b];
        }
        if constexpr (Profile) {
            double sg[NB];
            dirGainBands(src, unit(last - src.pos), sg);
            for (int b = 0; b < NB; ++b) amp[b] *= (float)sg[b];
            finish(f, nodes[idx].key, length, 1.0, amp);
        } else {
            double gain = dirGain(src, unit(last - src.pos));
            finish(f, nodes[idx].key, length, gain, amp);
        }
        if(memo)memo->value=f;
        return true;
    }

    void evalCoincidentRg(Vec3 inDir, float* outRg) const {
        if (rcvAbs[0].shIndex >= 0) {
            double x = inDir.x, y = inDir.y;
            const double az = rcvAbs[0].azimuthDeg;
            if (az != 0.0) {
                const double a = az * kPi / 180.0, ca = std::cos(a), sa = std::sin(a);
                x = inDir.x * ca + inDir.y * sa;
                y = -inDir.x * sa + inDir.y * ca;
            }
            for (int r = 0; r < R; ++r) {
                const Transducer& t = rcvAbs[(size_t)r];
                const double gdb = t.gainDb == 0.0 ? 1.0 : std::pow(10.0, t.gainDb / 20.0);
                outRg[r] = (float)(shSN3D(t.shIndex, x, y, inDir.z) * gdb);
            }
            return;
        }
        for (int r = 0; r < R; ++r)
            outRg[r] = (float)analyticDirGainScalar(rcvAbs[(size_t)r], inDir);
    }

    void finish(Found& f, uint32_t key, double len, double gain, const float* amp) const {
        f.key = key;
        f.delay = std::max(2.0, len / c * sr);
        double spread = (key == 0 || key == kDiffKey ? gain : gain * earlyG) / std::max(len, 0.05);
        for (int b = 0; b < NB; ++b) f.amp[b] = (float)(amp[b] * spread * std::pow(airAmp[b], len));
    }

    bool validate(int idx,const Src& sp,const Transducer& rc,const Transducer& src,Found& f,int source,int receiver) {
        return src.profile() ? validateProfile<true>(idx,sp,rc,src,f,source,receiver)
                             : validateProfile<false>(idx,sp,rc,src,f,source,receiver);
    }

    bool solveDirectLeg(Vec3 from, Vec3 to, float* damp, bool& screened) const {
        for (int b = 0; b < NB; ++b) damp[b] = 1.f;
        if (!transmitLeg(earlyGeo(), from, to, -1, -1, damp)) return false;
        screened = damp[3] < 0.5f;
        if (earlyWorld().sc.diffraction) litEdgeAttenuation(earlyGeo(), from, to, c, damp);
        return true;
    }

    static double directEnergy(float amplitude) noexcept {
        const double t = std::clamp(amplitude, 0.f, 1.f);
        return t * t;
    }

    void findIndependentReceivers(int count) noexcept {
        bool topologyChanged = false;
        occlusionReceiverCount = 0;
        for (int r = 0; r < count; ++r) {
            const auto p = rcvAbs[(size_t)r].pos;
            bool independent = true;
            for (int i = 0; i < r; ++i) {
                const auto q = rcvAbs[(size_t)i].pos;
                if (p.x == q.x && p.y == q.y && p.z == q.z) { independent = false; break; }
            }
            topologyChanged |= (occlusionIndependent[(size_t)r] != 0) != independent;
            occlusionIndependent[(size_t)r] = independent;
            occlusionReceiverCount += independent ? 1 : 0;
        }
        if (topologyChanged) occlusion.fill({});
    }

    // A newly tracked stationary point can be absent from the audio solve schedule.
    // In that case initialise only its direct legs without perturbing audio taps or round-robin.
    DirectOcclusionPoint measureDirectOcclusion(Vec3 from, int count) const {
        double sumT2 = 0.0;
        for (int r = 0; r < count; ++r) {
            if (!occlusionIndependent[(size_t)r]) continue;
            float damp[NB];
            bool screened = false;
            if (solveDirectLeg(from, rcvAbs[(size_t)r].pos, damp, screened))
                sumT2 += directEnergy(damp[3]);
        }
        return {sumT2, occlusionReceiverCount, occlusionReceiverCount > 0};
    }

    bool syncEcoParams() noexcept {
        const unsigned version = ecoConfigVersion.load(std::memory_order_acquire);
        if (version & 1) return false;
        const bool wantEco = reqEcoMode.load(std::memory_order_acquire);
        const int wantFlagsRaw = reqEcoFlags.load(std::memory_order_acquire);
        const int wantFlags = wantEco ? (wantFlagsRaw & (Engine::kEcoE1 | Engine::kEcoE3)) : 0;
        const double wantEps = std::clamp(reqEcoPruneEps.load(std::memory_order_relaxed), 0.0, 0.25);
        const int wantKeepN = std::clamp(reqEcoKeepFirstN.load(std::memory_order_relaxed), 0, 64);
        const double wantLinSamples = std::clamp(reqEcoLinearDelayMs.load(std::memory_order_relaxed), 0.0, 500.0) * 0.001 * sr;
        std::atomic_thread_fence(std::memory_order_acquire);
        if (ecoConfigVersion.load(std::memory_order_relaxed) != version) return false;
        const bool changed = wantFlags != ecoFlagsEff
            || (wantFlags != 0 && (wantEps != ecoPruneEpsEff
                || wantKeepN != ecoKeepFirstNEff || wantLinSamples != ecoLinearDelaySamples));
        ecoFlagsEff = wantFlags;
        ecoE1Active = (ecoFlagsEff & Engine::kEcoE1) != 0;
        ecoE3Active = (ecoFlagsEff & Engine::kEcoE3) != 0;
        ecoPruneEpsEff = wantEps;
        ecoKeepFirstNEff = wantKeepN;
        ecoLinearDelaySamples = wantLinSamples;
        return changed;
    }

    void pruneEarlyPaths(int s, int r) {
        if (!ecoE1Active || ecoPruneEpsEff <= 0.0 || found.size() <= 1) return;
        const int keepFirstN = ecoKeepFirstNEff;
        const auto& curTaps = links[(size_t)s * RM + r];
        const double maxDelay = (double)ringMask - 16;
        pruneScratch.clear();
        double eTotal = 0.0;
        double eBandTotal[NB] = {};
        for (size_t i = 0; i < found.size(); ++i) {
            const Found& f = found[i];
            if (f.key == 0 || f.key == kDiffKey || f.delay >= maxDelay) continue;
            double rgW = 1.0;
            if (coincidentOmni) {
                rgW = 0.0;
                for (int ch = 0; ch < R; ++ch) rgW += (double)f.rg[ch] * f.rg[ch];
            }
            double e = 0.0;
            for (int b = 0; b < NB; ++b) {
                const double eb = (double)f.amp[b] * f.amp[b] * rgW;
                e += eb;
                eBandTotal[b] += eb;
            }
            bool wasActive = false;
            for (const Tap& t : curTaps) {
                if (!t.jumpFadeOut && t.key == f.key && t.variant == f.variant) {
                    float g1max = 0.f;
                    for (int b = 0; b < NB; ++b) g1max = std::max(g1max, std::fabs(t.g1[b]));
                    if (g1max >= 3e-5f) { wasActive = true; break; }
                }
            }
            const double rankE = wasActive ? (e * 1.5) : e;
            pruneScratch.push_back({i, e, rankE, false, wasActive});
            eTotal += e;
        }
        if (eTotal <= 0.0 || pruneScratch.empty()) return;
        std::fill_n(pruneKeepMask.data(), found.size(), (uint8_t)1);

        if (keepFirstN > 0) {
            std::sort(pruneScratch.begin(), pruneScratch.end(), [&](const PruneItem& a, const PruneItem& b) {
                if (found[a.idx].delay != found[b.idx].delay) return found[a.idx].delay < found[b.idx].delay;
                return a.idx < b.idx;
            });
            const size_t protectedCount = std::min(pruneScratch.size(), (size_t)keepFirstN);
            for (size_t i = 0; i < protectedCount; ++i) pruneScratch[i].protectedTap = true;
        }

        std::sort(pruneScratch.begin(), pruneScratch.end(), [](const PruneItem& a, const PruneItem& b) {
            if (a.protectedTap != b.protectedTap) return !a.protectedTap;
            if (a.rankEnergy != b.rankEnergy) return a.rankEnergy < b.rankEnergy;
            return a.idx < b.idx;
        });

        const double totalCap = ecoPruneEpsEff * eTotal;
        const double bandCapScale = std::min(0.08, 2.5 * ecoPruneEpsEff);
        double discTotal = 0.0;
        double discBand[NB] = {};
        for (const auto& item : pruneScratch) {
            if (item.protectedTap) break;
            const Found& f = found[item.idx];
            const double effCap = item.wasActive ? (0.85 * totalCap) : totalCap;
            if (discTotal + item.energy > effCap) continue;
            double rgW = 1.0;
            if (coincidentOmni) {
                rgW = 0.0;
                for (int ch = 0; ch < R; ++ch) rgW += (double)f.rg[ch] * f.rg[ch];
            }
            bool bandOk = true;
            for (int b = 0; b < NB; ++b) {
                if (eBandTotal[b] <= 0.0) continue;
                const double eb = (double)f.amp[b] * f.amp[b] * rgW;
                const double bCap = (item.wasActive ? 0.85 : 1.0) * bandCapScale * eBandTotal[b];
                if (discBand[b] + eb > bCap) { bandOk = false; break; }
            }
            if (!bandOk) continue;
            discTotal += item.energy;
            for (int b = 0; b < NB; ++b) discBand[b] += (double)f.amp[b] * f.amp[b] * rgW;
            pruneKeepMask[item.idx] = 0;
        }

        size_t writePos = 0;
        for (size_t i = 0; i < found.size(); ++i) {
            if (pruneKeepMask[i]) found[writePos++] = found[i];
        }
        found.resize(writePos);
    }

    template<bool Profile>
    void findEarlyPaths(int s, int r, const Transducer& src, double* occlusionSum, float* transmission = nullptr) {
        const auto td0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        found.clear();
        const Src& sp = *srcs[s];
        const Transducer& rc = rcvAbs[r];
        float damp[NB];
        const bool diffr = earlyWorld().sc.diffraction;
        // The sound that bends round a wall end (one or more): added as its own path whenever the straight one is blocked,
        // or only goes through walls that take a good part of it (doors, glass, body panels).
        auto addDiffracted = [&](bool needClear) {
            DiffPath dp;
            if(!earlyGeo().plates.empty())softEdgeUnitsNow+=softEdgeWorkBound(earlyGeo());
            const bool wallFound=queryDiffraction(s,r,needClear,src.pos,rc.pos,dp);
            DiffPath platePath;const bool plateFound=singleEdgePath(earlyGeo(),src.pos,rc.pos,c,platePath,-1,true);
            if(plateFound && (!wallFound || platePath.length<dp.length))dp=platePath;
            if(!wallFound && !plateFound)return;
            double L = dp.length;
            for (int it = 0; it < 3; ++it) {  // retarded time, as for the direct path
                const double u = L / c * sr / cfg.ctrlInterval;
                L = norm(histPos(sp, u) - dp.first) + dp.inner + norm(rc.pos - dp.last);
            }
            Found f;
            const Vec3 inDir = unit(dp.last - rc.pos);
            if (coincidentOmni) {
                f.arrival = inDir;
                evalCoincidentRg(inDir, f.rg);
            } else {
                double rg[NB];
                dirGainBands(rc, inDir, rg);
                for (int b = 0; b < NB; ++b) dp.amp[b] *= (float)rg[b];
            }
            if constexpr (Profile) {
                double sg[NB];
                dirGainBands(src, unit(dp.first - src.pos), sg);
                for (int b = 0; b < NB; ++b) dp.amp[b] *= (float)sg[b];
                finish(f, kDiffKey, norm(Vec3{L, 0, 0}), 1.0, dp.amp);
            } else {
                const double gain = dirGain(src, unit(dp.first - src.pos));
                finish(f, kDiffKey, norm(Vec3{L, 0, 0}), gain, dp.amp);
            }
            f.ordinal = 1;
            found.push_back(f);
        };
        bool screened = false;
        if (transmission) *transmission = 0.f;
        if (solveDirectLeg(src.pos, rc.pos, damp, screened)) {
            if (occlusionSum && occlusionIndependent[(size_t)r]) *occlusionSum += directEnergy(damp[3]);
            if (transmission) *transmission = damp[3];
            Vec3 d = unit(rc.pos - src.pos);
            Found f;
            if (coincidentOmni) {
                f.arrival = d * -1.0;
                evalCoincidentRg(f.arrival, f.rg);
            } else {
                double rg[NB];
                dirGainBands(rc, d * -1.0, rg);
                for (int b = 0; b < NB; ++b) damp[b] *= (float)rg[b];
            }
            if constexpr (Profile) {
                double sg[NB];
                dirGainBands(src, d, sg);
                for (int b = 0; b < NB; ++b) damp[b] *= (float)sg[b];
                finish(f, 0, norm(retardedD(sp, 0, rc.pos)), 1.0, damp);
            } else {
                const float* amp = damp;
                finish(f, 0, norm(retardedD(sp, 0, rc.pos)), dirGain(src, d), amp);
            }
            found.push_back(f);
            if (diffr && screened) addDiffracted(true);
        } else if (diffr) {  // blocked: the sound bends round the nearest wall end
            addDiffracted(false);
        }
        const auto tv0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        if (p7Enabled) p7.spSolveDirectNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(tv0 - td0).count();
        if (!earlyGeo().separatedShell(src.pos, rc.pos, false)) {
            for (size_t i = 1; i < nodes.size(); ++i) {
                Found f;
                if (found.size() < 2048 && validateProfile<Profile>((int)i, sp, rc, src, f,s,r)) {
                    f.ordinal = (uint32_t)i + 1;
                    found.push_back(f);
                }
            }
        }
        if (p7Enabled) p7.spSolveValidateNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tv0).count();
    }

    void applyEarlyPaths(int s, int r, bool jumpNow, int fadePeriods, int nextGlideLen,
                         const std::vector<Found>& paths) {
        const auto tt0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        const double maxDelay = (double)ringMask - 16;
        auto& taps = links[(size_t)s * RM + r];
        const int fadeN = std::max(1, fadePeriods);
        const int glideN = std::max(1, nextGlideLen);
        const auto useLinear = [this](const Found& f) {
            return ecoE3Active && !coincidentOmni && f.key != 0 && f.key != kDiffKey
                && f.delay > ecoLinearDelaySamples;
        };
        auto snapTapToStart = [this](Tap& t) {
            if (t.glideIdx + 1 >= t.glideLen) {
                t.d0 = t.d1;
                std::memcpy(t.g0, t.g1, sizeof(float) * NB);
                if (coincidentOmni) std::memcpy(t.rg0, t.rg1, sizeof(float) * (size_t)R);
            } else {
                const double frac = (double)(t.glideIdx + 1) / (double)std::max(1, t.glideLen);
                t.d0 = t.d0 + (t.d1 - t.d0) * frac;
                const float ff = (float)frac;
                for (int b = 0; b < NB; ++b) t.g0[b] = t.g0[b] + (t.g1[b] - t.g0[b]) * ff;
                if (coincidentOmni) {
                    for (int ch = 0; ch < R; ++ch) t.rg0[ch] = t.rg0[ch] + (t.rg1[ch] - t.rg0[ch]) * ff;
                }
            }
            t.g0[7] = 0.f;
        };
        if (jumpNow) {
            for (auto& t : taps) {
                snapTapToStart(t);
                t.d1 = t.d0;
                if (coincidentOmni) std::memcpy(t.rg1, t.rg0, sizeof(float) * (size_t)R);
                t.glideIdx = 0;
                t.glideLen = 1;
                t.jumpFadeIn = false;
                if (!t.jumpFadeOut && t.key != 0xFFFFFFFFu) {
                    t.jumpFadeOut = true;
                    t.fadeTotal = fadeN;
                    t.fadeLeft = fadeN - 1;
                    std::memcpy(t.fadeStart, t.g0, sizeof(float) * NB);
                } else if (t.fadeTotal > 0 && t.fadeLeft > 0) {
                    --t.fadeLeft;
                }
                if (t.fadeTotal > 0) {
                    const float frac = (float)t.fadeLeft / (float)t.fadeTotal;
                    for (int b = 0; b < NB; ++b) t.g1[b] = t.fadeStart[b] * frac;
                } else {
                    for (int b = 0; b < NB; ++b) t.g1[b] = 0.f;
                }
                t.seen = true;
            }
            auto appendTap = [&](const Tap& nt) {
                if (taps.size() < taps.capacity()) { taps.push_back(nt); return; }
                int bestIdx = -1;
                float bestPeak = 1e30f;
                for (size_t ti = 0; ti < taps.size(); ++ti) {
                    if (!taps[ti].jumpFadeOut && taps[ti].key != 0xFFFFFFFFu) continue;
                    float pk = 0.f;
                    for (int b = 0; b < NB; ++b) pk = std::max(pk, std::max(std::fabs(taps[ti].g0[b]), std::fabs(taps[ti].g1[b])));
                    if (pk < bestPeak) { bestPeak = pk; bestIdx = (int)ti; }
                }
                if (bestIdx >= 0) taps[(size_t)bestIdx] = nt;
            };
            for (const Found& fc : paths) {
                if (fc.delay >= maxDelay) continue;
                Tap t;
                t.key = fc.key; t.seen = true; t.d0 = t.d1 = fc.delay; t.ref = fc.delay;
                t.variant = fc.variant;
                t.linear = useLinear(fc);
                t.glideIdx = 0; t.glideLen = 1;
                t.jumpFadeIn = true;
                t.fadeTotal = fadeN;
                t.fadeLeft = fadeN - 1;
                std::memcpy(t.fadeTarget, fc.amp, sizeof t.fadeTarget);
                const float frac = 1.f - (float)t.fadeLeft / (float)t.fadeTotal;
                for (int b = 0; b < NB; ++b) { t.g0[b] = 0.f; t.g1[b] = fc.amp[b] * frac; }
                if (coincidentOmni) {
                    std::memcpy(t.rg0, fc.rg, sizeof(float) * (size_t)R);
                    std::memcpy(t.rg1, fc.rg, sizeof(float) * (size_t)R);
                }
                appendTap(t);
            }
            srcs[s]->dopplerSettling = false;
            srcs[s]->solvedEarlyG = earlyG;
            if (p7Enabled) p7.spSolveTapsNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tt0).count();
            return;
        }
        for (auto& t : taps) {
            snapTapToStart(t);
            t.glideIdx = 0;
            t.glideLen = glideN;
            if ((t.jumpFadeOut || t.key == 0xFFFFFFFFu) && t.fadeTotal > 0) {
                if (t.fadeLeft > 0) --t.fadeLeft;
                const float frac = (float)t.fadeLeft / (float)t.fadeTotal;
                for (int b = 0; b < NB; ++b) t.g1[b] = t.fadeStart[b] * frac;
                if (coincidentOmni) std::memcpy(t.rg1, t.rg0, sizeof(float) * (size_t)R);
                t.seen = true;
            } else {
                t.seen = false;
            }
        }
        const bool followsTrueDelay = firstSolve || dopK == 1.0 || lastDopK == 1.0;
        const double effDopA = followsTrueDelay ? 0.0 : [&]() {
            const bool objStill = (!lmovedNow && srcs[s]->stillPeriods >= 8);
            const double baseA = objStill ? (1.0 - std::exp(-(double)cfg.ctrlInterval / (0.05 * sr))) : dopA;
            return (glideN <= 1) ? baseA : (1.0 - std::pow(1.0 - baseA, glideN));
        }();
        bool anyDopplerDiff = false;
        for (const Found& fc : paths) {
            Found f = fc;
            if (f.delay >= maxDelay) continue;
            const bool linear = useLinear(f);
            Tap* tp = nullptr;
            for (auto& t : taps)
                if (!t.jumpFadeOut && t.key == f.key && t.variant == f.variant && t.linear == linear && !t.seen) { tp = &t; break; }
            const double tru = f.delay;
            if (tp) {
                // Doppler strength: blend the true delay with its slow average (k=1: physical, 0: pitch-free)
                if (followsTrueDelay) tp->ref = tru;
                else {
                    tp->ref += effDopA * (tru - tp->ref);
                    if (std::fabs(tru - tp->ref) <= 1e-4) tp->ref = tru;
                }
                if (dopK != 1.0) {
                    if (std::fabs(tru - tp->ref) > 1e-4) anyDopplerDiff = true;
                    f.delay = std::max(2.0, tp->ref + dopK * (tru - tp->ref));
                }
                if (!firstSolve && std::fabs(f.delay - tp->d0) > 0.5 * cfg.ctrlInterval * glideN && taps.size() < taps.capacity()) {
                    Tap dying = *tp;  // teleport: let the old one fade out in place, start a new one
                    dying.jumpFadeOut = true; dying.seen = true; dying.d1 = dying.d0;
                    dying.jumpFadeIn = false; dying.fadeTotal = 0; dying.fadeLeft = 0;
                    dying.glideIdx = 0; dying.glideLen = glideN;
                    for (int b = 0; b < NB; ++b) dying.g1[b] = 0.f;
                    if (coincidentOmni) std::memcpy(dying.rg1, dying.rg0, sizeof(float) * (size_t)R);
                    for (int b = 0; b < NB; ++b) { tp->g0[b] = 0.f; }
                    if (coincidentOmni) std::memcpy(tp->rg0, f.rg, sizeof(float) * (size_t)R);
                    tp->d0 = f.delay;
                    tp->jumpFadeIn = false; tp->fadeTotal = 0; tp->fadeLeft = 0;
                    taps.push_back(dying);
                    // The capacity check above guarantees push_back preserves tp.
                    tp->ref = tru;
                }
                tp->seen = true;
                tp->d1 = f.delay;
                tp->glideIdx = 0;
                tp->glideLen = glideN;
                if (coincidentOmni) std::memcpy(tp->rg1, f.rg, sizeof(float) * (size_t)R);
                if (tp->jumpFadeIn && tp->fadeTotal > 0) {
                    if (tp->fadeLeft > 0) --tp->fadeLeft;
                    const float frac = 1.f - (float)tp->fadeLeft / (float)tp->fadeTotal;
                    std::memcpy(tp->fadeTarget, f.amp, sizeof tp->fadeTarget);
                    for (int b = 0; b < NB; ++b) tp->g1[b] = f.amp[b] * frac;
                    if (tp->fadeLeft == 0) { tp->jumpFadeIn = false; tp->fadeTotal = 0; }
                } else {
                    std::memcpy(tp->g1, f.amp, sizeof(float) * NB);
                }
                if (firstSolve) {
                    tp->d0 = tp->d1;
                    std::memcpy(tp->g0, tp->g1, sizeof tp->g0);
                    if (coincidentOmni) std::memcpy(tp->rg0, tp->rg1, sizeof(float) * (size_t)R);
                    tp->glideIdx = 0; tp->glideLen = 1;
                }
            } else if (taps.size() < taps.capacity()) {
                Tap t;
                t.key = f.key; t.seen = true; t.d0 = t.d1 = f.delay; t.ref = tru;
                t.variant = f.variant;
                t.linear = linear;
                t.glideIdx = 0; t.glideLen = firstSolve ? 1 : glideN;
                std::memcpy(t.g1, f.amp, sizeof(float) * NB);
                if (firstSolve) std::memcpy(t.g0, t.g1, sizeof t.g0);
                if (coincidentOmni) {
                    std::memcpy(t.rg0, f.rg, sizeof(float) * (size_t)R);
                    std::memcpy(t.rg1, f.rg, sizeof(float) * (size_t)R);
                }
                taps.push_back(t);
            }
        }
        for (auto& t : taps)
            if (!t.seen) {
                t.d1 = t.d0; t.jumpFadeIn = false; t.fadeTotal = 0; t.fadeLeft = 0;
                for (int b = 0; b < NB; ++b) t.g1[b] = 0.f;
                if (coincidentOmni) std::memcpy(t.rg1, t.rg0, sizeof(float) * (size_t)R);
            }
        if (r == 0) {
            srcs[s]->dopplerSettling = anyDopplerDiff;
            srcs[s]->solvedEarlyG = earlyG;
        } else if (anyDopplerDiff) {
            srcs[s]->dopplerSettling = true;
        }
        if (p7Enabled) p7.spSolveTapsNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tt0).count();
    }

    template<bool Profile>
    void solveLink(int s, int r, const Transducer& src, bool jumpNow, int fadePeriods, int nextGlideLen,
                   double* occlusionSum) {
        findEarlyPaths<Profile>(s, r, src, occlusionSum);
        if (ecoE1Active) pruneEarlyPaths(s, r);
        applyEarlyPaths(s, r, jumpNow, fadePeriods, nextGlideLen, found);
    }

    void placeReceivers(const double* lst, double spread) {
        listenerReceivers(lst, rcvBase);
        containCapsulesInRoom(G(), {lst[0], lst[1], lst[2]}, rcvBase.data(), R);
        if (M == 4) {  // tetrahedron around the pickup point
            const double a = spread / std::sqrt(3.0);
            offs[0] = {a, a, a}; offs[1] = {a, -a, -a}; offs[2] = {-a, a, -a}; offs[3] = {-a, -a, a};
        } else if (M == 2) {
            offs[0] = {spread, 0, 0}; offs[1] = {-spread, 0, 0};
        }
        for (int r = 0; r < R; ++r)
            for (int k = 0; k < M; ++k) {
                Transducer& t = rcvAbs[(size_t)(r * M + k)];
                t.pos = rcvBase[(size_t)r].pos + (M > 1 ? offs[(size_t)k] : Vec3{});
                t.azimuthDeg = rcvBase[(size_t)r].azimuthDeg;
            }
        if (M > 1) containCapsulesInRoom(G(), {lst[0], lst[1], lst[2]}, rcvAbs.data(), RM);
    }

    // ---- E3d: bounded diffraction search ----
    size_t diffSlot(int s, int r, bool needClear) const { return solverLink(s, r) * 2 + (needClear ? 1 : 0); }
    void storeAnswer(DiffMemo& m, const DiffractionSearch& q, bool noMiss) {
        m.S = q.S; m.R = q.R; m.c = q.c; m.serial = earlyWorld().serial;
        m.valid = noMiss;  // an undersized scratch is reported on every call, as before
        m.found = q.found;
        if (q.found) { m.dp = q.out; m.seq = q.seq; }
        else m.seq = DiffSeq{};
    }
    // The way round the wall ends for link (s, r) at positions (S, Rp); false = none. Bounded work: see DiffMemo.
    bool queryDiffraction(int s, int r, bool needClear, Vec3 S, Vec3 Rp, DiffPath& dp) {
        DiffMemo& m = earlySolve->diffraction[diffSlot(s, r, needClear)];
        if (m.epoch != diffJumpEpoch) { m = DiffMemo{}; m.epoch = diffJumpEpoch; }
        auto exactAnswer = [&](bool f, const DiffPath& p) {
            m.want = false; m.urgent = false; m.exact = true;
            if (f) { dp = p; m.held = p; m.hold = kDiffHold; }
            else m.hold = 0;
            return f;
        };
        if (m.valid && m.serial == earlyWorld().serial && m.c == c && m.S.x == S.x && m.S.y == S.y && m.S.z == S.z
            && m.R.x == Rp.x && m.R.y == Rp.y && m.R.z == Rp.z)
            return exactAnswer(m.found, m.dp);
        // one wall end: cheap, and exact whenever it decides
        const uint64_t misses = quickScratch.capacityMisses;
        quickSearch.start(earlyGeo(), S, Rp, c, needClear, quickScratch);
        quickSearch.run(-1, true);
        diffUnitsNow += quickSearch.units;
        ++dstats.quick;
        if (quickSearch.done) {
            storeAnswer(m, quickSearch, quickScratch.capacityMisses == misses);
            return exactAnswer(quickSearch.found, quickSearch.out);
        }
        // the multi-end search is needed: request it, and follow the last answer's wall ends meanwhile
        if (!m.want) m.wantSince = diffPeriod;
        m.want = true; m.wS = S; m.wR = Rp; m.wantPeriod = diffPeriod;
        m.exact = false;
        diffPendingNow = true;
        if (m.seq.n > 0) {
            int64_t u = 0;
            DiffPath e;
            const bool ok = evalDiffSeq(earlyGeo(), S, Rp, c, needClear, m.seq, e, u);
            diffUnitsNow += u;
            ++dstats.follows;
            if (ok) { dp = e; m.held = e; m.hold = kDiffHold; return true; }
        }
        if (m.hold > 0) {  // the way followed so far has closed: fade it out unless the new answer comes first
            m.urgent = true;
            dp = m.held;
            const float f = (float)m.hold / (float)(kDiffHold + 1);
            for (int b = 0; b < NB; ++b) dp.amp[b] *= f;
            --m.hold;
            ++dstats.holdPeriods;
            return true;
        }
        return false;
    }
    // Works on the requests within the period's budget: the urgent ones (a followed way has closed) first, then the
    // longest-waiting. One search at a time; it may span many periods. Its answer is stamped with the positions it was
    // asked for; the link follows that answer's wall ends from the next period on.
    int64_t runDiffractionJobs(int64_t budget) {
        int64_t spent = 0;
        while (budget > 0) {
            if (earlySolve->jobSlot < 0) {
                int best = -1;
                for (size_t q = 0; q < earlySolve->diffraction.size(); ++q) {
                    const DiffMemo& m = earlySolve->diffraction[q];
                    if (!m.want || m.wantPeriod + (uint64_t)std::max(1, rrStrideLast) <= diffPeriod || m.epoch != diffJumpEpoch) continue;
                    if (best < 0) { best = (int)q; continue; }
                    const DiffMemo& b = earlySolve->diffraction[(size_t)best];
                    if ((m.urgent && !b.urgent) || (m.urgent == b.urgent && m.wantSince < b.wantSince)) best = (int)q;
                }
                if (best < 0) break;
                DiffMemo& m = earlySolve->diffraction[(size_t)best];
                earlySolve->job.start(earlyGeo(), m.wS, m.wR, c, (best & 1) != 0, earlySolve->scratch);
                earlySolve->jobSlot = best; earlySolve->jobMisses = earlySolve->scratch.capacityMisses; earlySolve->jobSince = m.wantSince;
                m.want = false; m.urgent = false;  // a newer request may follow while this one is worked on
                ++dstats.jobsStarted;
            }
            const int64_t before = earlySolve->job.units;
            const bool fin = earlySolve->job.run(budget);
            const int64_t used = earlySolve->job.units - before;
            budget -= used; spent += used;
            if (!fin) break;
            storeAnswer(earlySolve->diffraction[(size_t)earlySolve->jobSlot], earlySolve->job, earlySolve->scratch.capacityMisses == earlySolve->jobMisses);
            ++dstats.jobsFinished;
            dstats.maxLatencyPeriods = std::max<unsigned long long>(dstats.maxLatencyPeriods, diffPeriod - earlySolve->jobSince + 1);
            dstats.latencySumPeriods += diffPeriod - earlySolve->jobSince + 1;
            dstats.jobUnitsMax = std::max<long long>(dstats.jobUnitsMax, earlySolve->job.units);
            earlySolve->jobSlot = -1;
        }
        diffUnitsNow += spent;
        dstats.searchUnitsMax = std::max<long long>(dstats.searchUnitsMax, spent);
        return spent;
    }
    // Constructor: the initial positions are solved completely (off the audio thread), so the first periods give the same
    // answers as an unbounded search would.
    void presolveDiffraction() {
        if (!wd->sc.diffraction) return;
        double rawLst[4], lst[4];
        for (int i = 0; i < 4; ++i) rawLst[i] = params[S * 4 + i].load();
        resolvePose4(G(), wd->serial, audioLstHist, rawLst, lst);
        placeReceivers(lst, std::min(std::max(params[S * 4 + 4].load(), 0.0), 3.0));
        for (int s = 0; s < S; ++s) {
            double rawS[4], effS[4];
            for (int i = 0; i < 4; ++i) rawS[i] = params[s * 4 + i].load();
            resolvePose4(G(), wd->serial, audioSrcHist[(size_t)s], rawS, effS);
            const Vec3 sp{effS[0], effS[1], effS[2]};
            const int preRM = coincidentOmni ? 1 : RM;
            for (int r = 0; r < preRM; ++r) {
                const Vec3 rp = rcvAbs[(size_t)r].pos;
                float damp[NB];
                for (int b = 0; b < NB; ++b) damp[b] = 1.f;
                bool nc = false;
                if (transmitLeg(G(), sp, rp, -1, -1, damp)) { if (!(damp[3] < 0.5f)) continue; nc = true; }
                const uint64_t misses = earlySolve->scratch.capacityMisses;
                earlySolve->job.start(G(), sp, rp, c, nc, earlySolve->scratch);
                earlySolve->job.run(-1);
                storeAnswer(earlySolve->diffraction[diffSlot(s, r, nc)], earlySolve->job, earlySolve->scratch.capacityMisses == misses);
            }
        }
        earlySolve->jobSlot = -1;
    }

    bool bakeForAudio() const noexcept {
        return !wd->pauseBake && bakeEnabled.load(std::memory_order_relaxed);
    }

#include "state_audio.inc"
#include "state_early_audio.inc"
#include "motion_state_audio.inc"

    void startPeriod(double portalAllDb, const PortalLevelDelta* portalLevels, int portalLevelCount,
                     const DirectivityAmountOverlay* directivityAmounts) {
        VERB_PHASE(StartAccept);
        const bool ecoCfgChanged = syncEcoParams();
        const bool resetDirectivity = std::exchange(directivityResetPending, false);
        const auto directivityPoints = directivityAmounts ? directivityAmounts->points : std::uint64_t{0};
        const auto sp0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        if (p7Enabled) ++p7.startPeriodCalls;
        if(const auto* fit=freezeDecay.acquire())tailFreeze.installRoomDecay(*fit);  // copy only: fitted by the publisher
        const int mask = soloMask.load(std::memory_order_relaxed);
        for (int k = 0; k < 3; ++k) {
            const float target = (mask == 0 || (mask & (1 << k)))
                ? (k == 0 ? 1.f : reverbMix.load(std::memory_order_relaxed)) : 0.f;
            if (target != componentTarget[k]) {
                componentTarget[k] = target;
                componentRamp[k] = std::max(1, (int)std::lround(0.01 * sr));
                componentStep[k] = (target - componentGain[k]) / componentRamp[k];
            }
        }
        bool worldChanged = false;
        if (World* pw = pendingWorld.exchange(nullptr, std::memory_order_acq_rel)) {
            wd = pw;audioWorld.store(wd,std::memory_order_release);
            c = pw->c;  // temperature changes the speed of sound, humidity the air absorption
            airAmp = pw->airAmp;
            ackSerial.store(pw->serial);
            earlySolve->jobSlot = -1;  // a search in progress belongs to the old geometry
            // The world's decay was published before pendingWorld; re-install the newest bank (a copy).
            freezeDecay.acquire();
            if (const auto* fit = freezeDecay.current()) tailFreeze.installRoomDecay(*fit);
            worldChanged = true;
        }
        VERB_PHASE(StartMotionBegin);
        motionBeginPeriod(motionRequest.load(std::memory_order_acquire));
        VERB_PHASE(StartStateControl);
        if (audioStateBank || !wd->sc.stateAxes.empty()) updateStateTailControl();
        if (motionAudio) motionStateControl();
        VERB_PHASE(StartPose);
        auto* earlyBank = currentStateEarly();
        const bool reprojectEarly = motionAudio && earlyBank && ambisonicReceivers
            && (shared || wd->exteriorMotionDoor() || wd->exteriorMotionGraph()); // R080-F6: exterior openings of a graph too
        const bool projectionModeChanged = std::exchange(projectCachedEarly, reprojectEarly) != reprojectEarly;
        const unsigned earlyReady = earlyBank ? audioStateBank->ready.load(std::memory_order_acquire) : 1u;
        const unsigned earlyWorlds = earlyBank ? earlyReady & earlyBank->worldMask : 1u;
        const auto earlyGains = earlyBank ? wantedEarlyGains(*earlyBank, earlyReady) : kBaseEarlyGains;
        const unsigned earlyActive = earlyBank ? earlyKeyMask(earlyGains) : 1u;
        double rawLst[4];
        for (int i = 0; i < 4; ++i) rawLst[i] = params[S * 4 + i].load(std::memory_order_relaxed);
        const double spread = std::min(std::max(params[S * 4 + 4].load(std::memory_order_relaxed), 0.0), 3.0);
        const double earlyDb = std::min(std::max(params[S * 4 + 5].load(std::memory_order_relaxed), -60.0), 6.0);
        const uint64_t jBefore = jumpSerial.load(std::memory_order_acquire);
        if (firstSolve) audioJumpSeen = jBefore;
        bool audioJumped = (!firstSolve && jBefore != audioJumpSeen);
        if (!firstSolve && !audioJumped) {
            const double maxStep = std::max(0.5, 100.0 * cfg.ctrlInterval / sr);
            const double dl = std::hypot(std::hypot(rawLst[0] - lastRawListener[0], rawLst[1] - lastRawListener[1]), rawLst[2] - lastRawListener[2]);
            if (dl > maxStep || std::fabs(std::remainder(rawLst[3] - lastRawListener[3], 360.0)) > 45.0) audioJumped = true;
            for (int s = 0; s < S && !audioJumped; ++s) {
                double pose[4];
                for (int i = 0; i < 4; ++i) pose[i] = params[s * 4 + i].load(std::memory_order_relaxed);
                const double dp = std::hypot(std::hypot(pose[0] - srcs[s]->solvedRawPose[0], pose[1] - srcs[s]->solvedRawPose[1]), pose[2] - srcs[s]->solvedRawPose[2]);
                if (dp > maxStep || std::fabs(std::remainder(pose[3] - srcs[s]->solvedRawPose[3], 360.0)) > 45.0) audioJumped = true;
            }
            if (audioJumped) jumpSerial.fetch_add(1, std::memory_order_acq_rel);
        }
        const uint64_t jCur = audioJumped ? jumpSerial.load(std::memory_order_acquire) : audioJumpSeen;
        const int fadePeriods = std::max(1, (int)std::lround(0.030 * sr / cfg.ctrlInterval));
        if (audioJumped) {
            audioJumpSeen = jCur;
            ++diffJumpEpoch;
            earlySolve->jobSlot = -1;
            earlySolve->cursor = 0;
            earlySolve->deferred = false;
            if (earlyBank) for (auto& key : earlyBank->keys) {
                if (!key) continue;
                key->solve.jobSlot = -1;
                key->solve.cursor = 0;
                key->solve.deferred = false;
            }
            audioLstHist.reset(wd->serial);
            for (int s = 0; s < S; ++s) {
                audioSrcHist[(size_t)s].reset(wd->serial);
                srcs[s]->histMinPeriod = srcs[s]->period + 1;
                srcs[s]->fadeLeftPeriods = fadePeriods;
                srcs[s]->quiet = 0;
                srcs[s]->stillPeriods = 0;
            }
            lateGjumpLeft = 0;
            if (shared) {
                int exp = 1;
                transState.compare_exchange_strong(exp, 0, std::memory_order_acq_rel);
                const int tsNow = transState.load(std::memory_order_acquire);
                if (tsNow == 2 || tsNow == 3) {
                    handoverLegacy = true;
                    jumpHandoverAbort = true;
                }
                motionExact = false;
                if (gainMode == 2) gainMode = 1;
                if (mMid.load(std::memory_order_acquire) & 4)
                    mFront = mMid.exchange(mFront, std::memory_order_acq_rel) & 3;
            }
        }
        double lst[4];
        if (!firstSolve && !worldChanged && !audioJumped && audioLstHist.worldSerial == wd->serial
            && rawLst[0] == lastRawListener[0] && rawLst[1] == lastRawListener[1] && rawLst[2] == lastRawListener[2]) {
            lst[0] = lastListener[0]; lst[1] = lastListener[1]; lst[2] = lastListener[2]; lst[3] = rawLst[3];
        } else {
            resolvePose4(G(), wd->serial, audioLstHist, rawLst, lst);
        }
        bool lmoved = firstSolve || worldChanged || audioJumped || spread != lastSpread || earlyDb != lastEarlyDb;
        // Settings that ease towards their targets do so once per control period (fixed in stream time), so the output
        // does not depend on how the host chops the audio into blocks.
        if (shared) {
            if (lateGserial.load(std::memory_order_acquire) != lateGseen) {
                lateGseen = lateGserial.load(std::memory_order_acquire);
                const int gc = lateGcur.load(std::memory_order_acquire);
                std::memcpy(lateGlocal.data(), lateGbuf[(size_t)gc].data(), sizeof(float) * lateGlocal.size());
                std::copy(lateGlocal.begin(),lateGlocal.end(),bakeReferenceGain.begin());
                audioEpoch.store(lateGepoch[(size_t)gc], std::memory_order_release);
                std::copy(bakeNormBuffers[(size_t)gc].begin(),bakeNormBuffers[(size_t)gc].end(),bakeAudioNorm.begin());
                std::copy(bakeRefPoseBuffers[(size_t)gc].begin(),bakeRefPoseBuffers[(size_t)gc].end(),bakeAudioRefPose.begin());
                lateGtarget = lateGlocal.data();
                gainMode = 0; motionExact = false;
                if(transState.load(std::memory_order_relaxed)==3)handoverLegacy=true;
                const uint64_t gJ = lateGjumpSerial[(size_t)gc];
                if (gJ != 0 && gJ > audioLastJumpTag) {
                    audioLastJumpTag = gJ;
                    std::memcpy(lateGjump0.data(), lateGuse.data(), sizeof(float) * lateGjump0.size());
                    lateGjumpTotal = fadePeriods;
                    lateGjumpLeft = fadePeriods;
                }
                lateGseenPub.store(lateGseen, std::memory_order_release);
            }
            // E4a: motion targets (only for the normalization this thread is in) and the settle transition
            if (mMid.load(std::memory_order_acquire) & 4) {
                mFront = mMid.exchange(mFront, std::memory_order_acq_rel) & 3;
                if (mEpoch[(size_t)mFront] == audioEpoch.load(std::memory_order_relaxed) && mJumpSerial[(size_t)mFront] >= audioJumpSeen) {
                    std::memcpy(lateGlocal.data(), mBuf[(size_t)mFront].data(), sizeof(float) * lateGlocal.size());
                    lateGtarget = lateGlocal.data();
                    motionExact = mExact[(size_t)mFront];
                    // Exact targets feed the fresh bank; causal per-band weights bring it in.
                    // Estimates outside a settle still follow the existing slew-limited easing.
                    if (motionExact) {
                        std::memcpy(glide0.data(), lateGuse.data(), sizeof(float) * glide0.size()); glideAt=0;glideN=1;gainMode=2;
                        const int minSteps = std::max(1, (int)std::ceil(.5 * sr / cfg.ctrlInterval));
                        for(size_t i=0;i<glide0.size();++i) {
                            if (lateGlocal[i] == glide0[i]) {
                                glideSteps[i] = minSteps;
                            } else {
                                const double mismatch=std::abs(20.*std::log10(std::max(1e-12f,lateGlocal[i])/std::max(1e-12f,glide0[i])));
                                glideSteps[i]=std::max(1,(int)std::ceil(std::clamp(.5+mismatch/24.,.5,.75)*sr/cfg.ctrlInterval));
                            }
                            glideN=std::max(glideN,glideSteps[i]);
                        }
                    }
                    else gainMode = 1;
                    stAccepted.fetch_add(1, std::memory_order_relaxed);
                }
            }
            if (wd->pauseBake) {
                if (bakeSharedApplied && !motionExact && transState.load() == 0) {
                    std::copy(bakeReferenceGain.begin(), bakeReferenceGain.end(), lateGlocal.begin());
                    lateGtarget = lateGlocal.data();
                    gainMode = 1;
                }
                bakeSharedApplied = false;
                bakeAudioValid = false;
            } else if(!motionAudio && (bakeEnabled.load(std::memory_order_relaxed)||bakeSharedApplied))bakeAudioStep(audioJumped);
            if (!audioStateReplacement && (stateMixAllowed || (!stateFrom && !stateTo))
                && transState.load(std::memory_order_acquire) == 1) {
                for (int row = 0; row < groupRows; ++row) {
                    TailConv& t = *sconv[(size_t)row];
                    t.hoSlot=trans.slotH[(size_t)t.bakeSource]; t.hoAge=0;t.inputStart=gcount;t.inputFadeBlocks=trans.fadeBlocks;t.cAA=t.cBB=t.cAB=0;
                    // Keep the old IR/bank. The fresh bank always uses the exact new IR.
                    t.longN=0;t.longAt=0;
                }
                handoverStart=gcount;handoverLegacy=false;
                transState.store(2, std::memory_order_release);
                stTransStarted.fetch_add(1, std::memory_order_relaxed);
            }
            if (lateGtarget) {
                if (lateGjumpLeft > 0) {
                    --lateGjumpLeft;
                    const float alpha = 1.f - (float)lateGjumpLeft / (float)std::max(1, lateGjumpTotal);
                    for (size_t i = 0; i < lateGuse.size(); ++i)
                        lateGuse[i] = lateGjump0[i] + (lateGtarget[i] - lateGjump0[i]) * alpha;
                    if (lateGjumpLeft == 0) {
                        std::memcpy(lateGuse.data(), lateGtarget, sizeof(float) * lateGuse.size());
                        gainMode = 1;
                    }
                } else if (gainMode == 0)
                    for (size_t i = 0; i < lateGuse.size(); ++i) lateGuse[i] += (lateGtarget[i] - lateGuse[i]) * 0.15f;
                else if (gainMode == 2) {
                    // The new bank uses the exact target. Its per-band causal
                    // injection fades from the captured old bank, so there is no
                    // instantaneous change to the audible old response.
                    std::memcpy(lateGuse.data(),lateGtarget,sizeof(float)*lateGuse.size());
                    glideAt=glideN;gainMode=1;
                } else
                    // following a move: the same easing, but never faster than motionSlewDbPerSec, and ending exactly
                    for (size_t i = 0; i < lateGuse.size(); ++i) {
                        const float tg = lateGtarget[i], u = lateGuse[i];
                        float v = u + (tg - u) * 0.15f;
                        v = std::min(std::max(v, u * slewDn), std::max(u * slewUp, u + 2e-4f));
                        if (std::fabs(tg - v) <= 1e-5f * tg + 1e-9f) v = tg;
                        lateGuse[i] = v;
                    }
            }
            if (audioStateBank) updateStateFeed();
            // Fixed control-period interpolation keeps work bounded and independent
            // of host block boundaries. No transcendental functions in the feed loop.
            if (jumpHandoverAbort) {
                for(int r=0;r<R;++r)if(sconv[r]->hoSlot>=0)for(int s=0;s<S;++s)for(int b=0;b<7;++b) {
                    const size_t i=((size_t)r*S+s)*8+b;
                    feedA0[i] = stateFeed ? stateFeed[i] : lateGuse[i];
                    feedAd[i] = stateFeedMoving ? stateFeedDelta[i] : 0.f;
                    feedB0[i]=0.f;feedBd[i]=0.f;
                }
            } else {
                const uint64_t elapsedPeriods = (gcount >= handoverStart) ? (gcount - handoverStart) : 0;
                const float invCtrl = 1.f / (float)std::max(1, cfg.ctrlInterval - 1);
                for (int r = 0; r < R; ++r) {
                    if (sconv[(size_t)r]->hoSlot < 0) continue;
                    const auto& bandRho = sconv[(size_t)r]->bandRho;
                    for (int b = 0; b < 7; ++b) {
                        const float rho = bandRho[(size_t)b];
                        const float cmulRB = trans.cmul[(size_t)r * 8 + b];
                        int minSteps = std::numeric_limits<int>::max();
                        for (int s = 0; s < S; ++s) {
                            const int st = glideSteps[((size_t)r * S + s) * 8 + b];
                            if (st < minSteps) minSteps = st;
                        }
                        uint8_t stepHit[256] = {};
                        float stepC[256][4];
                        int cachedSteps = -1;
                        float cA0 = 0.f, cA1 = 0.f, cN0 = 0.f, cN1 = 0.f;
                        for (int s = 0; s < S; ++s) {
                            const size_t i = ((size_t)r * S + s) * 8 + b;
                            const float g = handoverLegacy ? lateGuse[i] : (motionExact ? trans.gNew[i] : lateGuse[i] * cmulRB);
                            const int steps = glideSteps[i];
                            if (handoverLegacy || elapsedPeriods >= (uint64_t)steps * (uint64_t)cfg.ctrlInterval) {
                                feedA0[i] = 0.f; feedAd[i] = 0.f;
                                feedB0[i] = g;   feedBd[i] = 0.f;
                                continue;
                            }
                            const int off = steps - minSteps;
                            if (off >= 0 && off < 256) {
                                if (!stepHit[off]) {
                                    const double denom = (double)steps * (double)cfg.ctrlInterval;
                                    for (int endpoint = 0; endpoint < 2; ++endpoint) {
                                        const double u = std::clamp(double(gcount + (uint64_t)(endpoint * (cfg.ctrlInterval - 1)) - handoverStart) / denom, 0., 1.);
                                        const float w = (float)(.5 - .5 * std::cos(kPi * u));
                                        const float norm = std::pow((1.f - w) * (1.f - w) + w * w + 2.f * rho * w * (1.f - w), -.28f);
                                        if (endpoint == 0) { stepC[off][0] = norm * (1.f - w); stepC[off][2] = norm * w; }
                                        else               { stepC[off][1] = norm * (1.f - w); stepC[off][3] = norm * w; }
                                    }
                                    stepHit[off] = 1;
                                }
                                cA0 = stepC[off][0]; cA1 = stepC[off][1]; cN0 = stepC[off][2]; cN1 = stepC[off][3];
                            } else if (steps != cachedSteps) {
                                cachedSteps = steps;
                                const double denom = (double)steps * (double)cfg.ctrlInterval;
                                for (int endpoint = 0; endpoint < 2; ++endpoint) {
                                    const double u = std::clamp(double(gcount + (uint64_t)(endpoint * (cfg.ctrlInterval - 1)) - handoverStart) / denom, 0., 1.);
                                    const float w = (float)(.5 - .5 * std::cos(kPi * u));
                                    const float norm = std::pow((1.f - w) * (1.f - w) + w * w + 2.f * rho * w * (1.f - w), -.28f);
                                    if (endpoint == 0) { cA0 = norm * (1.f - w); cN0 = norm * w; }
                                    else               { cA1 = norm * (1.f - w); cN1 = norm * w; }
                                }
                            }
                            if (stateFeed) {
                                const float step = stateFeedMoving ? stateFeedDelta[i] : 0.f;
                                const float from = stateFeed[i] + step;
                                const float to = from + step * (cfg.ctrlInterval - 1);
                                feedA0[i] = from * cA0; feedAd[i] = (to * cA1 - feedA0[i]) * invCtrl;
                                feedB0[i] = from * cN0; feedBd[i] = (to * cN1 - feedB0[i]) * invCtrl;
                            } else {
                                const float a0 = glide0[i] * cA0, a1 = glide0[i] * cA1;
                                const float n0 = g * cN0,         n1 = g * cN1;
                                feedA0[i] = a0; feedAd[i] = (a1 - a0) * invCtrl;
                                feedB0[i] = n0; feedBd[i] = (n1 - n0) * invCtrl;
                            }
                        }
                    }
                }
            }
        }
        if(!shared && !motionAudio && bakeForAudio())bakeAudioStep(audioJumped);
        else if(!shared){bakeAudioValid=false;passOff.store(false,std::memory_order_relaxed);std::fill(bakeAudioSourceValid.begin(),bakeAudioSourceValid.end(),0);}
        {
            const float gt = (float)std::min(std::max(params[S * 4 + 6].load(std::memory_order_relaxed), 0.0), 1.0);
            diffG += (gt - diffG) * 0.2f;
            if (diffG < 1e-3f && gt == 0.f) diffG = 0.f;
        }
        tailGa = tailGb;
        tailGb += ((float)std::pow(10.0, std::min(std::max(params[S * 5 + 8].load(std::memory_order_relaxed), -60.0), 12.0) / 20.0) - tailGb) * 0.3f;
        const double targetDoppler=std::min(std::max(params[S * 4 + 7].load(std::memory_order_relaxed), 0.0), 2.0);
        // A mode change also changes the reference-delay mixture. Ease that
        // coefficient in stream time, rather than adding a sudden phase slew.
        dopK=firstSolve?targetDoppler:dopK+(targetDoppler-dopK)*(1.-std::exp(-cfg.ctrlInterval/(.02*sr)));
        if(std::abs(dopK-targetDoppler)<1e-9)dopK=targetDoppler;
        dopA = 1.0 - std::exp(-(double)cfg.ctrlInterval / sr / 10.0);
        const double targetEarly=std::pow(10.0,earlyDb/20.0);
        if(earlyG!=targetEarly) {
            earlyG=firstSolve?targetEarly:earlyG+(targetEarly-earlyG)*(1.-std::exp(-cfg.ctrlInterval/(.02*sr)));
            if(std::abs(earlyG-targetEarly)<1e-9)earlyG=targetEarly;
        }
        const bool earlyChanged = (!firstSolve && earlyG != lastEarlyG);
        lastEarlyG = earlyG;
        lastEarlyDb=earlyDb;
        for (int i = 0; i < 3; ++i) lmoved |= lst[i] != lastListener[i];
        const bool listenerYawChanged = lst[3] != lastListener[3];
        const bool earlyGeometryMoved = lmoved || projectionModeChanged || (listenerYawChanged && !projectCachedEarly);
        lmoved = earlyGeometryMoved || listenerYawChanged;
        lmovedNow = lmoved;
        if (!firstSolve) for(int i=0;i<4;++i) if(lst[i]!=lastListener[i]) autoMovingUntil.store(gcount+(uint64_t)(.4*sr),std::memory_order_relaxed);
        for (int i = 0; i < 4; ++i) lastRawListener[i] = rawLst[i];
        const bool receiverSpreadChanged = M > 1 && spread != lastSpread;
        if (lmoved) {
            if (earlyGeometryMoved) placeReceivers(lst, spread);
            else for (int r = 0; r < R; ++r) {
                const size_t receiver = (size_t)r;
                rcvAbs[receiver].azimuthDeg = rcvBase[receiver].azimuthDeg = rcvLocal[receiver].azimuthDeg + lst[3];
            }
            for (int i = 0; i < 4; ++i) lastListener[i] = lst[i];
            lastSpread = spread;
        }
        const auto sp1 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        if (p7Enabled) p7.spSetupNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(sp1 - sp0).count();
        const int baseSettle = (int)(ringMask / cfg.ctrlInterval) + 2;
        const int dopSettle = (int)(50.0 * sr / cfg.ctrlInterval);
        const int effRM = coincidentOmni ? 1 : RM;
        if (occlusionPoints) {
            if (worldChanged || audioJumped || receiverSpreadChanged)
                occlusion.fill({});
            if (lmoved || occlusionReceiverCount == 0)
                findIndependentReceivers(effRM);
        }
        int dirtyCount = 0;
        unsigned earlyWork = 1;
        const auto tpPose0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        for (int s = 0; s < S; ++s) {
            Src& sp = *srcs[s];
            double rawPose[4], pose[4];
            for (int i = 0; i < 4; ++i) rawPose[i] = params[s * 4 + i].load(std::memory_order_relaxed);
            if (!firstSolve && !worldChanged && !audioJumped && audioSrcHist[(size_t)s].worldSerial == wd->serial
                && rawPose[0] == sp.solvedRawPose[0] && rawPose[1] == sp.solvedRawPose[1] && rawPose[2] == sp.solvedRawPose[2]) {
                pose[0] = sp.solvedPose[0]; pose[1] = sp.solvedPose[1]; pose[2] = sp.solvedPose[2]; pose[3] = rawPose[3];
            } else {
                resolvePose4(G(), wd->serial, audioSrcHist[(size_t)s], rawPose, pose);
            }
            Vec3 pnow{pose[0], pose[1], pose[2]};
            const Vec3 prevHist = sp.hist[sp.period & (kHist - 1)];
            if (pnow.x != prevHist.x || pnow.y != prevHist.y || pnow.z != prevHist.z) sp.stillPeriods = 0;
            else if (sp.stillPeriods < (int)kHist) ++sp.stillPeriods;
            ++sp.period;
            sp.hist[sp.period & (kHist - 1)] = pnow;
            const auto& state = sp.directivityState.audioRead();
            const double pat = state.fixedPattern ? state.pattern : std::min(std::max(params[S*4+8+s].load(std::memory_order_relaxed), 0.0), 1.0);
            const auto* curDir = state.profile.get();
            const double curAmt = state.amount;
            const bool hasDirectivityTarget = curDir && directivityPoints && s < DirectivityAmountOverlay::maxPoints
                && (directivityPoints & (std::uint64_t{1} << s));
            auto& q = sp.directivityMultiplier;
            if (resetDirectivity || !curDir) q = 1.0;
            if (hasDirectivityTarget || q != 1.0) {
                const double target = hasDirectivityTarget ? directivityAmounts->amount[(size_t)s] : 1.0;
                const double step = cfg.ctrlInterval / (0.02 * sr);
                q = std::abs(target - q) <= step ? target : q + std::copysign(step, target - q);
            }
            const bool overlayChanged = curDir && (q != 1.0 || sp.solvedWithDirectivityOverlay)
                && (q == 1.0 ? curAmt : curAmt * q) != sp.solvedAmount;
            const double curAimAz = state.aimAzDeg, curAimEl = state.aimElDeg, curAimRoll = state.aimRollDeg;
            bool changed = earlyGeometryMoved || firstSolve || worldChanged || audioJumped || (dopK != lastDopK && sp.dopplerSettling) || pat != sp.solvedPattern
                || curDir != sp.solvedDirectivity
                || (curDir != nullptr && (curAmt != sp.lastBaseAmount || curAimAz != sp.solvedAimAz || curAimEl != sp.solvedAimEl || curAimRoll != sp.solvedAimRoll));
            sp.solvedPattern = pat;
            sp.solvedDirectivity = curDir;
            sp.lastBaseAmount = curAmt;
            sp.solvedAimAz = curAimAz;
            sp.solvedAimEl = curAimEl;
            sp.solvedAimRoll = curAimRoll;
            spPatCache[(size_t)s] = pat;
            spAmtCache[(size_t)s] = curAmt;
            spAimAzCache[(size_t)s] = curAimAz;
            spAimElCache[(size_t)s] = curAimEl;
            spAimRollCache[(size_t)s] = curAimRoll;
            spDirCache[(size_t)s] = curDir;
            spPnowCache[(size_t)s] = pnow;
            for (int i = 0; i < 4; ++i) if(pose[i]!=sp.solvedPose[i]) {changed=true; if(!firstSolve)autoMovingUntil.store(gcount+(uint64_t)(.4*sr),std::memory_order_relaxed);}
            if ((changed || overlayChanged) && !firstSolve) ++sp.earlyEpoch;
            if (changed) { sp.quiet = 0; sp.pendingSolve = true; }
            else if (overlayChanged) sp.pendingSolve = true;
            else if (!sp.pendingSolve && sp.quiet < (1 << 30)) ++sp.quiet;
            if (ecoCfgChanged && !firstSolve) { sp.pendingSolve = true; sp.quiet = 0; }
            if (earlyBank) {
                const unsigned warm = earlyWorlds & ~earlyBank->settledMasks[(size_t)s];
                earlyWork |= warm | earlyActive;
                if (warm || (earlyGains != sp.stateEarlyApplied && earlyPoseNeedsSolve(*earlyBank, s, earlyActive)))
                    sp.pendingSolve = true;
            } else if (audioStateBank && sp.stateEarlyApplied != kBaseEarlyGains) {
                sp.pendingSolve = true;
            }
            for (int i = 0; i < 4; ++i) { sp.solvedPose[i] = pose[i]; sp.solvedRawPose[i] = rawPose[i]; }
            const int srcSettle = baseSettle + ((dopK != 1.0 && sp.dopplerSettling) ? dopSettle : 0);
            const bool want = sp.pendingSolve || (sp.quiet <= srcSettle) || (sp.fadeLeftPeriods > 0);
            spNeedSolve[(size_t)s] = want ? 1 : 0;
            spDoSolve[(size_t)s] = 0;
            if (want) ++dirtyCount;
        }
        if (motionAudio) {
            if (audioJumped || worldChanged || resetDirectivity) {
                for (auto& fields : motionFields) fields.listenerValid = false;
            }
            motionPeriod({lst[0], lst[1], lst[2]});
        }
        VERB_PHASE(StartEarlySolve);
        const int rrStride = (S <= 4) ? 1 : (S <= 20 ? 4 : 6);
        rrStrideLast = rrStride;
        const bool forceAll = firstSolve || worldChanged || audioJumped || (rrStride == 1);
        const int rrBatch = forceAll ? S : std::max(1, (S + rrStride - 1) / rrStride);
        const int nextGlideLen = forceAll ? 1 : std::max(1, (dirtyCount + rrBatch - 1) / rrBatch);
        int rrPicked = 0;
        int rrLast = rrCursor;
        for (int s = 0; s < S; ++s) {
            if (spNeedSolve[(size_t)s] && (forceAll || srcs[s]->fadeLeftPeriods > 0)) {
                spDoSolve[(size_t)s] = 1;
            }
        }
        if (!forceAll && dirtyCount > 0) {
            for (int k = 0; k < S && rrPicked < rrBatch; ++k) {
                const int s = (rrCursor + k) % S;
                if (!spNeedSolve[(size_t)s] || spDoSolve[(size_t)s]) continue;
                spDoSolve[(size_t)s] = 1;
                ++rrPicked;
                rrLast = s;
            }
            if (rrPicked > 0) rrCursor = (rrLast + 1) % S;
        }
        if (p7Enabled) p7.spPoseNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tpPose0).count();
        int solverCount = 1;
        for (int k = 1; k < kMaxStateKeys; ++k) solverCount += (earlyWork & (1u << k)) != 0;
        earlySoftLimit = diffBudget / (8 * solverCount);
        unsigned searched = 1;
        for (int s = 0; s < S; ++s) {
            Src& sp = *srcs[s];
            auto* tracked = (occlusionPoints && s < kDirectOcclusionPoints &&
                             (occlusionPoints & (std::uint64_t{1} << s))) ? &occlusion[(size_t)s] : nullptr;
            const auto& gains = earlyGains;
            const unsigned active = earlyActive;
            if (!spDoSolve[(size_t)s]) {
                if (earlyBank && (earlyBank->pathMasks[(size_t)s] & active) == active) {
                    if (gains != sp.stateEarlyApplied || (projectCachedEarly && listenerYawChanged)) {
                        applyStateEarlySource(*earlyBank, s, effRM, gains, false, fadePeriods, 1, tracked);
                        continue;
                    }
                    if (tracked && !tracked->valid) *tracked = stateEarlyOcclusion(*earlyBank, s, effRM, gains);
                }
                if (tracked && !tracked->valid)
                    *tracked = measureDirectOcclusion(spPnowCache[(size_t)s], effRM);
                const bool rescaleEarly = (earlyChanged || sp.solvedEarlyG != earlyG) && sp.solvedEarlyG > 0.0;
                const float earlyRatio = rescaleEarly ? (float)(earlyG / sp.solvedEarlyG) : 1.f;
                for (int r = 0; r < effRM; ++r)
                    for (auto& t : links[(size_t)s * RM + r]) {
                        if (t.glideIdx + 1 < t.glideLen) {
                            ++t.glideIdx;
                        } else {
                            t.d0 = t.d1;
                            std::memcpy(t.g0, t.g1, sizeof t.g0);
                            if (coincidentOmni) std::memcpy(t.rg0, t.rg1, sizeof(float) * (size_t)R);
                            t.glideIdx = 0;
                            t.glideLen = 1;
                        }
                        if (rescaleEarly && t.key != 0 && t.key != kDiffKey && !t.jumpFadeOut && t.seen) {
                            if (t.glideIdx > 0 && t.glideIdx < t.glideLen) {
                                const float ff = (float)t.glideIdx / (float)std::max(1, t.glideLen);
                                for (int b = 0; b < NB; ++b) t.g0[b] = t.g0[b] + (t.g1[b] - t.g0[b]) * ff;
                                if (coincidentOmni) {
                                    for (int ch = 0; ch < R; ++ch) t.rg0[ch] = t.rg0[ch] + (t.rg1[ch] - t.rg0[ch]) * ff;
                                }
                                t.glideIdx = 0;
                                t.glideLen = 1;
                            }
                            for (int b = 0; b < NB; ++b) {
                                t.g1[b] *= earlyRatio;
                                if (t.jumpFadeIn) t.fadeTarget[b] *= earlyRatio;
                            }
                        }
                    }
                if (rescaleEarly) sp.solvedEarlyG = earlyG;
                if (p7Enabled) ++p7.spSourceSkips;
                continue;
            }
            if (p7Enabled) ++p7.spSourceSolves;
            sp.pendingSolve = false;
            const int srcGlideLen = (forceAll || sp.fadeLeftPeriods > 0) ? 1 : nextGlideLen;
            if (sp.fadeLeftPeriods > 0) --sp.fadeLeftPeriods;
            // Acoustic fields only: a long source name must never allocate here.
            Transducer st;
            st.elevationDeg=sp.t.elevationDeg;st.patternHf=sp.t.patternHf;st.gainDb=sp.t.gainDb;
            st.pattern = spPatCache[(size_t)s];
            st.instrumentAmount = spAmtCache[(size_t)s];
            const double q = sp.directivityMultiplier;
            if (q != 1.0) st.instrumentAmount *= q;
            st.aimAzDeg = spAimAzCache[(size_t)s];
            st.aimElDeg = spAimElCache[(size_t)s];
            st.aimRollDeg = spAimRollCache[(size_t)s];
            st.directivityView = spDirCache[(size_t)s];
            st.pos = spPnowCache[(size_t)s];
            st.azimuthDeg = sp.solvedPose[3];
            const auto tb0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            if (!buildImages(st.pos)) nodes.resize(1);
            if (p7Enabled) p7.spBuildImagesNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tb0).count();
            diffPendingNow = false;
            double sumT2 = 0.0;
            auto* occlusionSum = tracked ? &sumT2 : nullptr;
            if (earlyBank) {
                const unsigned solveMask = (earlyWorlds & ~earlyBank->settledMasks[(size_t)s]) | active;
                solveStateEarlySource(*earlyBank, s, effRM, st, solveMask, gains, audioJumped, fadePeriods,
                                      srcGlideLen, tracked);
                searched |= solveMask;
            } else if (st.directivityView) {
                for (int r = 0; r < effRM; ++r) solveLink<true>(s, r, st, audioJumped, fadePeriods, srcGlideLen, occlusionSum);
            } else {
                for (int r = 0; r < effRM; ++r) solveLink<false>(s, r, st, audioJumped, fadePeriods, srcGlideLen, occlusionSum);
            }
            sp.solvedAmount = st.instrumentAmount;
            sp.solvedWithDirectivityOverlay = q != 1.0;
            if (!earlyBank) {
                sp.stateEarlyApplied = kBaseEarlyGains;
                if (tracked) *tracked = {sumT2, occlusionReceiverCount, occlusionReceiverCount > 0};
            }
            if (diffPendingNow) { sp.quiet = 0; sp.pendingSolve = true; }  // an answer is still being searched for: keep solving this source
        }
        const auto tdj0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        const int64_t softTotal = finishEarlySolveJobs(earlyBank, searched);
        if (p7Enabled) p7.spDiffJobsNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tdj0).count();
        ++diffPeriod;
        ++dstats.periods;
        dstats.softActualUnitsLast=softTotal;
        dstats.softActualUnitsMax=std::max<long long>(dstats.softActualUnitsMax,softTotal);
        dstats.softEvaluations+=softEvals;dstats.softCacheHits+=softHits;
        softEvals=softHits=0;
        dstats.softEdgeUnitsLast=softEdgeUnitsNow;
        dstats.softEdgeUnitsMax=std::max<long long>(dstats.softEdgeUnitsMax,softEdgeUnitsNow);
        softEdgeUnitsNow=0;
        dstats.unitsLast = diffUnitsNow;
        dstats.unitsMax = std::max<long long>(dstats.unitsMax, diffUnitsNow);
        dstats.unitsTotal += (unsigned long long)diffUnitsNow;
        diffUnitsNow = 0;
        portalPeriod(lst, portalAllDb, portalLevels, portalLevelCount);
        firstSolve = false;
        lastDopK = dopK;
        if (p7Enabled) p7.startPeriodTotalNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - sp0).count();
    }

    void endPeriod() {
        tapsActive = 0;
        if (coincidentOmni) {
            for (int s = 0; s < S; ++s) {
                auto& l = links[(size_t)s * RM];
                for (size_t i = 0; i < l.size();) {
                    Tap& t = l[i];
                    float m = 0;
                    for (int b = 0; b < NB; ++b) m = std::max(m, std::fabs(t.g1[b]));
                    if (m == 0.f && t.glideIdx + 1 >= t.glideLen) { l[i] = l.back(); l.pop_back(); }
                    else ++i;
                }
                tapsActive += (int)l.size() * R;
            }
            return;
        }
        for (auto& l : links) {
            for (size_t i = 0; i < l.size();) {
                Tap& t = l[i];
                float m = 0;
                for (int b = 0; b < NB; ++b) m = std::max(m, std::fabs(t.g1[b]));
                if (m == 0.f && t.glideIdx + 1 >= t.glideLen) { l[i] = l.back(); l.pop_back(); }
                else ++i;
            }
            tapsActive += (int)l.size();
        }
    }

    // Early-reflection sum of receiver r: keep its history, and (amount > 0) decorrelate it with the channel's
    // velvet-noise FIR (energy ~ preserved: pulses have amplitude 1/sqrt(N)); amount crossfades dry -> decorrelated.
    void diffuse(int r, int row, float* x, int m, float amount) {
        float* h = &vHist[(size_t)row * (vMask + 1)];
        for (int j = 0; j < m; ++j) h[(gcount + (uint64_t)j) & vMask] = x[j];
        if (amount <= 0.f) return;
        const int* pos = &vPos[(size_t)r * kVelvetN];
        const float* sgn = &vSgn[(size_t)r * kVelvetN];
        const float norm = 1.f / std::sqrt((float)kVelvetN);
        const float cd_ = std::cos(amount * 1.57079633f) , sd_ = std::sin(amount * 1.57079633f) * norm;  // equal-power crossfade
        int j = 0;
       #if VERB_REQUIRE_AVX2
        const __m256 vcd = _mm256_set1_ps(cd_), vsd = _mm256_set1_ps(sd_);
        for (; j + 8 <= m; j += 8) {
            const uint64_t t0 = gcount + (uint64_t)j;
            __m256 vy = _mm256_setzero_ps();
            for (int k = 0; k < kVelvetN; ++k) {
                const size_t idx0 = (size_t)(t0 - (uint64_t)pos[k]) & vMask;
                const __m256 vs = _mm256_set1_ps(sgn[k]);
                __m256 vh;
                if (idx0 + 8 <= vMask + 1) {
                    vh = _mm256_loadu_ps(h + idx0);
                } else {
                    alignas(32) float tmp[8];
                    for (int lane = 0; lane < 8; ++lane) tmp[lane] = h[(idx0 + (size_t)lane) & vMask];
                    vh = _mm256_load_ps(tmp);
                }
                vy = _mm256_add_ps(vy, _mm256_mul_ps(vs, vh));
            }
            const __m256 vx = _mm256_loadu_ps(x + j);
            _mm256_storeu_ps(x + j, _mm256_add_ps(_mm256_mul_ps(vcd, vx), _mm256_mul_ps(vsd, vy)));
        }
       #endif
        for (; j < m; ++j) {
            const uint64_t t = gcount + (uint64_t)j;
            float y = 0.f;
            for (int k = 0; k < kVelvetN; ++k) y += sgn[k] * h[(t - (uint64_t)pos[k]) & vMask];
            x[j] = cd_ * x[j] + sd_ * y;
        }
    }

    static inline int64_t floorToI64(double x) noexcept {
       #if VERB_REQUIRE_AVX2
        const __m128d v = _mm_set_sd(x);
        return _mm_cvttsd_si64(_mm_floor_sd(v, v));
       #else
        return (int64_t)std::floor(x);
       #endif
    }

    static inline int64_t floorPosAndFrac(double pos, float& fracOut) noexcept {
       #if VERB_REQUIRE_AVX2
        const __m128d vp = _mm_set_sd(pos);
        const __m128d vf = _mm_floor_sd(vp, vp);
        fracOut = _mm_cvtss_f32(_mm_cvtsd_ss(_mm_setzero_ps(), _mm_sub_sd(vp, vf)));
        return _mm_cvttsd_si64(vf);
       #else
        const double fl = std::floor(pos);
        fracOut = (float)(pos - fl);
        return (int64_t)fl;
       #endif
    }

    static float foldFrame(const float* g, const float* fr) {
        return g[0]*fr[0]+g[1]*fr[1]+g[2]*fr[2]+g[3]*fr[3]+g[4]*fr[4]+g[5]*fr[5]+g[6]*fr[6];
    }

    template<bool dual>
    void foldFrames(const float* g0, const float* g1, const float* ring, int64_t begin, int count, float* s0, float* s1) const {
        int u = 0;
       #if VERB_REQUIRE_AVX2
        const size_t idx0 = (size_t)begin & ringMask;
        if (idx0 + (size_t)count <= ringMask + 1) {
            const __m256 vg0 = _mm256_loadu_ps(g0);
            const __m256 vg1 = dual ? _mm256_loadu_ps(g1) : _mm256_setzero_ps();
            const float* fr = ring + idx0 * 8;
            for (; u + 4 <= count; u += 4, fr += 32) {
                const __m256 f0 = _mm256_loadu_ps(fr);
                const __m256 f1 = _mm256_loadu_ps(fr + 8);
                const __m256 f2 = _mm256_loadu_ps(fr + 16);
                const __m256 f3 = _mm256_loadu_ps(fr + 24);
                const __m256 h01 = _mm256_hadd_ps(_mm256_mul_ps(vg0, f0), _mm256_mul_ps(vg0, f1));
                const __m256 h23 = _mm256_hadd_ps(_mm256_mul_ps(vg0, f2), _mm256_mul_ps(vg0, f3));
                const __m256 s0v = _mm256_hadd_ps(h01, h23);
                _mm_storeu_ps(s0 + u, _mm_add_ps(_mm256_castps256_ps128(s0v), _mm256_extractf128_ps(s0v, 1)));
                if constexpr (dual) {
                    const __m256 d01 = _mm256_hadd_ps(_mm256_mul_ps(vg1, f0), _mm256_mul_ps(vg1, f1));
                    const __m256 d23 = _mm256_hadd_ps(_mm256_mul_ps(vg1, f2), _mm256_mul_ps(vg1, f3));
                    const __m256 s1v = _mm256_hadd_ps(d01, d23);
                    _mm_storeu_ps(s1 + u, _mm_add_ps(_mm256_castps256_ps128(s1v), _mm256_extractf128_ps(s1v, 1)));
                }
            }
        }
       #endif
        for (; u < count; ++u) {
            const float* fr = ring + (((size_t)(begin + u) & ringMask) * 8);
            s0[u] = foldFrame(g0, fr);
            if constexpr (dual) s1[u] = foldFrame(g1, fr);
        }
    }

    void foldFramesLinearAdd(const float* g, const float* ring, int64_t begin, int count, float w0, float w1, float* dst) const {
        int u = 0;
       #if VERB_REQUIRE_AVX2
        const size_t idx0 = (size_t)begin & ringMask;
        if (count > 0 && idx0 + (size_t)count + 1 <= ringMask + 1) {
            const __m256 vg = _mm256_loadu_ps(g);
            const __m128 vw0 = _mm_set1_ps(w0);
            const __m128 vw1 = _mm_set1_ps(w1);
            const float* fr = ring + idx0 * 8;
            __m128 prevVec = _mm_set1_ps(foldFrame(g, fr));
            fr += 8;
            for (; u + 4 <= count; u += 4, fr += 32) {
                const __m256 f0 = _mm256_loadu_ps(fr);
                const __m256 f1 = _mm256_loadu_ps(fr + 8);
                const __m256 f2 = _mm256_loadu_ps(fr + 16);
                const __m256 f3 = _mm256_loadu_ps(fr + 24);
                const __m256 h01 = _mm256_hadd_ps(_mm256_mul_ps(vg, f0), _mm256_mul_ps(vg, f1));
                const __m256 h23 = _mm256_hadd_ps(_mm256_mul_ps(vg, f2), _mm256_mul_ps(vg, f3));
                const __m256 sv = _mm256_hadd_ps(h01, h23);
                const __m128 cur4 = _mm_add_ps(_mm256_castps256_ps128(sv), _mm256_extractf128_ps(sv, 1));
                const __m128 left4 = _mm_castsi128_ps(_mm_alignr_epi8(_mm_castps_si128(cur4), _mm_castps_si128(prevVec), 12));
                const __m128 interp4 = _mm_add_ps(_mm_mul_ps(vw0, left4), _mm_mul_ps(vw1, cur4));
                _mm_storeu_ps(dst + u, _mm_add_ps(_mm_loadu_ps(dst + u), interp4));
                prevVec = cur4;
            }
        }
       #endif
        if (u < count) {
            float prevS = foldFrame(g, ring + (((size_t)(begin + u) & ringMask) * 8));
            for (; u < count; ++u) {
                const float curS = foldFrame(g, ring + (((size_t)(begin + u + 1) & ringMask) * 8));
                dst[u] += w0 * prevS + w1 * curS;
                prevS = curS;
            }
        }
    }

    // Direct-path taps (key 0) accumulate into `out`, reflections into `early`.
    void renderTaps(int s, int r, int ph, int m, float* out, float* early) {
        Src& sp = *srcs[s];
        const float* ring = sp.ring.data();
        const float invCtrl = 1.f / cfg.ctrlInterval;
        const double gcountD = (double)(int64_t)gcount;
        const double gcountEndD = (double)(int64_t)(gcount + m - 1);
       #if VERB_REQUIRE_AVX2
        const __m256 vAbsMask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
        const __m256 vGainThresh = _mm256_set1_ps(3e-5f);
       #endif
        for (const Tap& t : links[(size_t)s * RM + r]) {
           #if VERB_REQUIRE_AVX2
            const __m256 vg0 = _mm256_loadu_ps(t.g0);
            const __m256 vg1 = _mm256_loadu_ps(t.g1);
            const __m256 vmax = _mm256_max_ps(_mm256_and_ps(vg0, vAbsMask), _mm256_and_ps(vg1, vAbsMask));
            if (_mm256_movemask_ps(_mm256_cmp_ps(vmax, vGainThresh, _CMP_GE_OQ)) == 0) {
                if (p7Enabled) ++p7.tapsSkipped;
                continue;
            }
            const bool gainsStat = (_mm256_movemask_ps(_mm256_cmp_ps(vg0, vg1, _CMP_EQ_OQ)) == 0xFF);
           #else
            float gmax = 0; bool gainsStat = true;
            for (int k = 0; k < NB; ++k) {
                gmax = std::max(gmax, std::max(std::fabs(t.g0[k]), std::fabs(t.g1[k])));
                gainsStat = gainsStat && t.g0[k] == t.g1[k];
            }
            if (gmax < 3e-5f) { if (p7Enabled) ++p7.tapsSkipped; continue; }  // below -90 dB: inaudible, not worth rendering
           #endif
            float* const dst = (t.key == 0 || t.key == kDiffKey) ? out : early;
            const bool constDelay = (t.d0 == t.d1);
            // The band gains do not depend on the interpolation phase, so each frame is first folded into ONE value
            // (7 products), and the 4-point interpolation then runs on those values: ~3x cheaper than weighting
            // all 7 bands of 4 frames per output sample.
            if (constDelay && gainsStat) {
                if (p7Enabled) ++p7.tapsStat;
                // constant delay and gains for the whole period: fractional position and weights are constant
                float f;
                const int64_t i00 = floorPosAndFrac(gcountD - t.d1, f);
                if (t.linear) {
                    foldFramesLinearAdd(t.g1, ring, i00, m, 1.f - f, f, dst);
                    continue;
                }
                const float f2 = f * f, f3 = f2 * f;
                const float w0 = -0.5f * f3 + f2 - 0.5f * f, w1 = 1.5f * f3 - 2.5f * f2 + 1.f, w2 = -1.5f * f3 + 2.f * f2 + 0.5f * f, w3 = 0.5f * f3 - 0.5f * f2;
                float* sb = sbA.data();
                foldFrames<false>(t.g1, nullptr, ring, i00 - 1, m + 3, sb, nullptr);
                int j = 0;
               #if VERB_REQUIRE_AVX2
                const __m256 vw0 = _mm256_set1_ps(w0), vw1 = _mm256_set1_ps(w1), vw2 = _mm256_set1_ps(w2), vw3 = _mm256_set1_ps(w3);
                for (; j + 8 <= m; j += 8) {
                    __m256 v = _mm256_mul_ps(vw0, _mm256_loadu_ps(sb + j));
                    v = _mm256_add_ps(v, _mm256_mul_ps(vw1, _mm256_loadu_ps(sb + j + 1)));
                    v = _mm256_add_ps(v, _mm256_mul_ps(vw2, _mm256_loadu_ps(sb + j + 2)));
                    v = _mm256_add_ps(v, _mm256_mul_ps(vw3, _mm256_loadu_ps(sb + j + 3)));
                    _mm256_storeu_ps(dst + j, _mm256_add_ps(_mm256_loadu_ps(dst + j), v));
                }
               #endif
                for (; j < m; ++j) dst[j] += w0 * sb[j] + w1 * sb[j + 1] + w2 * sb[j + 2] + w3 * sb[j + 3];
                continue;
            }
            if (constDelay) {
                if (p7Enabled) ++p7.tapsMoving;
                const int glen = std::max(1, t.glideLen);
                const int gph = t.glideIdx * cfg.ctrlInterval + ph;
                const float invGlide = (glen == 1) ? invCtrl : (1.f / (float)(glen * cfg.ctrlInterval));
                float f;
                const int64_t i00 = floorPosAndFrac(gcountD - t.d1, f);
                if (t.linear) {
                    const float lw0 = 1.f - f, lw1 = f;
                    float* s0 = sbA.data();
                    float* s1 = sbB.data();
                    foldFrames<true>(t.g0, t.g1, ring, i00, m + 1, s0, s1);
                    int j = 0;
                   #if VERB_REQUIRE_AVX2
                    const __m256 vw0 = _mm256_set1_ps(lw0), vw1 = _mm256_set1_ps(lw1);
                    __m256 vtt = _mm256_mul_ps(_mm256_setr_ps((float)(gph + 1), (float)(gph + 2), (float)(gph + 3), (float)(gph + 4),
                                                              (float)(gph + 5), (float)(gph + 6), (float)(gph + 7), (float)(gph + 8)), _mm256_set1_ps(invGlide));
                    const __m256 vdt = _mm256_set1_ps(8.f * invGlide);
                    for (; j + 8 <= m; j += 8) {
                        const __m256 a = _mm256_add_ps(_mm256_mul_ps(vw0, _mm256_loadu_ps(s0 + j)), _mm256_mul_ps(vw1, _mm256_loadu_ps(s0 + j + 1)));
                        const __m256 b = _mm256_add_ps(_mm256_mul_ps(vw0, _mm256_loadu_ps(s1 + j)), _mm256_mul_ps(vw1, _mm256_loadu_ps(s1 + j + 1)));
                        const __m256 val = _mm256_add_ps(a, _mm256_mul_ps(vtt, _mm256_sub_ps(b, a)));
                        _mm256_storeu_ps(dst + j, _mm256_add_ps(_mm256_loadu_ps(dst + j), val));
                        vtt = _mm256_add_ps(vtt, vdt);
                    }
                   #endif
                    for (; j < m; ++j) {
                        const float tt = (gph + j + 1) * invGlide;
                        const float a = lw0 * s0[j] + lw1 * s0[j + 1];
                        const float b = lw0 * s1[j] + lw1 * s1[j + 1];
                        dst[j] += a + tt * (b - a);
                    }
                    continue;
                }
                const float f2 = f * f, f3 = f2 * f;
                const float w0 = -0.5f * f3 + f2 - 0.5f * f, w1 = 1.5f * f3 - 2.5f * f2 + 1.f, w2 = -1.5f * f3 + 2.f * f2 + 0.5f * f, w3 = 0.5f * f3 - 0.5f * f2;
                float* s0 = sbA.data();
                float* s1 = sbB.data();
                foldFrames<true>(t.g0, t.g1, ring, i00 - 1, m + 3, s0, s1);
                int j = 0;
               #if VERB_REQUIRE_AVX2
                const __m256 vw0 = _mm256_set1_ps(w0), vw1 = _mm256_set1_ps(w1), vw2 = _mm256_set1_ps(w2), vw3 = _mm256_set1_ps(w3);
                __m256 vtt = _mm256_mul_ps(_mm256_setr_ps((float)(gph + 1), (float)(gph + 2), (float)(gph + 3), (float)(gph + 4),
                                                          (float)(gph + 5), (float)(gph + 6), (float)(gph + 7), (float)(gph + 8)), _mm256_set1_ps(invGlide));
                const __m256 vdt = _mm256_set1_ps(8.f * invGlide);
                for (; j + 8 <= m; j += 8) {
                    __m256 a = _mm256_mul_ps(vw0, _mm256_loadu_ps(s0 + j));
                    a = _mm256_add_ps(a, _mm256_mul_ps(vw1, _mm256_loadu_ps(s0 + j + 1)));
                    a = _mm256_add_ps(a, _mm256_mul_ps(vw2, _mm256_loadu_ps(s0 + j + 2)));
                    a = _mm256_add_ps(a, _mm256_mul_ps(vw3, _mm256_loadu_ps(s0 + j + 3)));
                    __m256 b = _mm256_mul_ps(vw0, _mm256_loadu_ps(s1 + j));
                    b = _mm256_add_ps(b, _mm256_mul_ps(vw1, _mm256_loadu_ps(s1 + j + 1)));
                    b = _mm256_add_ps(b, _mm256_mul_ps(vw2, _mm256_loadu_ps(s1 + j + 2)));
                    b = _mm256_add_ps(b, _mm256_mul_ps(vw3, _mm256_loadu_ps(s1 + j + 3)));
                    const __m256 val = _mm256_add_ps(a, _mm256_mul_ps(vtt, _mm256_sub_ps(b, a)));
                    _mm256_storeu_ps(dst + j, _mm256_add_ps(_mm256_loadu_ps(dst + j), val));
                    vtt = _mm256_add_ps(vtt, vdt);
                }
               #endif
                for (; j < m; ++j) {
                    const float tt = (gph + j + 1) * invGlide;
                    const float a = w0 * s0[j] + w1 * s0[j + 1] + w2 * s0[j + 2] + w3 * s0[j + 3];
                    const float b = w0 * s1[j] + w1 * s1[j + 1] + w2 * s1[j + 2] + w3 * s1[j + 3];
                    dst[j] += a + tt * (b - a);
                }
                continue;
            }
            // moving tap: delay and gains glide over the period. Two folded streams (gains at the period start and
            // end) over the frames this tap touches; interpolate, then cross-fade between them.
            {
                if (p7Enabled) ++p7.tapsMoving;
                const int glen = std::max(1, t.glideLen);
                const int gph = t.glideIdx * cfg.ctrlInterval + ph;
                const float invGlide = (glen == 1) ? invCtrl : (1.f / (float)(glen * cfg.ctrlInterval));
                const double dA = t.d0 + (t.d1 - t.d0) * (gph + 1) * invGlide, dB = t.d0 + (t.d1 - t.d0) * (gph + m) * invGlide;
                const double pA = gcountD - dA, pB = gcountEndD - dB;
                if (t.linear) {
                    const int64_t iLo = floorToI64(std::min(pA, pB)) - 1, iHi = floorToI64(std::max(pA, pB)) + 2;
                    const int cnt = (int)(iHi - iLo) + 1;
                    if (cnt > (int)sbA.size()) continue;
                    float* s0 = sbA.data();
                    float* s1 = sbB.data();
                    if (gainsStat) { foldFrames<false>(t.g0, nullptr, ring, iLo, cnt, s0, nullptr); s1 = s0; }
                    else foldFrames<true>(t.g0, t.g1, ring, iLo, cnt, s0, s1);
                    int j = 0;
                   #if VERB_REQUIRE_AVX2
                    const double ddScalar = t.d1 - t.d0;
                    const double posBase = gcountD - (t.d0 + ddScalar * (double)(gph + 1) * (double)invGlide);
                    const double dPos = 1.0 - ddScalar * (double)invGlide;
                    const double relBase = posBase - (double)iLo;
                    __m256d vRel0 = _mm256_setr_pd(relBase, relBase + dPos, relBase + 2.0 * dPos, relBase + 3.0 * dPos);
                    __m256d vRel1 = _mm256_add_pd(vRel0, _mm256_set1_pd(4.0 * dPos));
                    const __m256d vStep8 = _mm256_set1_pd(8.0 * dPos);
                    __m256 vtt = _mm256_mul_ps(_mm256_setr_ps((float)(gph + 1), (float)(gph + 2), (float)(gph + 3), (float)(gph + 4),
                                                              (float)(gph + 5), (float)(gph + 6), (float)(gph + 7), (float)(gph + 8)), _mm256_set1_ps(invGlide));
                    const __m256 vdt = _mm256_set1_ps(8.f * invGlide);
                    const __m256 one = _mm256_set1_ps(1.f);
                    const __m256i vSeq = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
                    for (; j + 8 <= m; j += 8) {
                        const __m256d w0d = _mm256_floor_pd(vRel0);
                        const __m256d w1d = _mm256_floor_pd(vRel1);
                        const __m128i i0_4 = _mm256_cvtpd_epi32(w0d);
                        const __m128i i1_4 = _mm256_cvtpd_epi32(w1d);
                        const __m256i indices = _mm256_inserti128_si256(_mm256_castsi128_si256(i0_4), i1_4, 1);
                        const __m128 f0_4 = _mm256_cvtpd_ps(_mm256_sub_pd(vRel0, w0d));
                        const __m128 f1_4 = _mm256_cvtpd_ps(_mm256_sub_pd(vRel1, w1d));
                        const __m256 lw1 = _mm256_insertf128_ps(_mm256_castps128_ps256(f0_4), f1_4, 1);
                        const __m256 lw0 = _mm256_sub_ps(one, lw1);
                        const int idx0 = _mm_cvtsi128_si32(i0_4);
                        const bool contiguous = (_mm256_movemask_epi8(_mm256_cmpeq_epi32(indices, _mm256_add_epi32(_mm256_set1_epi32(idx0), vSeq))) == -1);
                        __m256 a, b;
                        if (contiguous) {
                            const float* base0 = s0 + idx0;
                            a = _mm256_add_ps(_mm256_mul_ps(lw0, _mm256_loadu_ps(base0)), _mm256_mul_ps(lw1, _mm256_loadu_ps(base0 + 1)));
                            if (gainsStat) b = a;
                            else {
                                const float* base1 = s1 + idx0;
                                b = _mm256_add_ps(_mm256_mul_ps(lw0, _mm256_loadu_ps(base1)), _mm256_mul_ps(lw1, _mm256_loadu_ps(base1 + 1)));
                            }
                        } else {
                            auto gatherLin = [&](const float* vals) {
                                return _mm256_add_ps(_mm256_mul_ps(lw0, _mm256_i32gather_ps(vals, indices, 4)),
                                                     _mm256_mul_ps(lw1, _mm256_i32gather_ps(vals + 1, indices, 4)));
                            };
                            a = gatherLin(s0);
                            b = gainsStat ? a : gatherLin(s1);
                        }
                        const __m256 val = _mm256_add_ps(a, _mm256_mul_ps(vtt, _mm256_sub_ps(b, a)));
                        _mm256_storeu_ps(dst + j, _mm256_add_ps(_mm256_loadu_ps(dst + j), val));
                        vRel0 = _mm256_add_pd(vRel0, vStep8);
                        vRel1 = _mm256_add_pd(vRel1, vStep8);
                        vtt = _mm256_add_ps(vtt, vdt);
                    }
                   #endif
                    for (; j < m; ++j) {
                        const float tt = (gph + j + 1) * invGlide;
                        float f;
                        const int64_t i0 = floorPosAndFrac((double)(int64_t)(gcount + j) - (t.d0 + (t.d1 - t.d0) * tt), f);
                        const int u = (int)(i0 - iLo);
                        const float lw0 = 1.f - f, lw1 = f;
                        const float A = lw0 * s0[u] + lw1 * s0[u + 1];
                        const float Bv = gainsStat ? A : (lw0 * s1[u] + lw1 * s1[u + 1]);
                        dst[j] += A + tt * (Bv - A);
                    }
                    continue;
                }
                const int64_t iLo = floorToI64(std::min(pA, pB)) - 2, iHi = floorToI64(std::max(pA, pB)) + 3;
                const int cnt = (int)(iHi - iLo) + 1;
                if (cnt > (int)sbA.size()) continue;  // cannot happen (delay steps are limited), but never overrun
                float* s0 = sbA.data();
                float* s1 = sbB.data();
                if (gainsStat) { foldFrames<false>(t.g0, nullptr, ring, iLo, cnt, s0, nullptr); s1 = s0; }
                else foldFrames<true>(t.g0, t.g1, ring, iLo, cnt, s0, s1);
                int j = 0;
               #if VERB_REQUIRE_AVX2
                const double ddScalar = t.d1 - t.d0;
                const double posBase = gcountD - (t.d0 + ddScalar * (double)(gph + 1) * (double)invGlide);
                const double dPos = 1.0 - ddScalar * (double)invGlide;
                const double relBase = posBase - (double)(iLo + 1);
                __m256d vRel0 = _mm256_setr_pd(relBase, relBase + dPos, relBase + 2.0 * dPos, relBase + 3.0 * dPos);
                __m256d vRel1 = _mm256_add_pd(vRel0, _mm256_set1_pd(4.0 * dPos));
                const __m256d vStep8 = _mm256_set1_pd(8.0 * dPos);
                __m256 vtt = _mm256_mul_ps(_mm256_setr_ps((float)(gph + 1), (float)(gph + 2), (float)(gph + 3), (float)(gph + 4),
                                                          (float)(gph + 5), (float)(gph + 6), (float)(gph + 7), (float)(gph + 8)), _mm256_set1_ps(invGlide));
                const __m256 vdt = _mm256_set1_ps(8.f * invGlide);
                const __m256 halfNeg = _mm256_set1_ps(-0.5f), halfPos = _mm256_set1_ps(0.5f), one = _mm256_set1_ps(1.f);
                const __m256 c15 = _mm256_set1_ps(1.5f), c25 = _mm256_set1_ps(2.5f), c15n = _mm256_set1_ps(-1.5f), c2 = _mm256_set1_ps(2.f);
                const __m256i vSeq = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
                for (; j + 8 <= m; j += 8) {
                    const __m256d w0d = _mm256_floor_pd(vRel0);
                    const __m256d w1d = _mm256_floor_pd(vRel1);
                    const __m128i i0_4 = _mm256_cvtpd_epi32(w0d);
                    const __m128i i1_4 = _mm256_cvtpd_epi32(w1d);
                    const __m256i indices = _mm256_inserti128_si256(_mm256_castsi128_si256(i0_4), i1_4, 1);
                    const __m128 f0_4 = _mm256_cvtpd_ps(_mm256_sub_pd(vRel0, w0d));
                    const __m128 f1_4 = _mm256_cvtpd_ps(_mm256_sub_pd(vRel1, w1d));
                    const __m256 f = _mm256_insertf128_ps(_mm256_castps128_ps256(f0_4), f1_4, 1);
                    const __m256 f2 = _mm256_mul_ps(f, f), f3 = _mm256_mul_ps(f2, f);
                    const __m256 w0 = _mm256_sub_ps(_mm256_add_ps(_mm256_mul_ps(halfNeg, f3), f2), _mm256_mul_ps(halfPos, f));
                    const __m256 w1 = _mm256_add_ps(_mm256_sub_ps(_mm256_mul_ps(c15, f3), _mm256_mul_ps(c25, f2)), one);
                    const __m256 w2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(c15n, f3), _mm256_mul_ps(c2, f2)), _mm256_mul_ps(halfPos, f));
                    const __m256 w3 = _mm256_sub_ps(_mm256_mul_ps(halfPos, f3), _mm256_mul_ps(halfPos, f2));
                    const int idx0 = _mm_cvtsi128_si32(i0_4);
                    const bool contiguous = (_mm256_movemask_epi8(_mm256_cmpeq_epi32(indices, _mm256_add_epi32(_mm256_set1_epi32(idx0), vSeq))) == -1);
                    __m256 a, b;
                    if (contiguous) {
                        const float* base0 = s0 + idx0;
                        a = _mm256_mul_ps(w0, _mm256_loadu_ps(base0));
                        a = _mm256_add_ps(a, _mm256_mul_ps(w1, _mm256_loadu_ps(base0 + 1)));
                        a = _mm256_add_ps(a, _mm256_mul_ps(w2, _mm256_loadu_ps(base0 + 2)));
                        a = _mm256_add_ps(a, _mm256_mul_ps(w3, _mm256_loadu_ps(base0 + 3)));
                        if (gainsStat) {
                            b = a;
                        } else {
                            const float* base1 = s1 + idx0;
                            b = _mm256_mul_ps(w0, _mm256_loadu_ps(base1));
                            b = _mm256_add_ps(b, _mm256_mul_ps(w1, _mm256_loadu_ps(base1 + 1)));
                            b = _mm256_add_ps(b, _mm256_mul_ps(w2, _mm256_loadu_ps(base1 + 2)));
                            b = _mm256_add_ps(b, _mm256_mul_ps(w3, _mm256_loadu_ps(base1 + 3)));
                        }
                    } else {
                        auto gatherInterp = [&](const float* vals) {
                            __m256 res = _mm256_mul_ps(w0, _mm256_i32gather_ps(vals, indices, 4));
                            res = _mm256_add_ps(res, _mm256_mul_ps(w1, _mm256_i32gather_ps(vals + 1, indices, 4)));
                            res = _mm256_add_ps(res, _mm256_mul_ps(w2, _mm256_i32gather_ps(vals + 2, indices, 4)));
                            return _mm256_add_ps(res, _mm256_mul_ps(w3, _mm256_i32gather_ps(vals + 3, indices, 4)));
                        };
                        a = gatherInterp(s0);
                        b = gainsStat ? a : gatherInterp(s1);
                    }
                    const __m256 val = _mm256_add_ps(a, _mm256_mul_ps(vtt, _mm256_sub_ps(b, a)));
                    _mm256_storeu_ps(dst + j, _mm256_add_ps(_mm256_loadu_ps(dst + j), val));
                    vRel0 = _mm256_add_pd(vRel0, vStep8);
                    vRel1 = _mm256_add_pd(vRel1, vStep8);
                    vtt = _mm256_add_ps(vtt, vdt);
                }
               #endif
                for (; j < m; ++j) {
                    const float tt = (gph + j + 1) * invGlide;
                    float f;
                    const int64_t i0 = floorPosAndFrac((double)(int64_t)(gcount + j) - (t.d0 + (t.d1 - t.d0) * tt), f);
                    const float f2 = f * f, f3 = f2 * f;
                    const float w0 = -0.5f * f3 + f2 - 0.5f * f, w1 = 1.5f * f3 - 2.5f * f2 + 1.f, w2 = -1.5f * f3 + 2.f * f2 + 0.5f * f, w3 = 0.5f * f3 - 0.5f * f2;
                    const int u = (int)(i0 - 1 - iLo);
                    const float A = w0 * s0[u] + w1 * s0[u + 1] + w2 * s0[u + 2] + w3 * s0[u + 3];
                    const float Bv = gainsStat ? A : w0 * s1[u] + w1 * s1[u + 1] + w2 * s1[u + 2] + w3 * s1[u + 3];
                    dst[j] += A + tt * (Bv - A);
                }
            }
        }
    }

    // Coincident frequency-independent receivers (e.g. AmbiX1/2/3, StereoXY): fold 7 bands and cubic-interpolate
    // delay ONCE per tap of source s, then project onto all R output channels using their directional scalars rg0/rg1.
    void renderCoincidentTaps(int s, int ph, int m) {
        const size_t groupOffset = (size_t)sourceGroupIndex[(size_t)s] * R * cfg.ctrlInterval;
        Src& sp = *srcs[s];
        const float* ring = sp.ring.data();
        const int ctrl = cfg.ctrlInterval;
        const float invCtrl = 1.f / (float)ctrl;
        float* const uBuf = omniU.data();
        float* const vBuf = omniV.data();

        auto projectStat = [&](const float* rg, float gmax, float* const baseDst) {
            for (int r = 0; r < R; ++r) {
                const float g = rg[r];
                if (gmax * std::fabs(g) < 3e-5f) continue;
                float* dst = baseDst + (size_t)r * ctrl;
                int j = 0;
               #if VERB_REQUIRE_AVX2
                const __m256 vg = _mm256_set1_ps(g);
                for (; j + 8 <= m; j += 8) {
                    _mm256_storeu_ps(dst + j, _mm256_add_ps(_mm256_loadu_ps(dst + j), _mm256_mul_ps(vg, _mm256_loadu_ps(uBuf + j))));
                }
               #endif
                for (; j < m; ++j) dst[j] += g * uBuf[j];
            }
        };

        auto projectDual = [&](const float* rg0, const float* rg1, float g0max, float g1max, float* const baseDst) {
            for (int r = 0; r < R; ++r) {
                const float g0 = rg0[r], g1 = rg1[r];
                if (std::max(g0max * std::fabs(g0), g1max * std::fabs(g1)) < 3e-5f) continue;
                float* dst = baseDst + (size_t)r * ctrl;
                int j = 0;
               #if VERB_REQUIRE_AVX2
                const __m256 vg0 = _mm256_set1_ps(g0), vg1 = _mm256_set1_ps(g1);
                for (; j + 8 <= m; j += 8) {
                    const __m256 val = _mm256_add_ps(_mm256_mul_ps(vg0, _mm256_loadu_ps(uBuf + j)),
                                                     _mm256_mul_ps(vg1, _mm256_loadu_ps(vBuf + j)));
                    _mm256_storeu_ps(dst + j, _mm256_add_ps(_mm256_loadu_ps(dst + j), val));
                }
               #endif
                for (; j < m; ++j) dst[j] += g0 * uBuf[j] + g1 * vBuf[j];
            }
        };

        for (const Tap& t : links[(size_t)s * RM]) {
            float g0max = 0.f, g1max = 0.f; bool gainsStat = true;
            for (int k = 0; k < NB; ++k) {
                g0max = std::max(g0max, std::fabs(t.g0[k]));
                g1max = std::max(g1max, std::fabs(t.g1[k]));
                gainsStat = gainsStat && t.g0[k] == t.g1[k];
            }
            const float gmax = std::max(g0max, g1max);
            float rgMax = 0.f; bool rgStat = true;
            for (int r = 0; r < R; ++r) {
                rgMax = std::max(rgMax, std::max(std::fabs(t.rg0[r]), std::fabs(t.rg1[r])));
                rgStat = rgStat && t.rg0[r] == t.rg1[r];
            }
            if (gmax * rgMax < 3e-5f) {
                if (p7Enabled) p7.tapsSkipped += (uint64_t)R;
                continue;
            }
            float* const baseDst = (t.key == 0 || t.key == kDiffKey) ? tmpOut.data() + groupOffset : tmpEarly.data() + groupOffset;
            const bool constDelay = (t.d0 == t.d1);

            if (constDelay && gainsStat && rgStat) {
                if (p7Enabled) p7.tapsStat += (uint64_t)R;
                float f;
                const int64_t i00 = floorPosAndFrac((double)(int64_t)gcount - t.d1, f);
                const float f2 = f * f, f3 = f2 * f;
                const float w0 = -0.5f * f3 + f2 - 0.5f * f, w1 = 1.5f * f3 - 2.5f * f2 + 1.f, w2 = -1.5f * f3 + 2.f * f2 + 0.5f * f, w3 = 0.5f * f3 - 0.5f * f2;
                float* sb = sbA.data();
                foldFrames<false>(t.g1, nullptr, ring, i00 - 1, m + 3, sb, nullptr);
                int j = 0;
               #if VERB_REQUIRE_AVX2
                const __m256 vw0 = _mm256_set1_ps(w0), vw1 = _mm256_set1_ps(w1), vw2 = _mm256_set1_ps(w2), vw3 = _mm256_set1_ps(w3);
                for (; j + 8 <= m; j += 8) {
                    __m256 v = _mm256_mul_ps(vw0, _mm256_loadu_ps(sb + j));
                    v = _mm256_add_ps(v, _mm256_mul_ps(vw1, _mm256_loadu_ps(sb + j + 1)));
                    v = _mm256_add_ps(v, _mm256_mul_ps(vw2, _mm256_loadu_ps(sb + j + 2)));
                    v = _mm256_add_ps(v, _mm256_mul_ps(vw3, _mm256_loadu_ps(sb + j + 3)));
                    _mm256_storeu_ps(uBuf + j, v);
                }
               #endif
                for (; j < m; ++j) uBuf[j] = w0 * sb[j] + w1 * sb[j + 1] + w2 * sb[j + 2] + w3 * sb[j + 3];
                projectStat(t.rg1, g1max, baseDst);
                continue;
            }

            const int glen = std::max(1, t.glideLen);
            const int gph = t.glideIdx * ctrl + ph;
            const float invGlide = (glen == 1) ? invCtrl : (1.f / (float)(glen * ctrl));
            if (p7Enabled) p7.tapsMoving += (uint64_t)R;

            if (constDelay) {
                float f;
                const int64_t i00 = floorPosAndFrac((double)(int64_t)gcount - t.d1, f);
                const float f2 = f * f, f3 = f2 * f;
                const float w0 = -0.5f * f3 + f2 - 0.5f * f, w1 = 1.5f * f3 - 2.5f * f2 + 1.f, w2 = -1.5f * f3 + 2.f * f2 + 0.5f * f, w3 = 0.5f * f3 - 0.5f * f2;
                float* s0 = sbA.data();
                float* s1 = sbB.data();
                if (gainsStat) { foldFrames<false>(t.g0, nullptr, ring, i00 - 1, m + 3, s0, nullptr); s1 = s0; }
                else foldFrames<true>(t.g0, t.g1, ring, i00 - 1, m + 3, s0, s1);
                int j = 0;
               #if VERB_REQUIRE_AVX2
                const __m256 vw0 = _mm256_set1_ps(w0), vw1 = _mm256_set1_ps(w1), vw2 = _mm256_set1_ps(w2), vw3 = _mm256_set1_ps(w3);
                const __m256 vone = _mm256_set1_ps(1.f);
                __m256 vtt = _mm256_mul_ps(_mm256_setr_ps((float)(gph + 1), (float)(gph + 2), (float)(gph + 3), (float)(gph + 4),
                                                          (float)(gph + 5), (float)(gph + 6), (float)(gph + 7), (float)(gph + 8)), _mm256_set1_ps(invGlide));
                const __m256 vdt = _mm256_set1_ps(8.f * invGlide);
                for (; j + 8 <= m; j += 8) {
                    __m256 a = _mm256_mul_ps(vw0, _mm256_loadu_ps(s0 + j));
                    a = _mm256_add_ps(a, _mm256_mul_ps(vw1, _mm256_loadu_ps(s0 + j + 1)));
                    a = _mm256_add_ps(a, _mm256_mul_ps(vw2, _mm256_loadu_ps(s0 + j + 2)));
                    a = _mm256_add_ps(a, _mm256_mul_ps(vw3, _mm256_loadu_ps(s0 + j + 3)));
                    __m256 b = a;
                    if (!gainsStat) {
                        b = _mm256_mul_ps(vw0, _mm256_loadu_ps(s1 + j));
                        b = _mm256_add_ps(b, _mm256_mul_ps(vw1, _mm256_loadu_ps(s1 + j + 1)));
                        b = _mm256_add_ps(b, _mm256_mul_ps(vw2, _mm256_loadu_ps(s1 + j + 2)));
                        b = _mm256_add_ps(b, _mm256_mul_ps(vw3, _mm256_loadu_ps(s1 + j + 3)));
                    }
                    if (rgStat) {
                        _mm256_storeu_ps(uBuf + j, _mm256_add_ps(a, _mm256_mul_ps(vtt, _mm256_sub_ps(b, a))));
                    } else {
                        _mm256_storeu_ps(uBuf + j, _mm256_mul_ps(_mm256_sub_ps(vone, vtt), a));
                        _mm256_storeu_ps(vBuf + j, _mm256_mul_ps(vtt, b));
                    }
                    vtt = _mm256_add_ps(vtt, vdt);
                }
               #endif
                for (; j < m; ++j) {
                    const float tt = (gph + j + 1) * invGlide;
                    const float a = w0 * s0[j] + w1 * s0[j + 1] + w2 * s0[j + 2] + w3 * s0[j + 3];
                    const float b = gainsStat ? a : (w0 * s1[j] + w1 * s1[j + 1] + w2 * s1[j + 2] + w3 * s1[j + 3]);
                    if (rgStat) {
                        uBuf[j] = a + tt * (b - a);
                    } else {
                        uBuf[j] = (1.f - tt) * a;
                        vBuf[j] = tt * b;
                    }
                }
                if (rgStat) projectStat(t.rg1, gmax, baseDst);
                else projectDual(t.rg0, t.rg1, g0max, g1max, baseDst);
                continue;
            }

            // Moving delay
            const double dA = t.d0 + (t.d1 - t.d0) * (gph + 1) * invGlide, dB = t.d0 + (t.d1 - t.d0) * (gph + m) * invGlide;
            const double pA = (double)(int64_t)gcount - dA, pB = (double)(int64_t)(gcount + m - 1) - dB;
            const int64_t iLo = floorToI64(std::min(pA, pB)) - 2, iHi = floorToI64(std::max(pA, pB)) + 3;
            const int cnt = (int)(iHi - iLo) + 1;
            if (cnt > (int)sbA.size()) continue;
            float* s0 = sbA.data();
            float* s1 = sbB.data();
            if (gainsStat) { foldFrames<false>(t.g0, nullptr, ring, iLo, cnt, s0, nullptr); s1 = s0; }
            else foldFrames<true>(t.g0, t.g1, ring, iLo, cnt, s0, s1);
            int j = 0;
           #if VERB_REQUIRE_AVX2
            const double ddScalar = t.d1 - t.d0;
            const double posBase = (double)(int64_t)gcount - (t.d0 + ddScalar * (double)(gph + 1) * (double)invGlide);
            const double dPos = 1.0 - ddScalar * (double)invGlide;
            const double relBase = posBase - (double)(iLo + 1);
            __m256d vRel0 = _mm256_setr_pd(relBase, relBase + dPos, relBase + 2.0 * dPos, relBase + 3.0 * dPos);
            __m256d vRel1 = _mm256_add_pd(vRel0, _mm256_set1_pd(4.0 * dPos));
            const __m256d vStep8 = _mm256_set1_pd(8.0 * dPos);
            __m256 vtt = _mm256_mul_ps(_mm256_setr_ps((float)(gph + 1), (float)(gph + 2), (float)(gph + 3), (float)(gph + 4),
                                                      (float)(gph + 5), (float)(gph + 6), (float)(gph + 7), (float)(gph + 8)), _mm256_set1_ps(invGlide));
            const __m256 vdt = _mm256_set1_ps(8.f * invGlide);
            const __m256 halfNeg = _mm256_set1_ps(-0.5f), halfPos = _mm256_set1_ps(0.5f), one = _mm256_set1_ps(1.f);
            const __m256 c15 = _mm256_set1_ps(1.5f), c25 = _mm256_set1_ps(2.5f), c15n = _mm256_set1_ps(-1.5f), c2 = _mm256_set1_ps(2.f);
            const __m256i vSeq = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
            for (; j + 8 <= m; j += 8) {
                const __m256d w0d = _mm256_floor_pd(vRel0);
                const __m256d w1d = _mm256_floor_pd(vRel1);
                const __m128i i0_4 = _mm256_cvtpd_epi32(w0d);
                const __m128i i1_4 = _mm256_cvtpd_epi32(w1d);
                const __m256i indices = _mm256_inserti128_si256(_mm256_castsi128_si256(i0_4), i1_4, 1);
                const __m128 f0_4 = _mm256_cvtpd_ps(_mm256_sub_pd(vRel0, w0d));
                const __m128 f1_4 = _mm256_cvtpd_ps(_mm256_sub_pd(vRel1, w1d));
                const __m256 f = _mm256_insertf128_ps(_mm256_castps128_ps256(f0_4), f1_4, 1);
                const __m256 f2 = _mm256_mul_ps(f, f), f3 = _mm256_mul_ps(f2, f);
                const __m256 w0 = _mm256_sub_ps(_mm256_add_ps(_mm256_mul_ps(halfNeg, f3), f2), _mm256_mul_ps(halfPos, f));
                const __m256 w1 = _mm256_add_ps(_mm256_sub_ps(_mm256_mul_ps(c15, f3), _mm256_mul_ps(c25, f2)), one);
                const __m256 w2 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(c15n, f3), _mm256_mul_ps(c2, f2)), _mm256_mul_ps(halfPos, f));
                const __m256 w3 = _mm256_sub_ps(_mm256_mul_ps(halfPos, f3), _mm256_mul_ps(halfPos, f2));
                const int idx0 = _mm_cvtsi128_si32(i0_4);
                const bool contiguous = (_mm256_movemask_epi8(_mm256_cmpeq_epi32(indices, _mm256_add_epi32(_mm256_set1_epi32(idx0), vSeq))) == -1);
                __m256 a, b;
                if (contiguous) {
                    const float* base0 = s0 + idx0;
                    a = _mm256_mul_ps(w0, _mm256_loadu_ps(base0));
                    a = _mm256_add_ps(a, _mm256_mul_ps(w1, _mm256_loadu_ps(base0 + 1)));
                    a = _mm256_add_ps(a, _mm256_mul_ps(w2, _mm256_loadu_ps(base0 + 2)));
                    a = _mm256_add_ps(a, _mm256_mul_ps(w3, _mm256_loadu_ps(base0 + 3)));
                    if (gainsStat) {
                        b = a;
                    } else {
                        const float* base1 = s1 + idx0;
                        b = _mm256_mul_ps(w0, _mm256_loadu_ps(base1));
                        b = _mm256_add_ps(b, _mm256_mul_ps(w1, _mm256_loadu_ps(base1 + 1)));
                        b = _mm256_add_ps(b, _mm256_mul_ps(w2, _mm256_loadu_ps(base1 + 2)));
                        b = _mm256_add_ps(b, _mm256_mul_ps(w3, _mm256_loadu_ps(base1 + 3)));
                    }
                } else {
                    auto gatherInterp = [&](const float* vals) {
                        __m256 res = _mm256_mul_ps(w0, _mm256_i32gather_ps(vals, indices, 4));
                        res = _mm256_add_ps(res, _mm256_mul_ps(w1, _mm256_i32gather_ps(vals + 1, indices, 4)));
                        res = _mm256_add_ps(res, _mm256_mul_ps(w2, _mm256_i32gather_ps(vals + 2, indices, 4)));
                        return _mm256_add_ps(res, _mm256_mul_ps(w3, _mm256_i32gather_ps(vals + 3, indices, 4)));
                    };
                    a = gatherInterp(s0);
                    b = gainsStat ? a : gatherInterp(s1);
                }
                if (rgStat) {
                    _mm256_storeu_ps(uBuf + j, _mm256_add_ps(a, _mm256_mul_ps(vtt, _mm256_sub_ps(b, a))));
                } else {
                    _mm256_storeu_ps(uBuf + j, _mm256_mul_ps(_mm256_sub_ps(one, vtt), a));
                    _mm256_storeu_ps(vBuf + j, _mm256_mul_ps(vtt, b));
                }
                vRel0 = _mm256_add_pd(vRel0, vStep8);
                vRel1 = _mm256_add_pd(vRel1, vStep8);
                vtt = _mm256_add_ps(vtt, vdt);
            }
           #endif
            for (; j < m; ++j) {
                const float tt = (gph + j + 1) * invGlide;
                const double pos = (double)(int64_t)(gcount + j) - (t.d0 + (t.d1 - t.d0) * tt);
                const int64_t i0 = (int64_t)std::floor(pos);
                const float f = (float)(pos - (double)i0), f2 = f * f, f3 = f2 * f;
                const float w0 = -0.5f * f3 + f2 - 0.5f * f, w1 = 1.5f * f3 - 2.5f * f2 + 1.f, w2 = -1.5f * f3 + 2.f * f2 + 0.5f * f, w3 = 0.5f * f3 - 0.5f * f2;
                const int u = (int)(i0 - 1 - iLo);
                const float A = w0 * s0[u] + w1 * s0[u + 1] + w2 * s0[u + 2] + w3 * s0[u + 3];
                const float Bv = gainsStat ? A : w0 * s1[u] + w1 * s1[u + 1] + w2 * s1[u + 2] + w3 * s1[u + 3];
                if (rgStat) {
                    uBuf[j] = A + tt * (Bv - A);
                } else {
                    uBuf[j] = (1.f - tt) * A;
                    vBuf[j] = tt * Bv;
                }
            }
            if (rgStat) projectStat(t.rg1, gmax, baseDst);
            else projectDual(t.rg0, t.rg1, g0max, g1max, baseDst);
        }
    }

    // ---- tail convolution ----
    static bool blockHasSignal(const float* a, const float* b, int n) noexcept {
        int i = 0;
       #if VERB_REQUIRE_AVX2
        __m256 orv = _mm256_setzero_ps();
        const __m256 signMask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
        for (; i + 8 <= n; i += 8) {
            orv = _mm256_or_ps(orv, _mm256_and_ps(_mm256_loadu_ps(a + i), signMask));
            orv = _mm256_or_ps(orv, _mm256_and_ps(_mm256_loadu_ps(b + i), signMask));
        }
        if (!_mm256_testz_si256(_mm256_castps_si256(orv), _mm256_castps_si256(orv))) return true;
       #endif
        for (; i < n; ++i) if (a[i] != 0.f || b[i] != 0.f) return true;
        return false;
    }

    static void sliceBounds(int partitions, int q, int& k0, int& k1) noexcept {
        const int p1 = std::max(0, partitions - 1);
        static constexpr int num[5] = {0, 3, 6, 9, 11};
        k0 = 1 + (p1 * num[q]) / 11;
        k1 = 1 + (p1 * num[q + 1]) / 11;
    }

    void accumulateFdlRangeAdd(const TailConv& t, const Slot& sl, int r, int k0, int k1,
                               const float* fdlRe, const float* fdlIm, const uint8_t* fdlNz,
                               int headIdx, float* ar, float* ai, int historyPartitions = 0) const {
        const int hiK = std::min(k1, sl.partitions);
        const int loK = std::max(0, k0);
        if (loK >= hiK) return;
        int* const actK = activePartitions.data();
        int* const actE = activeFdlSlots.data();
        const int history = historyPartitions ? historyPartitions : t.P;
        int nAct = 0;
        for (int k = loK; k < hiK; ++k) {
            int e = headIdx - k;
            if (e < 0) e += history;
            if (fdlNz && !fdlNz[(size_t)e]) continue;
            actK[nAct] = k;
            actE[nAct] = e;
            ++nAct;
        }
        if (nAct == 0) return;
        tailWorkCur += (uint64_t)nAct;
        const auto& ir = sl.spectrum();
        const size_t base = (size_t)r * sl.partitions * t.bins;
        int idx = 0;
        for (; idx + 2 <= nAct; idx += 2) {
            const float* xr0 = &fdlRe[(size_t)actE[idx] * t.bins];
            const float* xi0 = &fdlIm[(size_t)actE[idx] * t.bins];
            const float* hr0 = &ir.re[base + (size_t)actK[idx] * t.bins];
            const float* hi0 = &ir.im[base + (size_t)actK[idx] * t.bins];

            const float* xr1 = &fdlRe[(size_t)actE[idx + 1] * t.bins];
            const float* xi1 = &fdlIm[(size_t)actE[idx + 1] * t.bins];
            const float* hr1 = &ir.re[base + (size_t)actK[idx + 1] * t.bins];
            const float* hi1 = &ir.im[base + (size_t)actK[idx + 1] * t.bins];

            int b = 0;
           #if VERB_REQUIRE_AVX2
            for (; b + 16 <= t.bins; b += 16) {
                __m256 ar0 = _mm256_loadu_ps(ar + b),     ai0 = _mm256_loadu_ps(ai + b);
                __m256 ar1 = _mm256_loadu_ps(ar + b + 8), ai1 = _mm256_loadu_ps(ai + b + 8);
                {
                    const auto xre0 = _mm256_loadu_ps(xr0 + b),     xim0 = _mm256_loadu_ps(xi0 + b);
                    const auto hre0 = _mm256_loadu_ps(hr0 + b),     him0 = _mm256_loadu_ps(hi0 + b);
                    const auto xre1 = _mm256_loadu_ps(xr0 + b + 8), xim1 = _mm256_loadu_ps(xi0 + b + 8);
                    const auto hre1 = _mm256_loadu_ps(hr0 + b + 8), him1 = _mm256_loadu_ps(hi0 + b + 8);
                    ar0 = _mm256_add_ps(ar0, _mm256_sub_ps(_mm256_mul_ps(xre0, hre0), _mm256_mul_ps(xim0, him0)));
                    ai0 = _mm256_add_ps(ai0, _mm256_add_ps(_mm256_mul_ps(xre0, him0), _mm256_mul_ps(xim0, hre0)));
                    ar1 = _mm256_add_ps(ar1, _mm256_sub_ps(_mm256_mul_ps(xre1, hre1), _mm256_mul_ps(xim1, him1)));
                    ai1 = _mm256_add_ps(ai1, _mm256_add_ps(_mm256_mul_ps(xre1, him1), _mm256_mul_ps(xim1, hre1)));
                }
                {
                    const auto xre0 = _mm256_loadu_ps(xr1 + b),     xim0 = _mm256_loadu_ps(xi1 + b);
                    const auto hre0 = _mm256_loadu_ps(hr1 + b),     him0 = _mm256_loadu_ps(hi1 + b);
                    const auto xre1 = _mm256_loadu_ps(xr1 + b + 8), xim1 = _mm256_loadu_ps(xi1 + b + 8);
                    const auto hre1 = _mm256_loadu_ps(hr1 + b + 8), him1 = _mm256_loadu_ps(hi1 + b + 8);
                    ar0 = _mm256_add_ps(ar0, _mm256_sub_ps(_mm256_mul_ps(xre0, hre0), _mm256_mul_ps(xim0, him0)));
                    ai0 = _mm256_add_ps(ai0, _mm256_add_ps(_mm256_mul_ps(xre0, him0), _mm256_mul_ps(xim0, hre0)));
                    ar1 = _mm256_add_ps(ar1, _mm256_sub_ps(_mm256_mul_ps(xre1, hre1), _mm256_mul_ps(xim1, him1)));
                    ai1 = _mm256_add_ps(ai1, _mm256_add_ps(_mm256_mul_ps(xre1, him1), _mm256_mul_ps(xim1, hre1)));
                }
                _mm256_storeu_ps(ar + b, ar0);     _mm256_storeu_ps(ai + b, ai0);
                _mm256_storeu_ps(ar + b + 8, ar1); _mm256_storeu_ps(ai + b + 8, ai1);
            }
            for (; b + 8 <= t.bins; b += 8) {
                __m256 arV = _mm256_loadu_ps(ar + b), aiV = _mm256_loadu_ps(ai + b);
                {
                    const auto xre = _mm256_loadu_ps(xr0 + b), xim = _mm256_loadu_ps(xi0 + b);
                    const auto hre = _mm256_loadu_ps(hr0 + b), him = _mm256_loadu_ps(hi0 + b);
                    arV = _mm256_add_ps(arV, _mm256_sub_ps(_mm256_mul_ps(xre, hre), _mm256_mul_ps(xim, him)));
                    aiV = _mm256_add_ps(aiV, _mm256_add_ps(_mm256_mul_ps(xre, him), _mm256_mul_ps(xim, hre)));
                }
                {
                    const auto xre = _mm256_loadu_ps(xr1 + b), xim = _mm256_loadu_ps(xi1 + b);
                    const auto hre = _mm256_loadu_ps(hr1 + b), him = _mm256_loadu_ps(hi1 + b);
                    arV = _mm256_add_ps(arV, _mm256_sub_ps(_mm256_mul_ps(xre, hre), _mm256_mul_ps(xim, him)));
                    aiV = _mm256_add_ps(aiV, _mm256_add_ps(_mm256_mul_ps(xre, him), _mm256_mul_ps(xim, hre)));
                }
                _mm256_storeu_ps(ar + b, arV);
                _mm256_storeu_ps(ai + b, aiV);
            }
           #endif
            for (; b < t.bins; ++b) {
                float rAcc = ar[b], iAcc = ai[b];
                rAcc += xr0[b] * hr0[b] - xi0[b] * hi0[b]; iAcc += xr0[b] * hi0[b] + xi0[b] * hr0[b];
                rAcc += xr1[b] * hr1[b] - xi1[b] * hi1[b]; iAcc += xr1[b] * hi1[b] + xi1[b] * hr1[b];
                ar[b] = rAcc; ai[b] = iAcc;
            }
        }
        for (; idx < nAct; ++idx) {
            const float* xr = &fdlRe[(size_t)actE[idx] * t.bins];
            const float* xi = &fdlIm[(size_t)actE[idx] * t.bins];
            const float* hr = &ir.re[base + (size_t)actK[idx] * t.bins];
            const float* hi = &ir.im[base + (size_t)actK[idx] * t.bins];
            int b = 0;
           #if VERB_REQUIRE_AVX2
            for (; b + 8 <= t.bins; b += 8) {
                const auto xre=_mm256_loadu_ps(xr+b), xim=_mm256_loadu_ps(xi+b);
                const auto hre=_mm256_loadu_ps(hr+b), him=_mm256_loadu_ps(hi+b);
                const auto re=_mm256_sub_ps(_mm256_mul_ps(xre,hre),_mm256_mul_ps(xim,him));
                const auto im=_mm256_add_ps(_mm256_mul_ps(xre,him),_mm256_mul_ps(xim,hre));
                _mm256_storeu_ps(ar+b,_mm256_add_ps(_mm256_loadu_ps(ar+b),re));
                _mm256_storeu_ps(ai+b,_mm256_add_ps(_mm256_loadu_ps(ai+b),im));
            }
           #endif
            for (; b < t.bins; ++b) {
                ar[b] += xr[b] * hr[b] - xi[b] * hi[b];
                ai[b] += xr[b] * hi[b] + xi[b] * hr[b];
            }
        }
    }

    void accumulateFdlRange(const TailConv& t, const Slot& sl, int r, int k0, int k1, const float* fdlRe, const float* fdlIm, float* ar, float* ai, const uint8_t* fdlNz = nullptr, int headIdx = -1) const {
        std::fill(ar, ar + t.bins, 0.f);
        std::fill(ai, ai + t.bins, 0.f);
        const uint8_t* nz = fdlNz;
        if (!nz) {
            if (fdlRe == t.fdlRe.data()) nz = t.fdlNz.data();
            else if (fdlRe == t.freshRe.data()) nz = t.freshNz.data();
            else if (!shared && fdlRe == t.cleanRe.data()) nz = t.cleanNz.data();
        }
        accumulateFdlRangeAdd(t, sl, r, k0, k1, fdlRe, fdlIm, nz, headIdx >= 0 ? headIdx : t.head, ar, ai);
    }
    void accumulateFdl(const TailConv& t, const Slot& sl, int r, const float* fdlRe, const float* fdlIm, float* ar, float* ai) const {
        accumulateFdlRange(t, sl, r, 0, sl.partitions, fdlRe, fdlIm, ar, ai);
    }
    void accumulateWindows(const TailConv& t, const Slot& sl, int r, const float* fdlRe, const float* fdlIm) const {
        int k0 = 0;
        const size_t winStride = (size_t)(B + 1);
        for (int w = 0; w < kBakeWinCount; ++w) {
            const int k1 = (w + 1 == kBakeWinCount) ? sl.partitions : std::min(sl.partitions, eqWinEndK[(size_t)w]);
            accumulateFdlRange(t, sl, r, k0, k1, fdlRe, fdlIm, &eqWinRe[(size_t)w * winStride], &eqWinIm[(size_t)w * winStride]);
            k0 = std::max(k0, k1);
        }
    }
    void accumulate(const TailConv& t, const Slot& sl, int r, float* ar, float* ai) const {
        const bool useClean = !shared && t.hoSlot < 0 && t.cleanSynced.load(std::memory_order_acquire) < t.P;
        const float* fRe = useClean ? t.cleanRe.data() : t.fdlRe.data();
        const float* fIm = useClean ? t.cleanIm.data() : t.fdlIm.data();
        if (motionAudio) {
            const int bank = motionIncoming >= 0 && t.hoSlot < 0 ? motionIncoming : motionActive;
            motionEqualize(t, sl, r, bank);
        } else bakeEqualize(t,sl,r,ar,ai);
        if (!eqPending && gcount <= motionNeutralUntil) motionNeutralize(sl, r);
        if (eqPending) { accumulateWindows(t, sl, r, fRe, fIm); return; }
        accumulateFdl(t, sl, r, fRe, fIm, ar, ai);
    }
    void accumulateClean(const TailConv& t, const Slot& sl, int r, float* ar, float* ai) const {
        accumulateFdlRange(t, sl, r, 0, sl.partitions, t.cleanRe.data(), t.cleanIm.data(), ar, ai, t.cleanNz.data());
    }

    void inverse(const float* ar, const float* ai, float* out) {
        if (eqPending) { eqPending = false; eqApplyBank(out); }
        else inverseRaw(ar, ai, out);
        eqSrcRe.fill(nullptr); eqSrcIm.fill(nullptr);
        if (eqHasFresh) { eqHasFresh = false; for (int i = 0; i < B; ++i) out[i] += eqFreshOut[(size_t)i]; }
    }
    // R080-D3: the four EQ windows of channel r are read in place from a Motion pre-accumulator by the next inverse()
    // (this replaced copying them into eqWinRe/Im; the values are the same).
    void eqWindowsFrom(const std::vector<float>& preRe, const std::vector<float>& preIm, const TailConv& t, int r) {
        for (int w = 0; w < kBakeWinCount; ++w) {
            const size_t from = ((size_t)r * kBakeWinCount + w) * t.bins;
            eqSrcRe[(size_t)w] = preRe.data() + from;
            eqSrcIm[(size_t)w] = preIm.data() + from;
        }
    }
    void inverseRaw(const float* ar, const float* ai, float* out) {
        for (int b = 0; b <= B; ++b) fftBuf[b] = {ar[b], ai[b]};
        fftBuf[0].im = 0; fftBuf[B].im = 0;
        for (int b = 1; b < B; ++b) fftBuf[2 * B - b] = {ar[b], -ai[b]};
        fft.run(fftBuf.data(), true);
        for (int i = 0; i < B; ++i) out[i] = fftBuf[B + i].re;
    }

    void handoverCorrelation(TailConv& t,const Slot& old,const Slot& fresh) {
        double aa[NB]={},bb[NB]={},ab[NB]={};
        for(int bin=0;bin<=B;++bin) {
            const double w=2*kPi*bin/(2*B);const std::complex<double> z{std::cos(w),-std::sin(w)};
            std::complex<double> low[NB-1];double weights[NB];
            for(int b=0;b<NB-1;++b){double a=1-std::exp(-2*kPi*kBandHz[b]*std::sqrt(2.)/sr);low[b]=a/(1.-(1.-a)*z);}
            weights[0]=std::norm(low[0]);for(int b=1;b<NB-1;++b)weights[b]=std::norm(low[b]-low[b-1]);weights[NB-1]=std::norm(1.-low[NB-2]);
            const double edge=(bin==0||bin==B)?1.:2.;
            for(int r=0;r<t.R;++r)for(int k=0;k<std::max(old.partitions,fresh.partitions);++k) {
                const size_t i=((size_t)r*old.partitions+k)*t.bins+bin,j=((size_t)r*fresh.partitions+k)*t.bins+bin;
                double a=k<old.partitions?double(old.re[i])*old.re[i]+double(old.im[i])*old.im[i]:0;
                double b=k<fresh.partitions?double(fresh.re[j])*fresh.re[j]+double(fresh.im[j])*fresh.im[j]:0;
                double c=k<old.partitions&&k<fresh.partitions?double(old.re[i])*fresh.re[j]+double(old.im[i])*fresh.im[j]:0;
                for(int band=0;band<NB;++band){double v=edge*weights[band];aa[band]+=a*v;bb[band]+=b*v;ab[band]+=c*v;}
            }
        }
        for(int b=0;b<NB;++b)t.bandRho[b]=aa[b]>1e-30&&bb[b]>1e-30?(float)std::clamp(ab[b]/std::sqrt(aa[b]*bb[b]),0.,1.):1.f;
    }
    void accumulateFresh(TailConv& t,const Slot& sl,int r,float* ar,float* ai) {
        accumulateFdlRange(t,sl,r,0,sl.partitions,t.freshRe.data(),t.freshIm.data(),ar,ai,t.freshNz.data());
    }
    void promoteFresh(TailConv& t) {
        t.fdlRe.swap(t.freshRe);t.fdlIm.swap(t.freshIm);
        t.fdlNz.swap(t.freshNz);
        t.prevIn.swap(t.freshPrev);t.inAcc.swap(t.freshIn);
        t.preDoneQ = 0;
    }
    void accumulateHandover(TailConv& t,int old,int r,float* ar,float* ai) {
        if (motionIncoming >= 0) {
            const auto& fresh = t.slot[t.hoSlot];
            motionEqualize(t, fresh, r, motionIncoming);
            if (eqPending) accumulateWindows(t, fresh, r, t.freshRe.data(), t.freshIm.data());
            else accumulateFresh(t, fresh, r, ar, ai);
            inverse(ar, ai, eqFreshOut.data());
            const auto& active = t.slot[old];
            motionEqualize(t, active, r, motionActive);
            if (eqPending) accumulateWindows(t, active, r, t.fdlRe.data(), t.fdlIm.data());
            else accumulateFdl(t, active, r, t.fdlRe.data(), t.fdlIm.data(), ar, ai);
            eqHasFresh = true;
            return;
        }
        bakeEqualize(t,t.slot[old],r,ar,ai);
        if (!eqPending && gcount <= motionNeutralUntil) motionNeutralize(t.slot[old], r);
        if(eqPending){
            accumulateWindows(t,t.slot[old],r,t.fdlRe.data(),t.fdlIm.data());
            accumulateFresh(t,t.slot[t.hoSlot],r,accRe2.data(),accIm2.data());
            inverseRaw(accRe2.data(),accIm2.data(),eqFreshOut.data());
            eqHasFresh=true;
            return;
        }
        accumulateFdl(t,t.slot[old],r,t.fdlRe.data(),t.fdlIm.data(),ar,ai);
        accumulateFresh(t,t.slot[t.hoSlot],r,accRe2.data(),accIm2.data());
        for(int b=0;b<t.bins;++b){ar[b]+=accRe2[b];ai[b]+=accIm2[b];}
    }

    // Like accumulate(), but adds partitions k0 .. k1-1 of `sl` (E4a transitions only).
    void accumulateRange(const TailConv& t, const Slot& sl, int r, int k0, int k1, float* ar, float* ai) const {
        k1 = std::min(k1, sl.partitions);
        const auto& ir = sl.spectrum();
        const size_t base = (size_t)r * sl.partitions * t.bins;
        for (int k = std::max(0, k0); k < k1; ++k) {
            int e = t.head - k;
            if (e < 0) e += t.P;
            const float* xr = &t.fdlRe[(size_t)e * t.bins];
            const float* xi = &t.fdlIm[(size_t)e * t.bins];
            const float* hr = &ir.re[base + (size_t)k * t.bins];
            const float* hi = &ir.im[base + (size_t)k * t.bins];
            int b = 0;
           #if VERB_REQUIRE_AVX2
            for (; b + 8 <= t.bins; b += 8) {
                const auto xre=_mm256_loadu_ps(xr+b), xim=_mm256_loadu_ps(xi+b);
                const auto hre=_mm256_loadu_ps(hr+b), him=_mm256_loadu_ps(hi+b);
                const auto re=_mm256_sub_ps(_mm256_mul_ps(xre,hre),_mm256_mul_ps(xim,him));
                const auto im=_mm256_add_ps(_mm256_mul_ps(xre,him),_mm256_mul_ps(xim,hre));
                _mm256_storeu_ps(ar+b,_mm256_add_ps(_mm256_loadu_ps(ar+b),re));
                _mm256_storeu_ps(ai+b,_mm256_add_ps(_mm256_loadu_ps(ai+b),im));
            }
           #endif
            for (; b < t.bins; ++b) {
                ar[b] += xr[b] * hr[b] - xi[b] * hi[b];
                ai[b] += xr[b] * hi[b] + xi[b] * hr[b];
            }
        }
    }
    // E4a normalization handover: the newest `age` FDL entries (input weighted with the new gains) use slot `fresh`,
    // older ones slot `old`.
    void accumulateSplit(const TailConv& t, int fresh, int old, int age, int r, float* ar, float* ai) const {
        std::fill(ar, ar + t.bins, 0.f);
        std::fill(ai, ai + t.bins, 0.f);
        accumulateRange(t, t.slot[fresh], r, 0, age, ar, ai);
        accumulateRange(t, t.slot[old], r, age, t.slot[old].partitions, ar, ai);
    }

    // Partition [1, partitions) into 4 contiguous ascending intervals carrying balanced active (non-zero)
    // FDL entries (3:3:3:2 ratio to leave headroom for FFT + k=0 + IFFT in slice q=3). Preserves exact
    // ascending accumulation order over k=1..partitions-1, so IEEE-754 output is bit-identical.
    // R080-D3: `shares` (cumulative, the last one is the denominator) moves the boundaries only; Motion key lanes use
    // kKeyLaneShares (1:1:0:0) so that their MAC runs in the first callback half of a block when the host callback is
    // B/2 (the second half completes the block with k=0, the EQ windows and the IFFTs).
    static constexpr int kSliceShares[5] = {0, 3, 6, 9, 11};
    static constexpr int kKeyLaneShares[5] = {0, 1, 2, 2, 2};
    static void computeActiveSplits(int partitions, int P, int head, const uint8_t* nz, int outSplit[5],
                                    const int* shares = kSliceShares) noexcept {
        outSplit[0] = 1;
        if (partitions <= 1) {
            outSplit[1] = outSplit[2] = outSplit[3] = outSplit[4] = 1;
            return;
        }
        int totalNz = 0;
        for (int k = 1; k < partitions; ++k) {
            int e = head - k;
            if (e < 0) e += P;
            totalNz += (nz[(size_t)e] != 0) ? 1 : 0;
        }
        if (totalNz == 0) {
            outSplit[1] = outSplit[2] = outSplit[3] = outSplit[4] = partitions;
            return;
        }
        const int* num = shares;
        const int target[4] = {0, (totalNz * num[1]) / num[4], (totalNz * num[2]) / num[4], (totalNz * num[3]) / num[4]};
        int seen = 0, q = 1;
        for (int k = 1; k < partitions && q < 4; ++k) {
            int e = head - k;
            if (e < 0) e += P;
            if (nz[(size_t)e]) {
                ++seen;
                while (q < 4 && seen > target[q]) {
                    outSplit[q++] = k;
                }
            }
        }
        while (q < 4) outSplit[q++] = partitions;
        outSplit[4] = partitions;
    }

    void convSlice(TailConv& t, int q, int pending, const Slot* stateOld, const Slot* stateNew, int row) {
        if (motionStateDsp()) {
            motionStateSlice(t, row, q);
            return;
        }
        if (audioStateReplacement || ((stateOld || stateNew) && (pending >= 0 || t.hoSlot >= 0 || t.longN > 0))) {
            t.preDoneQ = 0;
            return;
        }
        const int nextHead = (t.head + 1) % t.P;
        if (motionActive >= 0 || motionIncoming >= 0) {
            if (!shared && t.cleanSynced.load(std::memory_order_relaxed) < t.P) {
                t.motionSlices = 0;
                t.preDoneQ = 0;
                return;
            }
            const bool haveFreshPre = motionIncoming >= 0 && t.hoSlot >= 0 && !t.motionFreshPreRe.empty();
            const bool haveActiveMotion = motionActive >= 0 && !t.motionPreRe.empty();
            const bool haveActivePlain = motionActive < 0 && motionIncoming >= 0 && t.hoSlot >= 0;
            if (motionIncoming >= 0 && !haveFreshPre) {
                t.motionSlices = 0;
                t.preDoneQ = 0;
                return;
            }
            if (q == 0) {
                t.motionSlices = 0;
                t.preDoneQ = 0;
                t.preCurSlot = t.cur;
                t.preHoSlot = t.hoSlot;
                t.prePendingSlot = -1;
                t.motionActivePre = motionActive;
                t.motionIncomingPre = motionIncoming;
                if (haveActiveMotion) {
                    computeActiveSplits(t.slot[t.cur].partitions, t.P, nextHead, t.fdlNz.data(), t.motionSplit);
                    std::fill(t.motionPreRe.begin(), t.motionPreRe.end(), 0.f);
                    std::fill(t.motionPreIm.begin(), t.motionPreIm.end(), 0.f);
                } else if (haveActivePlain) {
                    computeActiveSplits(t.slot[t.cur].partitions, t.P, nextHead, t.fdlNz.data(), t.preSplit);
                    std::fill(t.preRe.begin(), t.preRe.end(), 0.f);
                    std::fill(t.preIm.begin(), t.preIm.end(), 0.f);
                }
                if (haveFreshPre) {
                    computeActiveSplits(t.slot[t.hoSlot].partitions, t.P, nextHead, t.freshNz.data(), t.motionFreshSplit);
                    std::fill(t.motionFreshPreRe.begin(), t.motionFreshPreRe.end(), 0.f);
                    std::fill(t.motionFreshPreIm.begin(), t.motionFreshPreIm.end(), 0.f);
                }
            } else if (t.motionSlices != q || t.cur != t.preCurSlot || t.hoSlot != t.preHoSlot
                       || motionActive != t.motionActivePre || motionIncoming != t.motionIncomingPre) {
                t.motionSlices = 0;
                t.preDoneQ = 0;
                return;
            }
            if (haveActiveMotion) {
                const int channels = shared ? t.R : motionPhotos[motionActive].tailChannels(t.R);
                for (int r = 0; r < channels; ++r) motionAccumulateSlice(t, r, q, false);
            } else if (haveActivePlain) {
                const Slot& sl = t.slot[t.cur];
                const int k0 = t.preSplit[q], k1 = t.preSplit[q + 1];
                for (int r = 0; r < t.R; ++r)
                    accumulateFdlRangeAdd(t, sl, r, k0, k1, t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(),
                                          nextHead, &t.preRe[(size_t)r * t.bins], &t.preIm[(size_t)r * t.bins]);
            }
            if (haveFreshPre) {
                for (int r = 0; r < t.R; ++r) motionAccumulateSlice(t, r, q, true);
            }
            t.motionSlices = q + 1;
            return;
        }
        t.motionSlices = 0;
        const bool stateSwap = stateOld != stateNew;
        const Slot& active = stateOld ? *stateOld : t.slot[t.cur];
        const Slot& next = stateNew ? *stateNew : t.slot[t.cur];
        const bool canPre = (t.longN == 0)
            && !bakeForAudio()
            && (shared || t.cleanSynced.load(std::memory_order_relaxed) >= t.P);
        if (!canPre) { t.preDoneQ = 0; return; }
        if (q == 0) {
            t.preCurSlot = t.cur;
            t.preHoSlot = t.hoSlot;
            t.prePendingSlot = (pending >= 0 && t.hoSlot < 0 && t.longReq == 0 && pending != t.cur) ? pending : -1;
            t.preDoneQ = 0;
            computeActiveSplits(active.partitions, t.P, nextHead, t.fdlNz.data(), t.preSplit);
            std::fill(t.preRe.begin(), t.preRe.end(), 0.f);
            std::fill(t.preIm.begin(), t.preIm.end(), 0.f);
            if (t.hoSlot >= 0) {
                computeActiveSplits(t.slot[t.hoSlot].partitions, t.P, nextHead, t.freshNz.data(), t.preFreshSplit);
                std::fill(t.preFreshRe.begin(), t.preFreshRe.end(), 0.f);
                std::fill(t.preFreshIm.begin(), t.preFreshIm.end(), 0.f);
            } else if (stateSwap || t.prePendingSlot >= 0) {
                const Slot& pendingSlot = stateSwap ? next : t.slot[t.prePendingSlot];
                computeActiveSplits(pendingSlot.partitions, t.P, nextHead, t.fdlNz.data(), t.preFreshSplit);
                std::fill(t.preFreshRe.begin(), t.preFreshRe.end(), 0.f);
                std::fill(t.preFreshIm.begin(), t.preFreshIm.end(), 0.f);
            }
        } else if (t.preDoneQ != q || t.cur != t.preCurSlot || t.hoSlot != t.preHoSlot) {
            t.preDoneQ = 0;
            return;
        }
        const int k0 = t.preSplit[q], k1 = t.preSplit[q + 1];
        for (int r = 0; r < t.R; ++r) {
            float* pr = &t.preRe[(size_t)r * t.bins];
            float* pi = &t.preIm[(size_t)r * t.bins];
            accumulateFdlRangeAdd(t, active, r, k0, k1, t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), nextHead, pr, pi);
        }
        if (t.hoSlot >= 0) {
            const Slot& hsl = t.slot[t.hoSlot];
            const int hk0 = t.preFreshSplit[q], hk1 = t.preFreshSplit[q + 1];
            for (int r = 0; r < t.R; ++r) {
                float* pr = &t.preFreshRe[(size_t)r * t.bins];
                float* pi = &t.preFreshIm[(size_t)r * t.bins];
                accumulateFdlRangeAdd(t, hsl, r, hk0, hk1, t.freshRe.data(), t.freshIm.data(), t.freshNz.data(), nextHead, pr, pi);
            }
        } else if (stateSwap || t.prePendingSlot >= 0) {
            const Slot& psl = stateSwap ? next : t.slot[t.prePendingSlot];
            const int pk0 = t.preFreshSplit[q], pk1 = t.preFreshSplit[q + 1];
            for (int r = 0; r < t.R; ++r) {
                float* pr = &t.preFreshRe[(size_t)r * t.bins];
                float* pi = &t.preFreshIm[(size_t)r * t.bins];
                accumulateFdlRangeAdd(t, psl, r, pk0, pk1, t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), nextHead, pr, pi);
            }
        }
        t.preDoneQ = q + 1;
    }

    void renderStateBankPair(TailConv& t, int voice, int r, const StateTailPair& pair, const Slot* folded, float* out) {
        const auto& base = t.slot[t.cur];
        const auto& first = folded ? *folded : pair.first ? pair.first->slots[(size_t)voice] : base;
        accumulate(t, first, r, accRe.data(), accIm.data());
        if (!folded && pair.gains[1] != 0.f) {
            const auto& second = pair.second ? pair.second->slots[(size_t)voice] : base;
            if (&first != &second) {
                accumulate(t, second, r, accRe2.data(), accIm2.data());
                for (int b = 0; b <= B; ++b) {
                    accRe[b] = pair.gains[0] * accRe[b] + pair.gains[1] * accRe2[b];
                    accIm[b] = pair.gains[0] * accIm[b] + pair.gains[1] * accIm2[b];
                }
            }
        }
        inverse(accRe.data(), accIm.data(), out);
    }

    void renderStateDuringBaseSwap(TailConv& t, int r, const Slot& slot, float* out) {
        if (!shared && t.hoSlot >= 0) {
            accumulateClean(t, slot, r, accRe.data(), accIm.data());
        } else {
            accumulate(t, slot, r, accRe.data(), accIm.data());
            if (t.hoSlot >= 0) {
                accumulateFresh(t, slot, r, accRe2.data(), accIm2.data());
                for (int b = 0; b <= B; ++b) {
                    accRe[b] += accRe2[b];
                    accIm[b] += accIm2[b];
                }
            }
        }
        inverse(accRe.data(), accIm.data(), out);
    }

    // One block of a partitioned convolver; its `t.R` output channels accumulate into rows firstRow.. of tailTmp.
    void convBlock(TailConv& t, int firstRow, int p, const Slot* stateOld, const Slot* stateNew, int voice) {
        const bool stateMotion = motionStateDsp();
        if (stateMotion) p = -1;
        VERB_PHASE(BlockFft);
        bool fade = false, fromSplit = false;
        const int oldCur = t.cur;
        if (p >= 0 && (!t.longFromPending || p!=t.hoSlot)) {
            if (t.longReq > 0 && t.hoSlot < 0 && t.longN == 0 && p != t.cur) {
                // E4a, per-source late field: the re-trace after a move settled is crossfaded over longReq blocks;
                // `pending` stays set (the worker waits) until the crossfade has ended
                t.hoSlot=p;t.hoAge=0;t.inputStart=gcount;t.inputFadeBlocks=t.longReq;t.cAA=t.cBB=t.cAB=0;
                t.longN=0;t.longAt=0;t.longFromPending=true;t.legacyHandover=false;
                t.publishedHandover.store(p,std::memory_order_release);
                stTransStarted.fetch_add(1, std::memory_order_relaxed);
            } else {
                if (t.hoSlot >= 0) fromSplit = true;  // E4a: a re-trace interrupts the handover; fade out of the split sum
                else t.prev = t.cur;
                t.cur = p; fade = true;
                t.longN = 0;  // (the worker never publishes a short swap during a long crossfade)
            }
        }
        // spectrum of [prevIn | inAcc]
        t.head = (t.head + 1) % t.P;
        const size_t headOff = (size_t)t.head * t.bins;
        if (blockHasSignal(t.prevIn.data(), t.inAcc.data(), B)) {
            for (int i = 0; i < B; ++i) { fftBuf[i] = {t.prevIn[i], 0}; fftBuf[B + i] = {t.inAcc[i], 0}; }
            fft.run(fftBuf.data(), false);
            for (int b = 0; b <= B; ++b) { t.fdlRe[headOff + b] = fftBuf[b].re; t.fdlIm[headOff + b] = fftBuf[b].im; }
            t.fdlNz[(size_t)t.head] = 1;
        } else {
            if (t.fdlNz[(size_t)t.head]) {
                std::fill_n(&t.fdlRe[headOff], t.bins, 0.f);
                std::fill_n(&t.fdlIm[headOff], t.bins, 0.f);
            }
            t.fdlNz[(size_t)t.head] = 0;
        }
        std::memcpy(t.prevIn.data(), t.inAcc.data(), sizeof(float) * B);
        if (t.hoSlot >= 0) {
            if (blockHasSignal(t.freshPrev.data(), t.freshIn.data(), B)) {
                for(int i=0;i<B;++i){fftBuf[i]={t.freshPrev[i],0};fftBuf[B+i]={t.freshIn[i],0};}
                fft.run(fftBuf.data(),false);
                for(int b=0;b<=B;++b){t.freshRe[headOff+b]=fftBuf[b].re;t.freshIm[headOff+b]=fftBuf[b].im;}
                t.freshNz[(size_t)t.head] = 1;
            } else {
                if (t.freshNz[(size_t)t.head]) {
                    std::fill_n(&t.freshRe[headOff], t.bins, 0.f);
                    std::fill_n(&t.freshIm[headOff], t.bins, 0.f);
                }
                t.freshNz[(size_t)t.head] = 0;
            }
            std::memcpy(t.freshPrev.data(),t.freshIn.data(),sizeof(float)*B);
        }
        if (!shared) {
            if (t.hoSlot >= 0) {
                if (blockHasSignal(t.cleanPrev.data(), t.cleanIn.data(), B)) {
                    for (int i = 0; i < B; ++i) { fftBuf[i] = {t.cleanPrev[i], 0}; fftBuf[B + i] = {t.cleanIn[i], 0}; }
                    fft.run(fftBuf.data(), false);
                    for (int b = 0; b <= B; ++b) { t.cleanRe[headOff + b] = fftBuf[b].re; t.cleanIm[headOff + b] = fftBuf[b].im; }
                    t.cleanNz[(size_t)t.head] = 1;
                } else {
                    if (t.cleanNz[(size_t)t.head]) {
                        std::fill_n(&t.cleanRe[headOff], t.bins, 0.f);
                        std::fill_n(&t.cleanIm[headOff], t.bins, 0.f);
                    }
                    t.cleanNz[(size_t)t.head] = 0;
                }
                std::memcpy(t.cleanPrev.data(), t.cleanIn.data(), sizeof(float) * B);
                t.cleanSynced.store(0, std::memory_order_release);
            } else {
                const size_t off = headOff;
                if (t.fdlNz[(size_t)t.head]) {
                    std::memcpy(&t.cleanRe[off], &t.fdlRe[off], sizeof(float) * (size_t)t.bins);
                    std::memcpy(&t.cleanIm[off], &t.fdlIm[off], sizeof(float) * (size_t)t.bins);
                } else if (t.cleanNz[(size_t)t.head]) {
                    std::fill_n(&t.cleanRe[off], t.bins, 0.f);
                    std::fill_n(&t.cleanIm[off], t.bins, 0.f);
                }
                t.cleanNz[(size_t)t.head] = t.fdlNz[(size_t)t.head];
                std::memcpy(t.cleanPrev.data(), t.cleanIn.data(), sizeof(float) * B);
                const int synced = t.cleanSynced.load(std::memory_order_relaxed);
                if (synced < t.P) {
                    const int nextSynced = std::min(t.P, synced + 64);
                    for (int k = synced; k < nextSynced; ++k) {
                        int e = t.head - k;
                        if (e < 0) e += t.P;
                        const size_t eoff = (size_t)e * t.bins;
                        std::memcpy(&t.fdlRe[eoff], &t.cleanRe[eoff], sizeof(float) * (size_t)t.bins);
                        std::memcpy(&t.fdlIm[eoff], &t.cleanIm[eoff], sizeof(float) * (size_t)t.bins);
                        t.fdlNz[(size_t)e] = t.cleanNz[(size_t)e];
                    }
                    t.cleanSynced.store(nextSynced, std::memory_order_release);
                }
            }
        }
        VERB_PHASE(BlockMix);
        const bool statesWithBaseSwap = (stateOld || stateNew) && (fade || t.hoSlot >= 0 || t.longN > 0);
        const bool preBaseOk = (!statesWithBaseSwap && t.longN == 0 && t.preDoneQ == 3
                                && !bakeForAudio()
                                && motionActive < 0 && motionIncoming < 0
                                && gcount > motionNeutralUntil
                                && (shared || t.cleanSynced.load(std::memory_order_relaxed) >= t.P));
        const bool usePre = !fade && preBaseOk && t.cur == t.preCurSlot && t.hoSlot == t.preHoSlot;
        const bool usePreCurOnly = !fade && preBaseOk && t.hoSlot >= 0 && t.preHoSlot < 0 && t.cur == t.preCurSlot;
        const bool stateSwap = !statesWithBaseSwap && stateOld != stateNew;
        const bool useFadePrePrev = preBaseOk && (stateSwap ? t.cur == t.preCurSlot : fade && !fromSplit && t.prev == t.preCurSlot);
        const bool useFadePreCur = useFadePrePrev && (stateSwap || t.cur == t.prePendingSlot);
        t.preDoneQ = 0;
        const bool useMotionPre = motionActive >= 0 && motionIncoming < 0 && t.motionSlices == 3
                                  && t.cur == t.preCurSlot && t.motionActivePre == motionActive;
        const bool useMotionHoPre = motionIncoming >= 0 && t.hoSlot >= 0 && t.motionSlices == 3
                                    && t.cur == t.preCurSlot && t.hoSlot == t.preHoSlot
                                    && t.motionActivePre == motionActive && t.motionIncomingPre == motionIncoming;
        if (!stateMotion) t.motionSlices = 0;
        if (t.hoSlot >= 0) ++t.hoAge;
        const int motionRow = shared ? firstRow : voice;
        if (stateMotion && shared) appendMotionStateHistory(motionRow);
        const Slot& active = !statesWithBaseSwap && stateOld ? *stateOld : t.slot[t.cur];
        double ab = 0, aa = 0, bb = 0;  // products of the two outputs of a long crossfade, all channels
        const int channels = !shared && !stateMotion && motionActive >= 0 && motionIncoming < 0 &&
            t.hoSlot < 0 && !fade ? motionPhotos[motionActive].tailChannels(t.R) : t.R;
        for (int r = 0; r < channels; ++r) {
            float* dst = &tailTmp[(size_t)(firstRow + r) * B];
            if (stateMotion) {
                motionStateAdd(t, motionRow, r, motionActive, false, dst);
                if (motionIncoming >= 0) motionStateAdd(t, motionRow, r, motionIncoming, true, dst);
                continue;
            }
            if (audioStateReplacement) {
                const auto* folded = stateCollapsed ? &stateCollapsed->tail.slots[(size_t)voice] : nullptr;
                renderStateBankPair(t, voice, r, stateFadeFrom, folded, blkB.data());
                renderStateBankPair(t, voice, r, stateFadeTo, nullptr, blkA.data());
                for (int i = 0; i < B; ++i) {
                    const float w = (i + 0.5f) / B;
                    dst[i] += (1.f - w) * blkB[i] + w * blkA[i];
                }
                continue;
            }
            if (statesWithBaseSwap && stateOld && stateNew) {
                renderStateDuringBaseSwap(t, r, *stateOld, blkB.data());
                if (stateOld == stateNew) {
                    for (int i = 0; i < B; ++i) dst[i] += blkB[i];
                } else {
                    renderStateDuringBaseSwap(t, r, *stateNew, blkA.data());
                    for (int i = 0; i < B; ++i) {
                        const auto& w = stateBlockGains[(size_t)i];
                        dst[i] += w[0] * blkB[i] + w[1] * blkA[i];
                    }
                }
                continue;
            }
            float* output = dst;
            if (statesWithBaseSwap) {
                output = stateLegacyOutput.data();
                std::fill_n(output, B, 0.f);
            }
            if (fade || stateSwap) {
                const Slot& next = !statesWithBaseSwap && stateNew ? *stateNew : t.slot[t.cur];
                const Slot& previous = stateSwap ? active : t.slot[t.prev < 0 ? oldCur : t.prev];
                if (useFadePreCur) {
                    float* fpr = &t.preFreshRe[(size_t)r * t.bins];
                    float* fpi = &t.preFreshIm[(size_t)r * t.bins];
                    accumulateFdlRangeAdd(t, next, r, t.preFreshSplit[3], t.preFreshSplit[4], t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, fpr, fpi);
                    accumulateFdlRangeAdd(t, next, r, 0, 1, t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, fpr, fpi);
                    inverseRaw(fpr, fpi, blkA.data());
                } else {
                    if(fromSplit && shared && !jumpHandoverAbort)accumulateFresh(t,t.slot[t.cur],r,accRe.data(),accIm.data());
                    else if(fromSplit && !shared && t.slot[t.cur].isJump) {
                        accumulateClean(t,t.slot[t.cur],r,accRe.data(),accIm.data());
                    } else if(fromSplit && !shared) {
                        accumulate(t,t.slot[t.cur],r,accRe.data(),accIm.data());
                        accumulateFresh(t,t.slot[t.cur],r,accRe2.data(),accIm2.data());
                        if(eqPending){inverseRaw(accRe2.data(),accIm2.data(),eqFreshOut.data());eqHasFresh=true;}
                        else for(int b=0;b<t.bins;++b){accRe[b]+=accRe2[b];accIm[b]+=accIm2[b];}
                    } else accumulate(t, next, r, accRe.data(), accIm.data());
                    inverse(accRe.data(), accIm.data(), blkA.data());
                }
                if (fromSplit) {
                    accumulateHandover(t,oldCur,r,accRe.data(),accIm.data());
                    inverse(accRe.data(),accIm.data(),blkB.data());
                } else if (useFadePrePrev) {
                    float* pr = &t.preRe[(size_t)r * t.bins];
                    float* pi = &t.preIm[(size_t)r * t.bins];
                    accumulateFdlRangeAdd(t, previous, r, t.preSplit[3], t.preSplit[4], t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, pr, pi);
                    accumulateFdlRangeAdd(t, previous, r, 0, 1, t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, pr, pi);
                    inverseRaw(pr, pi, blkB.data());
                } else {
                    accumulate(t,previous,r,accRe2.data(),accIm2.data());
                    inverse(accRe2.data(),accIm2.data(),blkB.data());
                }
                if (stateSwap) {
                    for (int i = 0; i < B; ++i) {
                        const auto& w = stateBlockGains[(size_t)i];
                        output[i] += w[0] * blkB[i] + w[1] * blkA[i];
                    }
                } else {
                    for (int i = 0; i < B; ++i) {
                        float w = (i + 0.5f) / B;
                        output[i] += w * blkA[i] + (1 - w) * blkB[i];
                    }
                }
            } else if (t.longN > 0) {
                // E4a long crossfade: equal power, corrected for the correlation rho of the two IRs (rho = 1: linear)
                accumulate(t, t.slot[t.cur], r, accRe.data(), accIm.data());
                inverse(accRe.data(), accIm.data(), blkA.data());
                accumulate(t, t.slot[t.prev], r, accRe2.data(), accIm2.data());
                inverse(accRe2.data(), accIm2.data(), blkB.data());
                // The correlation that matters is the one of the two outputs for the actual input (its spectrum weights
                // the IRs' bands), so it is measured on them (all channels, smoothed over blocks) and glides from the
                // previous block's value to the newest within a block.
                for (int i = 0; i < B; ++i) { ab += (double)blkA[i] * blkB[i]; aa += (double)blkA[i] * blkA[i]; bb += (double)blkB[i] * blkB[i]; }
                const float inv = 1.f / (float)((size_t)t.longN * B);
                for (int i = 0; i < B; ++i) {
                    const float u = ((float)((size_t)t.longAt * B + i) + 0.5f) * inv;
                    const float sN = 0.5f - 0.5f * std::cos((float)kPi * u), aO = 1.f - sN;
                    const float rh = t.rhoA + (t.rho - t.rhoA) * (float)(i + 1) / (float)B;
                    const float k = 1.f / std::sqrt(std::max(1e-6f, aO * aO + sN * sN + 2.f * rh * aO * sN));
                    output[i] += k * (sN * blkA[i] + aO * blkB[i]);
                }
            } else if (t.hoSlot >= 0) {
                if (usePre) {
                    const Slot& sl = t.slot[t.cur];
                    float* pr = &t.preRe[(size_t)r * t.bins];
                    float* pi = &t.preIm[(size_t)r * t.bins];
                    accumulateFdlRangeAdd(t, sl, r, t.preSplit[3], t.preSplit[4], t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, pr, pi);
                    accumulateFdlRangeAdd(t, sl, r, 0, 1, t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, pr, pi);
                    const Slot& hsl = t.slot[t.hoSlot];
                    float* fpr = &t.preFreshRe[(size_t)r * t.bins];
                    float* fpi = &t.preFreshIm[(size_t)r * t.bins];
                    accumulateFdlRangeAdd(t, hsl, r, t.preFreshSplit[3], t.preFreshSplit[4], t.freshRe.data(), t.freshIm.data(), t.freshNz.data(), t.head, fpr, fpi);
                    accumulateFdlRangeAdd(t, hsl, r, 0, 1, t.freshRe.data(), t.freshIm.data(), t.freshNz.data(), t.head, fpr, fpi);
                    for (int b = 0; b < t.bins; ++b) { pr[b] += fpr[b]; pi[b] += fpi[b]; }
                    inverseRaw(pr, pi, blkA.data());
                } else if (usePreCurOnly) {
                    const Slot& sl = t.slot[t.cur];
                    float* pr = &t.preRe[(size_t)r * t.bins];
                    float* pi = &t.preIm[(size_t)r * t.bins];
                    accumulateFdlRangeAdd(t, sl, r, t.preSplit[3], t.preSplit[4], t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, pr, pi);
                    accumulateFdlRangeAdd(t, sl, r, 0, 1, t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, pr, pi);
                    accumulateFresh(t, t.slot[t.hoSlot], r, accRe2.data(), accIm2.data());
                    for (int b = 0; b < t.bins; ++b) { pr[b] += accRe2[b]; pi[b] += accIm2[b]; }
                    inverseRaw(pr, pi, blkA.data());
                } else if (useMotionHoPre) {
                    const auto& fresh = t.slot[t.hoSlot];
                    motionEqualize(t, fresh, r, motionIncoming);
                    motionAccumulateSlice(t, r, 3, true);
                    eqWindowsFrom(t.motionFreshPreRe, t.motionFreshPreIm, t, r);
                    inverse(accRe.data(), accIm.data(), eqFreshOut.data());
                    const auto& active = t.slot[t.cur];
                    if (motionActive >= 0) {
                        motionEqualize(t, active, r, motionActive);
                        motionAccumulateSlice(t, r, 3, false);
                        eqWindowsFrom(t.motionPreRe, t.motionPreIm, t, r);
                        eqHasFresh = true;
                        inverse(accRe.data(), accIm.data(), blkA.data());
                    } else {
                        float* pr = &t.preRe[(size_t)r * t.bins];
                        float* pi = &t.preIm[(size_t)r * t.bins];
                        accumulateFdlRangeAdd(t, active, r, t.preSplit[3], t.preSplit[4], t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, pr, pi);
                        accumulateFdlRangeAdd(t, active, r, 0, 1, t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, pr, pi);
                        eqHasFresh = true;
                        inverse(pr, pi, blkA.data());
                    }
                } else {
                    accumulateHandover(t,t.cur,r,accRe.data(),accIm.data());
                    inverse(accRe.data(),accIm.data(),blkA.data());
                }
                for(int i=0;i<B;++i)output[i]+=blkA[i];
            } else {
                if (usePre) {
                    float* pr = &t.preRe[(size_t)r * t.bins];
                    float* pi = &t.preIm[(size_t)r * t.bins];
                    accumulateFdlRangeAdd(t, active, r, t.preSplit[3], t.preSplit[4], t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, pr, pi);
                    accumulateFdlRangeAdd(t, active, r, 0, 1, t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, pr, pi);
                    inverseRaw(pr, pi, blkA.data());
                } else if (useMotionPre) {
                    const auto& slot = t.slot[t.cur];
                    motionEqualize(t, slot, r, motionActive);
                    motionAccumulateSlice(t, r, 3, false);
                    eqWindowsFrom(t.motionPreRe, t.motionPreIm, t, r);
                    inverse(accRe.data(), accIm.data(), blkA.data());
                } else {
                    accumulate(t, active, r, accRe.data(), accIm.data());
                    inverse(accRe.data(), accIm.data(), blkA.data());
                }
                for (int i = 0; i < B; ++i) output[i] += blkA[i];
            }
            if (statesWithBaseSwap) {
                const bool baseIsFirst = !stateOld;
                renderStateDuringBaseSwap(t, r, baseIsFirst ? *stateNew : *stateOld, blkA.data());
                for (int i = 0; i < B; ++i) {
                    const auto& w = stateBlockGains[(size_t)i];
                    dst[i] += baseIsFirst ? w[0] * output[i] + w[1] * blkA[i] : w[0] * blkA[i] + w[1] * output[i];
                }
            }
        }
        t.motionSlices = t.motionIncomingSlices = 0;
        if (stateMotion) {
            // R081-G1: the pre-accumulated partitions of a key lane (its slices) belong to this block only, the FDL head
            // moves with the next one. Consume them like t.motionSlices above. Otherwise a block in which
            // motionStateSlice() skips the lanes (after a Motion handover the clean input history of a source convolver
            // is synced for up to P/64 = 30 blocks) renders the stale sums of the last sliced block again in every block.
            const auto consume = [&](MotionStateKey& key) {
                if ((size_t)motionRow < key.lanes.size()) key.lanes[(size_t)motionRow].slices = 0;
            };
            forMotionStateKeys(motionActive, consume);
            forMotionStateKeys(motionIncoming, consume);
        }
        if (fade) {
            t.curAtomic.store(t.cur);
            t.appliedRevision.store(t.slot[t.cur].revision,std::memory_order_release);
            t.appliedScene.store(t.slot[t.cur].sceneRevision,std::memory_order_release);
            t.pending.store(-1);
            if (fromSplit) {
                if(shared){
                    if (!jumpHandoverAbort) promoteFresh(t);
                    t.hoSlot=-1;t.hoAge=0;
                    t.publishedHandover.store(-1,std::memory_order_release);
                } else if (t.slot[t.cur].isJump) {
                    std::memcpy(t.prevIn.data(), t.cleanPrev.data(), sizeof(float) * B);
                    t.hoSlot = -1; t.hoAge = 0;
                    t.legacyHandover = false; t.longFromPending = false;
                    t.publishedHandover.store(-1, std::memory_order_release);
                    t.cleanSynced.store(0, std::memory_order_release);
                } else {t.hoSlot=t.cur;t.legacyHandover=true;t.publishedHandover.store(t.cur,std::memory_order_release);}
            }
            if (t.group == 0) stLegacySwaps.fetch_add(1, std::memory_order_relaxed);
        } else if (t.longN > 0) {
            const double sm = t.longAt == 0 ? 0.0 : 0.75;
            t.cAB = sm * t.cAB + ab; t.cAA = sm * t.cAA + aa; t.cBB = sm * t.cBB + bb;
            t.rhoA = t.rho;
            if (t.cAA > 1e-30 && t.cBB > 1e-30) t.rho = (float)std::min(1.0, std::max(0.0, t.cAB / std::sqrt(t.cAA * t.cBB)));
            if (++t.longAt >= t.longN) {
                t.longN = 0; t.longAt = 0; t.prev = -1;
                if (t.longFromPending) {
                    t.longFromPending = false;
                    t.curAtomic.store(t.cur);
                    t.appliedRevision.store(t.slot[t.cur].revision,std::memory_order_release);
                    t.appliedScene.store(t.slot[t.cur].sceneRevision,std::memory_order_release);
                    t.pending.store(-1);
                    stTransDone.fetch_add(1, std::memory_order_relaxed);
                }
            }
        } else if (t.hoSlot >= 0 && t.hoAge >= (motionStateDrain >= 0 ? motionStateDrain
            : motionIncoming >= 0 ? t.slot[t.cur].partitions : std::max(t.slot[t.hoSlot].partitions, t.slot[t.cur].partitions))+t.inputFadeBlocks+2) {
            if (jumpHandoverAbort && shared) {
                t.hoSlot = -1; t.hoAge = 0;
                t.publishedHandover.store(-1, std::memory_order_release); t.legacyHandover = false;
            } else {
                promoteFresh(t);
                t.cur = t.hoSlot; t.hoSlot = -1; t.hoAge = 0;
                t.publishedHandover.store(-1,std::memory_order_release);t.legacyHandover=false;
                t.curAtomic.store(t.cur);
                t.appliedRevision.store(t.slot[t.cur].revision,std::memory_order_release);
                t.appliedScene.store(t.slot[t.cur].sceneRevision,std::memory_order_release);
                if(t.longFromPending){t.longFromPending=false;t.pending.store(-1);stTransDone.fetch_add(1,std::memory_order_relaxed);}
            }
        }
    }

    void tailSlice(int q) {
        if (q < 0 || q >= 3) return;
        const bool stateSlots = stateFrom || stateTo;
        const bool deferBase = audioStateReplacement || (stateSlots && !stateMixAllowed);
        if (shared) {
            for (int r = 0; r < R; ++r) {
                const auto* old = stateFrom ? &stateFrom->slots[(size_t)r] : nullptr;
                const auto* next = stateTo ? &stateTo->slots[(size_t)r] : nullptr;
                const int pending = deferBase ? -1 : sconv[(size_t)r]->pending.load(std::memory_order_acquire);
                for (int row = r; row < groupRows; row += R)
                    convSlice(*sconv[(size_t)row], q, pending, old, next, row);
            }
        } else {
            for (int s = 0; s < S; ++s) {
                auto& t = srcs[(size_t)s]->tail;
                const auto* old = stateFrom ? &stateFrom->slots[(size_t)s] : nullptr;
                const auto* next = stateTo ? &stateTo->slots[(size_t)s] : nullptr;
                convSlice(t, q, deferBase ? -1 : t.pending.load(std::memory_order_acquire), old, next, s);
            }
        }
    }

    void tailBlock() {
        VERB_PHASE(BlockFinish);
        std::fill(tailTmp.begin(), tailTmp.end(), 0.f);
        const bool stateSlots = stateFrom || stateTo;
        const bool deferBase = audioStateReplacement || (stateSlots && !stateMixAllowed);
        if (shared) {
            for (int r = 0; r < R; ++r) {
                auto& owner = *sconv[(size_t)r];
                const auto* old = stateFrom ? &stateFrom->slots[(size_t)r] : nullptr;
                const auto* next = stateTo ? &stateTo->slots[(size_t)r] : nullptr;
                int pending = deferBase ? -1 : owner.pending.load(std::memory_order_acquire);
                // Live audio: if a legacy IR swap arrived mid-block (after q=0), align it to the next
                // tail block (+10.7 ms at 48 kHz) so all 4 slices pre-accumulate both slots evenly.
                if (!stateSlots && !cfg.manualWorker && B == 4 * cfg.ctrlInterval && pending >= 0
                    && owner.hoSlot < 0 && owner.longReq == 0 && pending != owner.cur
                    && owner.prePendingSlot != pending
                    && motionActive < 0 && motionIncoming < 0 && gcount > motionNeutralUntil
                    && !bakeForAudio()) {
                    pending = -1;
                }
                // All groups consume the same publication. The owner ACKs last so the
                // worker cannot reuse an IR slot while another group still reads it.
                for (int row = r + R; row < groupRows; row += R)
                    convBlock(*sconv[(size_t)row], row, pending, old, next, r);
                convBlock(owner, r, pending, old, next, r);
            }
            const int ts=transState.load(std::memory_order_relaxed);
            if(ts==2 && gcount>=handoverStart+(uint64_t)trans.fadeBlocks*B)transState.store(3,std::memory_order_release);
            if(ts==2 || ts==3) {
                bool done=true;for(auto& t:sconv)done &= t->hoSlot<0;
                if(done) {
                    if(!handoverLegacy) {
                        for(int r=0;r<R;++r)for(int s=0;s<S;++s)for(int b=0;b<8;++b) {
                            size_t i=((size_t)r*S+s)*8+b;float c=trans.cmul[(size_t)r*8+b];
                            lateGuse[i]=motionExact&&gainMode!=2?trans.gNew[i]:lateGuse[i]*c;
                            glide0[i]*=c;lateGlocal[i]=motionExact?trans.gNew[i]:lateGlocal[i]*c;
                        }
                        lateGtarget=lateGlocal.data();audioEpoch.store(trans.epoch,std::memory_order_release);
                        std::copy(bakeTransNorm.begin(),bakeTransNorm.end(),bakeAudioNorm.begin());
                        std::copy(trans.gNew.begin(),trans.gNew.end(),bakeReferenceGain.begin());
                        std::copy(bakeTransRefPose.begin(),bakeTransRefPose.end(),bakeAudioRefPose.begin());
                    }
                    motionExact=false;if(gainMode!=2)gainMode=1;
                    jumpHandoverAbort=false;
                    transState.store(0,std::memory_order_release);stTransDone.fetch_add(1,std::memory_order_relaxed);
                }
            } else {
                jumpHandoverAbort=false;
            }
        } else {
            for (int s = 0; s < S; ++s) {
                auto& t = srcs[(size_t)s]->tail;
                const auto* old = stateFrom ? &stateFrom->slots[(size_t)s] : nullptr;
                const auto* next = stateTo ? &stateTo->slots[(size_t)s] : nullptr;
                convBlock(t, sourceGroupIndex[(size_t)s] * R, deferBase ? -1 : t.pending.load(), old, next, s);
            }
        }
        VERB_PHASE(BlockFinish);
        if (audioStateBank) finishStateTailBlock();
        motionFinishBlock();
        if (motionAudio && motionActive >= 0 && stateAxisPresent.load(std::memory_order_relaxed)) finishMotionStateBlock();
        const size_t tr = tailMask + 1;
        for (int row = 0; row < groupRows; ++row)
            for (int i = 0; i < B; ++i) tailRing[(size_t)row * tr + ((gcount + i) & tailMask)] = tailTmp[(size_t)row * B + i];
    }
    std::vector<float> blkA, blkB;

    void process(const float* const* in, float* const* out, int n, const float* dryDetector,
                 double portalAllDb, const PortalLevelDelta* portalLevels, int portalLevelCount,
                 bool resetOverlays, const DirectivityAmountOverlay* directivityAmounts) {
        VERB_PHASE_BEGIN();
        tailWorkCur = 0;
        portalLevelResetPending |= resetOverlays;
        directivityResetPending |= resetOverlays;
        const auto tp0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
        if (p7Enabled) ++p7.processCalls;
        const int ctrl = cfg.ctrlInterval;
        int done = 0;
        while (done < n) {
            int ph = (int)(gcount % ctrl);
            int m = std::min(n - done, ctrl - ph);
            if (ph == 0) startPeriod(portalAllDb, portalLevels, portalLevelCount, directivityAmounts);
            VERB_PHASE(Input);
            const auto tbs0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            for (int s = 0; s < S; ++s) {
                Src& sp = *srcs[s];
                for (int j = 0; j < m; ++j) {
                    float x = in[s][done + j];
                    sp.split.process(x, &sp.ring[(((size_t)(gcount + j)) & ringMask) * 8]);
                    if (shared && motionAudio) motionDriveSum[(size_t)s] += x * x;
                    if (!shared) {
                        auto& t=sp.tail;const bool frozen=requestedFreeze.load(std::memory_order_relaxed);
                        const float cleanSample = frozen ? 0.f : x;
                        t.cleanIn[(gcount + j) % B] = cleanSample;
                        if(t.hoSlot>=0) {
                            const double u=std::clamp(double(gcount+j-t.inputStart)/(t.inputFadeBlocks*B),0.,1.);
                            const float w=t.legacyHandover?1.f:(float)(.5-.5*std::cos(kPi*u));
                            if(w==0){t.inAcc[(gcount+j)%B]=cleanSample;t.freshIn[(gcount+j)%B]=0;}
                            else if(w==1){t.inAcc[(gcount+j)%B]=0;t.freshIn[(gcount+j)%B]=cleanSample;}
                            else {
                                const float* bands=&sp.ring[(((size_t)(gcount+j))&ringMask)*8];float v=0;
                                for(int b=0;b<NB;++b){float k=std::pow((1-w)*(1-w)+w*w+2*t.bandRho[b]*w*(1-w),-.35f);v+=k*bands[b];}
                                t.inAcc[(gcount+j)%B]=frozen?0.f:v*(1-w);t.freshIn[(gcount+j)%B]=frozen?0.f:v*w;
                            }
                        } else t.inAcc[(gcount+j)%B]=cleanSample;
                    }
                }
            }
            const auto tbs1 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            if (p7Enabled) p7.bandSplitNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(tbs1 - tbs0).count();
            if (shared && (motionActive >= 0 || motionIncoming >= 0)) {
                motionSharedInput(ph, m);
            } else if (shared) {
                const auto tlf0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                // late-field feed: per receiver, the sum over sources of band-weighted source signals
                const float* gain = stateFeed ? stateFeed : lateGuse.data();
                for (auto& conv : sconv) {
                    TailConv& t = *conv;
                    const int r = t.bakeSource;
                    const auto& sources = groupSources[(size_t)t.group];
                    float* y = lateY.data();
                    if(t.hoSlot<0) {
                    std::fill(y, y + m, 0.f);
                    const size_t idx0 = (size_t)gcount & ringMask;
                    const bool ringContig = (idx0 + (size_t)m <= ringMask + 1);
                    for (int s : sources) {
                        const size_t base = ((size_t)r * S + s) * 8;
                        const float* g = &gain[base];
                        const float* fr = srcs[(size_t)s]->ring.data();
                        if (stateFeedMoving) {
                            accumulateStateFeedRamp(g, stateFeedDelta.data() + base, fr, y, ph, m);
                            continue;
                        }
                        if (g[0] == 0.f && g[1] == 0.f && g[2] == 0.f && g[3] == 0.f && g[4] == 0.f && g[5] == 0.f && g[6] == 0.f) continue;
                        int j = 0;
                       #if VERB_REQUIRE_AVX2
                        if (ringContig) {
                            const __m256 vg = _mm256_setr_ps(g[0], g[1], g[2], g[3], g[4], g[5], g[6], 0.f);
                            const float* f = fr + idx0 * 8;
                            for (; j + 4 <= m; j += 4, f += 32) {
                                const __m256 h01 = _mm256_hadd_ps(_mm256_mul_ps(vg, _mm256_loadu_ps(f)), _mm256_mul_ps(vg, _mm256_loadu_ps(f + 8)));
                                const __m256 h23 = _mm256_hadd_ps(_mm256_mul_ps(vg, _mm256_loadu_ps(f + 16)), _mm256_mul_ps(vg, _mm256_loadu_ps(f + 24)));
                                const __m256 sv = _mm256_hadd_ps(h01, h23);
                                const __m128 sum4 = _mm_add_ps(_mm256_castps256_ps128(sv), _mm256_extractf128_ps(sv, 1));
                                _mm_storeu_ps(y + j, _mm_add_ps(_mm_loadu_ps(y + j), sum4));
                            }
                        }
                       #endif
                        for (; j < m; ++j) {
                            const float* f = fr + (((size_t)(gcount + j)) & ringMask) * 8;
                            y[j] += g[0] * f[0] + g[1] * f[1] + g[2] * f[2] + g[3] * f[3] + g[4] * f[4] + g[5] * f[5] + g[6] * f[6];
                        }
                    }
                    }
                    if (t.hoSlot >= 0) {
                        float* oldY = lateY.data();
                        float* newY = motionFeedScratch.data();
                        std::fill_n(oldY, m, 0.f);
                        std::fill_n(newY, m, 0.f);
                       #if VERB_REQUIRE_AVX2
                        const size_t idx0 = (size_t)gcount & ringMask;
                        const bool ringContig = (idx0 + (size_t)m <= ringMask + 1);
                       #endif
                        const float phF = (float)ph;
                        for (int s : sources) {
                            const size_t base = ((size_t)r * S + s) * 8;
                            float go0[7], god[7], gn0[7], gnd[7];
                            bool anyOld = false, anyNew = false;
                            for (int b = 0; b < 7; ++b) {
                                god[b] = feedAd[base + b];
                                go0[b] = feedA0[base + b] + god[b] * phF;
                                anyOld |= (go0[b] != 0.f || god[b] != 0.f);
                                gnd[b] = feedBd[base + b];
                                gn0[b] = feedB0[base + b] + gnd[b] * phF;
                                anyNew |= (gn0[b] != 0.f || gnd[b] != 0.f);
                            }
                            if (!anyOld && !anyNew) continue;
                            const float* fr = srcs[(size_t)s]->ring.data();
                            int j = 0;
                           #if VERB_REQUIRE_AVX2
                            if (ringContig) {
                                const __m256 vgo = _mm256_setr_ps(go0[0], go0[1], go0[2], go0[3], go0[4], go0[5], go0[6], 0.f);
                                const __m256 vgod = _mm256_setr_ps(god[0], god[1], god[2], god[3], god[4], god[5], god[6], 0.f);
                                const __m256 vgn = _mm256_setr_ps(gn0[0], gn0[1], gn0[2], gn0[3], gn0[4], gn0[5], gn0[6], 0.f);
                                const __m256 vgnd = _mm256_setr_ps(gnd[0], gnd[1], gnd[2], gnd[3], gnd[4], gnd[5], gnd[6], 0.f);
                                const float* f = fr + idx0 * 8;
                                for (; j + 4 <= m; j += 4, f += 32) {
                                    const __m256 f0 = _mm256_loadu_ps(f);
                                    const __m256 f1 = _mm256_loadu_ps(f + 8);
                                    const __m256 f2 = _mm256_loadu_ps(f + 16);
                                    const __m256 f3 = _mm256_loadu_ps(f + 24);
                                    const __m256 vj0 = _mm256_set1_ps((float)j);
                                    const __m256 vj1 = _mm256_set1_ps((float)(j + 1));
                                    const __m256 vj2 = _mm256_set1_ps((float)(j + 2));
                                    const __m256 vj3 = _mm256_set1_ps((float)(j + 3));
                                    if (anyOld) {
                                        const __m256 h01 = _mm256_hadd_ps(_mm256_mul_ps(_mm256_fmadd_ps(vgod, vj0, vgo), f0),
                                                                          _mm256_mul_ps(_mm256_fmadd_ps(vgod, vj1, vgo), f1));
                                        const __m256 h23 = _mm256_hadd_ps(_mm256_mul_ps(_mm256_fmadd_ps(vgod, vj2, vgo), f2),
                                                                          _mm256_mul_ps(_mm256_fmadd_ps(vgod, vj3, vgo), f3));
                                        const __m256 sv = _mm256_hadd_ps(h01, h23);
                                        const __m128 sum4 = _mm_add_ps(_mm256_castps256_ps128(sv), _mm256_extractf128_ps(sv, 1));
                                        _mm_storeu_ps(oldY + j, _mm_add_ps(_mm_loadu_ps(oldY + j), sum4));
                                    }
                                    if (anyNew) {
                                        const __m256 h01 = _mm256_hadd_ps(_mm256_mul_ps(_mm256_fmadd_ps(vgnd, vj0, vgn), f0),
                                                                          _mm256_mul_ps(_mm256_fmadd_ps(vgnd, vj1, vgn), f1));
                                        const __m256 h23 = _mm256_hadd_ps(_mm256_mul_ps(_mm256_fmadd_ps(vgnd, vj2, vgn), f2),
                                                                          _mm256_mul_ps(_mm256_fmadd_ps(vgnd, vj3, vgn), f3));
                                        const __m256 sv = _mm256_hadd_ps(h01, h23);
                                        const __m128 sum4 = _mm_add_ps(_mm256_castps256_ps128(sv), _mm256_extractf128_ps(sv, 1));
                                        _mm_storeu_ps(newY + j, _mm_add_ps(_mm_loadu_ps(newY + j), sum4));
                                    }
                                }
                            }
                           #endif
                            for (; j < m; ++j) {
                                const float* f = fr + (((size_t)(gcount + j)) & ringMask) * 8;
                                const float jf = (float)j;
                                if (anyOld) {
                                    float v = 0.f;
                                    for (int b = 0; b < 7; ++b) v += (go0[b] + god[b] * jf) * f[b];
                                    oldY[j] += v;
                                }
                                if (anyNew) {
                                    float v = 0.f;
                                    for (int b = 0; b < 7; ++b) v += (gn0[b] + gnd[b] * jf) * f[b];
                                    newY[j] += v;
                                }
                            }
                        }
                        const bool frozen = requestedFreeze.load(std::memory_order_relaxed);
                        for (int j = 0; j < m; ++j) {
                            const size_t dstIdx = (gcount + j) % B;
                            t.inAcc[dstIdx] = frozen ? 0.f : oldY[j];
                            t.freshIn[dstIdx] = frozen ? 0.f : newY[j];
                        }
                    } else for (int j = 0; j < m; ++j) t.inAcc[(gcount + j) % B] = requestedFreeze.load(std::memory_order_relaxed) ? 0.f : y[j];
                }
                if (p7Enabled) p7.lateFeedNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tlf0).count();
            }
            VERB_PHASE(Early);
            if (portalsActive) renderPortals(ph, m);  // never runs (and never touches the output) without enabled portals
            for (int j = 0; j < m; ++j)
                for (int k = 0; k < 3; ++k) {
                    if (componentRamp[k] > 0) {
                        componentGain[k] += componentStep[k];
                        if (--componentRamp[k] == 0) componentGain[k] = componentTarget[k];
                    }
                    componentMix[(size_t)k * ctrl + j] = componentGain[k];
                }
            for (int group : emptyGroups)
                for (int r = 0; r < R; ++r) std::fill_n(out[group * R + r] + done, m, 0.f);
            if (coincidentOmni) {
                const auto trt0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                for (int row = 0; row < groupRows; ++row) {
                    float* acc = &tmpOut[(size_t)row * ctrl];
                    float* ear = &tmpEarly[(size_t)row * ctrl];
                    std::fill(acc, acc + m, 0.f);
                    std::fill(ear, ear + m, 0.f);
                }
                for (int s = 0; s < S; ++s) renderCoincidentTaps(s, ph, m);
                const auto trt1 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                if (p7Enabled) p7.renderTapsNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(trt1 - trt0).count();
                for (int row = 0; row < groupRows; ++row) {
                    const int r = row % R;
                    const int group = row / R;
                    const int channel = groupIds[(size_t)group] * R + r;
                    const auto tdf0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                    float* acc = &tmpOut[(size_t)row * ctrl];
                    float* ear = &tmpEarly[(size_t)row * ctrl];
                    diffuse(r, row, ear, m, diffG);
                    if (portalsActive) {
                        const float* pm = portalCur->mix.data() + (size_t)row * ctrl;
                        for (int j = 0; j < m; ++j) ear[j] += pm[j];
                    }
                    const auto tdf1 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                    if (p7Enabled) p7.diffuseNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(tdf1 - tdf0).count();
                    const size_t tr = tailMask + 1;
                    for (int j = 0; j < m; ++j) {
                        const float tg = tailGa + (tailGb - tailGa) * (float)(ph + j + 1) / (float)ctrl;
                        creativeDirect[(size_t)row*ctrl+j]=componentMix[j]*acc[j];
                        creativeTail[(size_t)row*ctrl+j]=tg*tailRing[(size_t)row*tr+((gcount+j)&tailMask)];
                        out[channel][done+j]=componentMix[j]*acc[j]+componentMix[ctrl+j]*ear[j]
                            +componentMix[2*ctrl+j]*tg*tailRing[(size_t)row*tr+((gcount+j)&tailMask)];
                    }
                    if (p7Enabled) p7.creativeWetNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tdf1).count();
                }
            } else {
                const auto trt0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                for (int row = 0; row < groupRows; ++row) {
                    float* acc = &tmpOut[(size_t)row * ctrl];
                    float* ear = &tmpEarly[(size_t)row * ctrl];
                    std::fill(acc, acc + m, 0.f);
                    std::fill(ear, ear + m, 0.f);
                }
                const int numGroups = (int)groupIds.size();
                for (int group = 0; group < numGroups; ++group) {
                    const int baseRow = group * R;
                    for (int s : groupSources[(size_t)group]) {
                        for (int r = 0; r < R; ++r) {
                            const int row = baseRow + r;
                            float* acc = &tmpOut[(size_t)row * ctrl];
                            float* ear = &tmpEarly[(size_t)row * ctrl];
                            for (int k = 0; k < M; ++k) renderTaps(s, r * M + k, ph, m, acc, ear);
                        }
                    }
                }
                if (M > 1) {
                    const float inv = 1.f / (float)M;
                    for (int row = 0; row < groupRows; ++row) {
                        float* acc = &tmpOut[(size_t)row * ctrl];
                        float* ear = &tmpEarly[(size_t)row * ctrl];
                        for (int j = 0; j < m; ++j) { acc[j] *= inv; ear[j] *= inv; }
                    }
                }
                const auto trt1 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                if (p7Enabled) p7.renderTapsNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(trt1 - trt0).count();
                for (int row = 0; row < groupRows; ++row) {
                    const int r = row % R;
                    const int group = row / R;
                    const int channel = groupIds[(size_t)group] * R + r;
                    const auto tdf0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                    float* acc = &tmpOut[(size_t)row * ctrl];
                    float* ear = &tmpEarly[(size_t)row * ctrl];
                    diffuse(r, row, ear, m, diffG);
                    if (portalsActive) {
                        const float* pm = portalCur->mix.data() + (size_t)row * ctrl;
                        for (int j = 0; j < m; ++j) ear[j] += pm[j];
                    }
                    const auto tdf1 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                    if (p7Enabled) p7.diffuseNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(tdf1 - tdf0).count();
                    const size_t tr = tailMask + 1;
                    for (int j = 0; j < m; ++j) {
                        const float tg = tailGa + (tailGb - tailGa) * (float)(ph + j + 1) / (float)ctrl;
                        creativeDirect[(size_t)row*ctrl+j]=componentMix[j]*acc[j];
                        creativeTail[(size_t)row*ctrl+j]=tg*tailRing[(size_t)row*tr+((gcount+j)&tailMask)];
                        // Preserve the exact pre-E1 arithmetic on the neutral path.
                        out[channel][done+j]=componentMix[j]*acc[j]+componentMix[ctrl+j]*ear[j]
                            +componentMix[2*ctrl+j]*tg*tailRing[(size_t)row*tr+((gcount+j)&tailMask)];
                    }
                    if (p7Enabled) p7.creativeWetNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tdf1).count();
                }
            }
            const auto tcw0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
            const double pd=requestedPredelay.load(std::memory_order_relaxed);
            const float width=(float)(requestedWidth.load(std::memory_order_relaxed)*.01);
            const float duck=(float)requestedDuck.load(std::memory_order_relaxed);
            const bool frozen=requestedFreeze.load(std::memory_order_relaxed);
            wetDuck.settings(requestedRelease.load(std::memory_order_relaxed));
            // The controller runs once. Its history and FDN state are independent
            // for each active group/receiver row.
            tailFreeze.setArmed(freezeAvailable.load(std::memory_order_relaxed));
            const float* heldTail = tailFreeze.process(creativeTail.data(), creativeHeld.data(), ctrl, groupRows, m, frozen)
                ? creativeHeld.data() : creativeTail.data();
            if (cfg.groups == 1) {
                for(int j=0;j<m;++j) {
                    wetPredelay.begin(pd);
                    float detector=0;
                    if(dryDetector)detector=dryDetector[done+j];
                    else {double power=0;for(int s=0;s<S;++s)power+=(double)in[s][done+j]*in[s][done+j];detector=(float)std::sqrt(power);}
                    const float dg=wetDuck.process(detector,duck);
                    const float wstep=1.f/(float)(.02*sr);
                    widthCurrent=std::abs(width-widthCurrent)<=wstep?width:widthCurrent+(width>widthCurrent?wstep:-wstep);
                    float* wet=creativeFrame.data();
                    bool neutral=true;
                    for(int r=0;r<R;++r) {
                        const float originalTail=creativeTail[(size_t)r*ctrl+j];
                        const float held=heldTail[(size_t)r*ctrl+j];
                        const float early=componentMix[ctrl+j]*tmpEarly[(size_t)r*ctrl+j];
                        const float raw=early+componentMix[2*ctrl+j]*held;
                        const float delayed=wetPredelay.process(r,raw);
                        wet[r]=delayed;
                        neutral&=held==originalTail&&delayed==raw;
                    }
                    if(widthCurrent!=1)for(auto pair:widthPairs)widthPair(wet[pair.first],wet[pair.second],widthCurrent);
                    if(!neutral||widthCurrent!=1||dg!=1)for(int r=0;r<R;++r)out[r][done+j]=creativeDirect[(size_t)r*ctrl+j]+wet[r]*dg;
                    wetPredelay.end();
                }
            } else {
                for (int j = 0; j < m; ++j) {
                    wetPredelay.begin(pd);
                    float detector = 0.f;
                    if (dryDetector) detector = dryDetector[done + j];
                    else {
                        double power = 0;
                        for (int s = 0; s < S; ++s) power += (double)in[s][done + j] * in[s][done + j];
                        detector = (float)std::sqrt(power);
                    }
                    const float dg = wetDuck.process(detector, duck);
                    const float wstep = 1.f / (float)(.02 * sr);
                    widthCurrent = std::abs(width - widthCurrent) <= wstep
                        ? width : widthCurrent + (width > widthCurrent ? wstep : -wstep);
                    for (size_t group = 0; group < groupIds.size(); ++group) {
                        const size_t first = group * R;
                        float* wet = creativeFrame.data() + first;
                        bool neutral = true;
                        for (int r = 0; r < R; ++r) {
                            const size_t channel = first + r;
                            const size_t i = channel * ctrl + j;
                            const float early = componentMix[ctrl + j] * tmpEarly[i];
                            const float held = heldTail[i];
                            const float raw = early + componentMix[2 * ctrl + j] * held;
                            wet[r] = wetPredelay.process((int)channel, raw);
                            neutral &= held == creativeTail[i] && wet[r] == raw;
                        }
                        if (widthCurrent != 1.f)
                            for (auto pair : widthPairs) widthPair(wet[pair.first], wet[pair.second], widthCurrent);
                        if (!neutral || widthCurrent != 1.f || dg != 1.f) {
                            float* const* output = out + groupIds[group] * R;
                            for (int r = 0; r < R; ++r)
                                output[r][done + j] = creativeDirect[(first + r) * ctrl + j] + wet[r] * dg;
                        }
                    }
                    wetPredelay.end();
                }
            }
            publishedDuck.store(wetDuck.reductionDb(),std::memory_order_relaxed);
            if (p7Enabled) p7.creativeWetNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tcw0).count();
            gcount += m;
            done += m;
            if (ph + m == ctrl) {
                VERB_PHASE(EndPeriod);
                const auto tep0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                endPeriod();
                if (p7Enabled) p7.endPeriodNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tep0).count();
            }
            if (gcount % B == 0) {
                const auto ttb0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                tailBlock();
                if (p7Enabled) p7.tailBlockNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - ttb0).count();
            } else if (B == 4 * ctrl && (gcount % ctrl) == 0) {
                VERB_PHASE(SliceOld);
                const auto ttb0 = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                tailSlice((int)((gcount % B) / ctrl) - 1);
                if (p7Enabled) p7.tailBlockNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - ttb0).count();
            }
        }
        VERB_PHASE(Other);
        publishedDiffractionMisses.store(baseEarlySolve.scratch.capacityMisses + quickScratch.capacityMisses,std::memory_order_relaxed);
        streamPos.store(gcount, std::memory_order_release);
        ++tailWorkCalls;
        tailWorkLast = tailWorkCur;
        tailWorkTotal += tailWorkCur;
        if (tailWorkCur > tailWorkMax) tailWorkMax = tailWorkCur;
        if (p7Enabled) p7.processTotalNs += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - tp0).count();
        VERB_PHASE_END();
    }
};

struct Engine::GroupRoutingUpdate {
    int groups = 1;
    std::vector<int> sourceGroups;
    std::vector<int> groupIds, sourceGroupIndex, emptyGroups;
    std::array<std::vector<int>, EngineConfig::maxGroups> groupSources;
    int groupRows = 0;
    std::array<int, EngineConfig::maxGroups> carryOldDense{{-1, -1, -1, -1}};
    std::vector<float> vHist, creativeTail, creativeDirect, creativeHeld, creativeFrame;
    std::vector<float> tmpEarly, tmpOut, tailTmp, tailRing;
    bool swapPredelay = false, swapFreeze = false;
    WetPredelay wetPredelay;
    TailFreeze tailFreeze;
    std::vector<std::unique_ptr<TailConv>> extraSconv;
    std::vector<std::vector<float>> extraMotionPreRe, extraMotionPreIm, extraMotionFreshPreRe, extraMotionFreshPreIm;
    struct EqScratch {
        std::vector<std::array<std::array<float, NB>, kBakeWinCount>> gain;
        std::vector<std::array<std::array<float, NB - 1>, kBakeWinCount>> lp;
        std::vector<uint64_t> seen;
    };
    std::vector<std::array<EqScratch, 3>> extraSlotEq;
    struct PortalRunUpdate {
        std::shared_ptr<Engine::Impl::PortalSlot> slot;
        std::shared_ptr<Engine::Impl::PortalFx> fx;
        std::vector<Engine::Impl::PortalSlot::Group> freshGroups;
        std::vector<Engine::Impl::PortalFx::Byp> freshFxGroups;
        std::vector<double> nextEchoSt, nextBypSt;
    };
    uint64_t portalSerial = 0;
    std::vector<PortalRunUpdate> portalRuns;
    std::vector<float> portalMix;
};

std::shared_ptr<Engine::GroupRoutingUpdate> Engine::prepareGroupRouting(
    int groups, const std::vector<int>& sourceGroups,
    const std::array<int, EngineConfig::maxGroups>& newGroupBus,
    const std::array<int, EngineConfig::maxGroups>& oldGroupBus)
{
    auto& q = *p_;
    if (groups < 1 || groups > EngineConfig::maxGroups) return {};
    if (!sourceGroups.empty() && sourceGroups.size() != (size_t)q.S) return {};
    auto upd = std::make_shared<GroupRoutingUpdate>();
    upd->groups = groups;
    upd->sourceGroups = sourceGroups;
    std::array<std::vector<int>, EngineConfig::maxGroups> sourcesByGroup;
    for (int s = 0; s < q.S; ++s) {
        const int g = sourceGroups.empty() ? 0 : sourceGroups[(size_t)s];
        if (g < 0 || g >= groups) return {};
        sourcesByGroup[(size_t)g].push_back(s);
    }
    upd->sourceGroupIndex.resize((size_t)q.S);
    for (int g = 0; g < groups; ++g) {
        if (sourcesByGroup[(size_t)g].empty() && groups > 1) {
            upd->emptyGroups.push_back(g);
            continue;
        }
        const size_t dense = upd->groupIds.size();
        upd->groupIds.push_back(g);
        upd->groupSources[dense] = std::move(sourcesByGroup[(size_t)g]);
        for (int s : upd->groupSources[dense]) upd->sourceGroupIndex[(size_t)s] = (int)dense;
    }
    upd->groupRows = (int)upd->groupIds.size() * q.R;
    const size_t newDenseCount = upd->groupIds.size();

    // Snapshot current topology and resource capacities under control locks (never blocks process()).
    std::vector<int> oldGroupIds;
    std::array<std::vector<int>, EngineConfig::maxGroups> oldGroupSources;
    size_t curSconvTotal = 0;
    bool needMotionScratch = false;
    std::shared_ptr<const Engine::Impl::PortalSet> portalSnap;
    {
        std::lock_guard<std::mutex> plk(q.portalMx);
        std::lock_guard<std::mutex> ilk(q.irSnapshotMx);
        oldGroupIds = q.groupIds;
        oldGroupSources = q.groupSources;
        if (q.shared) {
            curSconvTotal = q.sconv.size() + q.sconvPool.size();
            needMotionScratch = !q.sconv.empty() && !q.sconv[0]->motionPreRe.empty();
        }
        portalSnap = q.portalLatest;
    }

    const size_t oldDenseCount = oldGroupIds.size();
    std::array<bool, EngineConfig::maxGroups> oldUsed{};
    for (size_t nd = 0; nd < newDenseCount; ++nd) {
        const int nb = newGroupBus[(size_t)upd->groupIds[nd]];
        for (size_t od = 0; od < oldDenseCount; ++od) {
            if (oldUsed[od]) continue;
            if (oldGroupBus[(size_t)oldGroupIds[od]] != nb) continue;
            // Carry live history only if no source left this bus (newSources is a superset of oldSources).
            const auto& oldS = oldGroupSources[od];
            const auto& newS = upd->groupSources[nd];
            if (std::includes(newS.begin(), newS.end(), oldS.begin(), oldS.end())) {
                upd->carryOldDense[nd] = (int)od;
                oldUsed[od] = true;
                break;
            }
        }
    }

    // Prepare lightweight per-row audio scratch off the audio thread.
    const size_t rows = (size_t)upd->groupRows;
    const int ctrl = q.cfg.ctrlInterval;
    upd->vHist.assign(rows * (q.vMask + 1), 0.f);
    upd->creativeTail.assign(rows * (size_t)ctrl, 0.f);
    upd->creativeDirect.assign(rows * (size_t)ctrl, 0.f);
    upd->creativeHeld.assign(rows * (size_t)ctrl, 0.f);
    upd->creativeFrame.assign(rows, 0.f);
    upd->tmpEarly.assign(rows * (size_t)ctrl, 0.f);
    upd->tmpOut.assign(rows * (size_t)ctrl, 0.f);
    upd->tailTmp.assign(rows * (size_t)q.B, 0.f);
    upd->tailRing.assign(rows * (q.tailMask + 1), 0.f);

    if (newDenseCount != oldDenseCount) {
        upd->swapPredelay = true;
        upd->wetPredelay.prepare(q.sr, upd->groupRows);
        upd->swapFreeze = true;
        upd->tailFreeze.prepare(q.sr, q.R, ctrl, (int)newDenseCount);
        FreezeDecayFit fit;  // reuse the newest published fit (same bank setRoomDecay would fit)
        if (q.freezeDecay.latest(fit)) upd->tailFreeze.installRoomDecay(fit);
    }

    // Allocate missing shared-tail convolvers only if capacity grows above previously pooled maximum.
    if (q.shared) {
        const int P = q.tailPartitionsMax;
        const int bins = (q.B + 1 + 15) & ~15;
        const size_t needTotal = (size_t)upd->groupRows;
        if (needTotal > curSconvTotal) {
            const size_t extra = needTotal - curSconvTotal;
            upd->extraSconv.reserve(extra);
            for (size_t k = 0; k < extra; ++k) {
                auto conv = std::make_unique<TailConv>();
                auto& t = *conv;
                t.B = q.B; t.P = P; t.R = 1; t.bins = bins;
                t.fdlRe.assign((size_t)P * (size_t)bins, 0.f);
                t.fdlIm.assign((size_t)P * (size_t)bins, 0.f);
                t.prevIn.assign((size_t)q.B, 0.f);
                t.inAcc.assign((size_t)q.B, 0.f);
                t.freshRe.assign(t.fdlRe.size(), 0.f);
                t.freshIm.assign(t.fdlIm.size(), 0.f);
                t.freshPrev.assign((size_t)q.B, 0.f);
                t.freshIn.assign((size_t)q.B, 0.f);
                t.fdlNz.assign((size_t)P, 0);
                t.freshNz.assign((size_t)P, 0);
                t.preRe.assign((size_t)bins, 0.f);
                t.preIm.assign((size_t)bins, 0.f);
                t.preFreshRe.assign((size_t)bins, 0.f);
                t.preFreshIm.assign((size_t)bins, 0.f);
                t.preCurSlot = -1; t.preHoSlot = -1; t.preDoneQ = 0;
                upd->extraSconv.push_back(std::move(conv));
            }
        }
        // Always prepare enough lightweight motion scratch in case MotionTail is active/preparing.
        if (needMotionScratch || (q.motionRequest.load(std::memory_order_relaxed) & 1)) {
            const size_t scratch = (size_t)kBakeWinCount * (size_t)bins;
            const size_t count = (size_t)upd->groupRows;
            upd->extraMotionPreRe.resize(count);
            upd->extraMotionPreIm.resize(count);
            upd->extraMotionFreshPreRe.resize(count);
            upd->extraMotionFreshPreIm.resize(count);
            upd->extraSlotEq.resize(count);
            for (size_t i = 0; i < count; ++i) {
                upd->extraMotionPreRe[i].assign(scratch, 0.f);
                upd->extraMotionPreIm[i].assign(scratch, 0.f);
                upd->extraMotionFreshPreRe[i].assign(scratch, 0.f);
                upd->extraMotionFreshPreIm[i].assign(scratch, 0.f);
                for (int sl = 0; sl < 3; ++sl) {
                    auto& eq = upd->extraSlotEq[i][(size_t)sl];
                    eq.gain.assign(1, {});
                    for (auto& w : eq.gain.front()) w.fill(1.f);
                    eq.lp.assign(1, {});
                    eq.seen.assign(1, ~0ull);
                }
            }
        }
    }

    // Prepare portal group buffers off the audio thread. When shrinking (e.g. 15 -> 9) and carrying
    // active buses, zero fresh portal delay lines are allocated.
    if (portalSnap && !portalSnap->runs.empty()) {
        upd->portalSerial = portalSnap->serial;
        if (portalSnap->mix.size() < rows * (size_t)ctrl)
            upd->portalMix.assign(rows * (size_t)ctrl, 0.f);
        size_t freshCount = 0;
        for (size_t nd = 0; nd < newDenseCount; ++nd)
            if (upd->carryOldDense[nd] < 0) ++freshCount;
        upd->portalRuns.reserve(portalSnap->runs.size());
        for (const auto& run : portalSnap->runs) {
            GroupRoutingUpdate::PortalRunUpdate pru;
            pru.slot = run.slot;
            pru.fx = run.fx;
            const size_t curGrpSize = run.slot ? run.slot->grp.size() : 0;
            const size_t extraGrow = newDenseCount > curGrpSize ? (newDenseCount - curGrpSize) : 0;
            const size_t makeCount = std::max(freshCount, extraGrow);
            if (run.slot && makeCount > 0) {
                pru.freshGroups.reserve(makeCount);
                for (size_t k = 0; k < makeCount; ++k)
                    pru.freshGroups.push_back(q.makePortalGroup(*run.slot));
            }
            if (run.fx) {
                if (makeCount > 0) {
                    pru.freshFxGroups.reserve(makeCount);
                    for (size_t k = 0; k < makeCount; ++k)
                        pru.freshFxGroups.push_back(q.makePortalFxGroup(*run.fx));
                }
                const size_t stGroups = std::max(newDenseCount, run.fx->grp.size());
                pru.nextEchoSt.assign(stGroups * Engine::Impl::kFxChainGroupStride, 0.0);
                pru.nextBypSt.assign(stGroups * Engine::Impl::kFxChainGroupStride, 0.0);
            }
            upd->portalRuns.push_back(std::move(pru));
        }
    }
    return upd;
}

void Engine::commitGroupRouting(
    std::shared_ptr<GroupRoutingUpdate>& update,
    const std::function<void(const std::function<void()>&)>& withAudioLock)
{
    if (!update) return;
    auto& q = *p_;
    auto& upd = *update;
    // Strict lock hierarchy: portalMx -> irSnapshotMx -> caller's audio lock (engineLock).
    std::lock_guard<std::mutex> plk(q.portalMx);
    std::lock_guard<std::mutex> ilk(q.irSnapshotMx);

    auto apply = [&]() noexcept {
        const size_t newDenseCount = upd.groupIds.size();
        const int newGroupRows = upd.groupRows;

        q.cfg.groups = upd.groups;
        q.cfg.sourceGroups.swap(upd.sourceGroups);
        q.groupIds.swap(upd.groupIds);
        q.sourceGroupIndex.swap(upd.sourceGroupIndex);
        q.emptyGroups.swap(upd.emptyGroups);
        for (int g = 0; g < EngineConfig::maxGroups; ++g)
            q.groupSources[(size_t)g].swap(upd.groupSources[(size_t)g]);
        q.groupRows = newGroupRows;

        const size_t vStride = q.vMask + 1;
        const size_t tStride = q.tailMask + 1;
        for (size_t nd = 0; nd < newDenseCount; ++nd) {
            const int od = upd.carryOldDense[nd];
            if (od < 0) continue;
            const size_t srcRows = (size_t)od * (size_t)q.R;
            const size_t dstRows = nd * (size_t)q.R;
            const size_t copyV = (size_t)q.R * vStride;
            const size_t copyT = (size_t)q.R * tStride;
            if ((srcRows + (size_t)q.R) * vStride <= q.vHist.size() && (dstRows + (size_t)q.R) * vStride <= upd.vHist.size())
                std::memcpy(upd.vHist.data() + dstRows * vStride, q.vHist.data() + srcRows * vStride, copyV * sizeof(float));
            if ((srcRows + (size_t)q.R) * tStride <= q.tailRing.size() && (dstRows + (size_t)q.R) * tStride <= upd.tailRing.size())
                std::memcpy(upd.tailRing.data() + dstRows * tStride, q.tailRing.data() + srcRows * tStride, copyT * sizeof(float));
        }

        q.vHist.swap(upd.vHist);
        q.creativeTail.swap(upd.creativeTail);
        q.creativeDirect.swap(upd.creativeDirect);
        q.creativeHeld.swap(upd.creativeHeld);
        q.creativeFrame.swap(upd.creativeFrame);
        q.tmpEarly.swap(upd.tmpEarly);
        q.tmpOut.swap(upd.tmpOut);
        q.tailTmp.swap(upd.tailTmp);
        q.tailRing.swap(upd.tailRing);
        if (upd.swapPredelay) std::swap(q.wetPredelay, upd.wetPredelay);
        if (upd.swapFreeze) {
            std::swap(q.tailFreeze, upd.tailFreeze);
            q.tailFreeze.setArmed(q.freezeAvailable.load(std::memory_order_relaxed));
        }

        // Build bijective permutation over max(oldDenseCount, newDenseCount) so pairwise swaps never lose storage.
        const auto buildPerm = [&](size_t cap) {
            std::array<int, EngineConfig::maxGroups> perm{};
            std::array<bool, EngineConfig::maxGroups> used{};
            for (size_t i = 0; i < cap; ++i) perm[i] = -1;
            for (size_t nd = 0; nd < newDenseCount; ++nd) {
                const int od = upd.carryOldDense[nd];
                if (od >= 0 && (size_t)od < cap && !used[(size_t)od]) {
                    perm[nd] = od;
                    used[(size_t)od] = true;
                }
            }
            size_t nextFree = 0;
            for (size_t i = 0; i < cap; ++i) {
                if (perm[i] >= 0) continue;
                while (nextFree < cap && used[nextFree]) ++nextFree;
                perm[i] = (int)nextFree;
                used[nextFree] = true;
            }
            return perm;
        };

        if (q.shared && q.R > 0) {
            // Pull enough pre-allocated TailConvs from pool / update so sconv covers max(old, new).
            const size_t targetCapRows = std::max(q.sconv.size(), (size_t)newGroupRows);
            while (q.sconv.size() < targetCapRows && !q.sconvPool.empty()) {
                q.sconv.push_back(std::move(q.sconvPool.back()));
                q.sconvPool.pop_back();
            }
            while (q.sconv.size() < targetCapRows && !upd.extraSconv.empty()) {
                q.sconv.push_back(std::move(upd.extraSconv.back()));
                upd.extraSconv.pop_back();
            }
            const size_t availDense = q.sconv.size() / (size_t)q.R;
            auto perm = buildPerm(availDense);
            // Apply permutation to FDL & pre-slice buffers via pairwise swaps (never moves Slot ownership in sconv[0..R-1]).
            auto swapFdl = [](TailConv& a, TailConv& b) noexcept {
                a.fdlRe.swap(b.fdlRe); a.fdlIm.swap(b.fdlIm); a.fdlNz.swap(b.fdlNz);
                a.prevIn.swap(b.prevIn); a.inAcc.swap(b.inAcc);
                a.freshRe.swap(b.freshRe); a.freshIm.swap(b.freshIm); a.freshNz.swap(b.freshNz);
                a.freshPrev.swap(b.freshPrev); a.freshIn.swap(b.freshIn);
                a.preRe.swap(b.preRe); a.preIm.swap(b.preIm);
                a.preFreshRe.swap(b.preFreshRe); a.preFreshIm.swap(b.preFreshIm);
                a.motionPreRe.swap(b.motionPreRe); a.motionPreIm.swap(b.motionPreIm);
                a.motionFreshPreRe.swap(b.motionFreshPreRe); a.motionFreshPreIm.swap(b.motionFreshPreIm);
                std::swap(a.preCurSlot, b.preCurSlot);
                std::swap(a.preHoSlot, b.preHoSlot);
                std::swap(a.prePendingSlot, b.prePendingSlot);
                std::swap(a.preDoneQ, b.preDoneQ);
                std::swap(a.preSplit, b.preSplit);
                std::swap(a.preFreshSplit, b.preFreshSplit);
                std::swap(a.motionSlices, b.motionSlices);
                std::swap(a.motionIncomingSlices, b.motionIncomingSlices);
                std::swap(a.motionActivePre, b.motionActivePre);
                std::swap(a.motionIncomingPre, b.motionIncomingPre);
                std::swap(a.motionSplit, b.motionSplit);
                std::swap(a.motionFreshSplit, b.motionFreshSplit);
            };
            std::array<int, EngineConfig::maxGroups> curAt{};
            for (size_t i = 0; i < availDense; ++i) curAt[i] = (int)i;
            for (size_t dst = 0; dst < availDense; ++dst) {
                const int want = perm[dst];
                size_t src = dst;
                while (src < availDense && curAt[src] != want) ++src;
                if (src < availDense && src != dst) {
                    for (int r = 0; r < q.R; ++r) {
                        const size_t a = dst * (size_t)q.R + (size_t)r;
                        const size_t b = src * (size_t)q.R + (size_t)r;
                        swapFdl(*q.sconv[a], *q.sconv[b]);
                        q.swapMotionLanes(a, b);
                    }
                    std::swap(curAt[dst], curAt[src]);
                }
            }
            // Park excess group convolvers in sconvPool (no deallocation under audio lock).
            while (q.sconv.size() > (size_t)newGroupRows) {
                q.sconvPool.push_back(std::move(q.sconv.back()));
                q.sconv.pop_back();
            }
            // Sync metadata & clear FDL nonzero flags for any non-carried group.
            size_t motionIdx = 0;
            for (size_t d = 0; d < newDenseCount; ++d) {
                const bool carried = upd.carryOldDense[d] >= 0;
                for (int r = 0; r < q.R; ++r) {
                    const size_t row = d * (size_t)q.R + (size_t)r;
                    TailConv& conv = *q.sconv[row];
                    const TailConv& owner = *q.sconv[(size_t)r];
                    conv.group = (int)d;
                    conv.bakeSource = r;
                    if (d > 0) {
                        conv.head = owner.head;
                        conv.cur = owner.cur;
                        conv.prev = owner.prev;
                        conv.curAtomic.store(owner.curAtomic.load(std::memory_order_relaxed), std::memory_order_relaxed);
                        conv.appliedRevision.store(owner.appliedRevision.load(std::memory_order_relaxed), std::memory_order_relaxed);
                        conv.appliedScene.store(owner.appliedScene.load(std::memory_order_relaxed), std::memory_order_relaxed);
                        conv.hoSlot = owner.hoSlot;
                        conv.hoAge = owner.hoAge;
                        conv.inputStart = owner.inputStart;
                        conv.inputFadeBlocks = owner.inputFadeBlocks;
                        conv.legacyHandover = owner.legacyHandover;
                        conv.longN = owner.longN;
                        conv.longAt = owner.longAt;
                        conv.longFromPending = owner.longFromPending;
                        conv.bandRho = owner.bandRho;
                        conv.publishedHandover.store(owner.publishedHandover.load(std::memory_order_relaxed), std::memory_order_relaxed);
                        for (int sl = 0; sl < 3; ++sl) {
                            conv.slot[sl].shareImpulse(owner.slot[sl]);
                            if (!owner.slot[sl].bakeEqGain.empty() && conv.slot[sl].bakeEqGain.empty() && motionIdx < upd.extraSlotEq.size()) {
                                conv.slot[sl].bakeEqGain.swap(upd.extraSlotEq[motionIdx][(size_t)sl].gain);
                                conv.slot[sl].bakeEqLp.swap(upd.extraSlotEq[motionIdx][(size_t)sl].lp);
                                conv.slot[sl].bakeEqSeen.swap(upd.extraSlotEq[motionIdx][(size_t)sl].seen);
                            }
                        }
                        if (!owner.motionPreRe.empty() && conv.motionPreRe.empty() && motionIdx < upd.extraMotionPreRe.size()) {
                            conv.motionPreRe.swap(upd.extraMotionPreRe[motionIdx]);
                            conv.motionPreIm.swap(upd.extraMotionPreIm[motionIdx]);
                            conv.motionFreshPreRe.swap(upd.extraMotionFreshPreRe[motionIdx]);
                            conv.motionFreshPreIm.swap(upd.extraMotionFreshPreIm[motionIdx]);
                        }
                        ++motionIdx;
                    }
                    if (!carried) {
                        conv.preDoneQ = 0;
                        conv.motionSlices = conv.motionIncomingSlices = 0;
                        conv.prePendingSlot = -1;
                        std::fill(conv.fdlNz.begin(), conv.fdlNz.end(), uint8_t(0));
                        std::fill(conv.freshNz.begin(), conv.freshNz.end(), uint8_t(0));
                        std::fill(conv.prevIn.begin(), conv.prevIn.end(), 0.f);
                        std::fill(conv.inAcc.begin(), conv.inAcc.end(), 0.f);
                        std::fill(conv.freshPrev.begin(), conv.freshPrev.end(), 0.f);
                        std::fill(conv.freshIn.begin(), conv.freshIn.end(), 0.f);
                        q.resetMotionLanes(row);
                    } else if (conv.motionPreRe.size() != owner.motionPreRe.size()) {
                        conv.motionSlices = 0;
                    }
                }
            }
        }

        // Update live portal buffers in lock-step with groupIds.
        if (const Engine::Impl::PortalSet* ps = q.portalPending.exchange(nullptr, std::memory_order_acq_rel)) {
            q.portalCur = ps;
            q.portalAck.store(ps->serial, std::memory_order_release);
        }
        if (q.portalLatest && q.portalLatest->serial == upd.portalSerial) {
            if (!upd.portalMix.empty()) q.portalLatest->mix.swap(upd.portalMix);
            for (auto& pru : upd.portalRuns) {
                if (pru.slot) {
                    auto& grp = pru.slot->grp;
                    const size_t oldSize = grp.size();
                    size_t freshIdx = 0;
                    while (grp.size() < newDenseCount && freshIdx < pru.freshGroups.size())
                        grp.push_back(std::move(pru.freshGroups[freshIdx++]));
                    const size_t cap = grp.size();
                    std::array<bool, EngineConfig::maxGroups> isFresh{};
                    for (size_t i = oldSize; i < cap; ++i) isFresh[i] = true;
                    auto perm = buildPerm(cap);
                    std::array<int, EngineConfig::maxGroups> curAt{};
                    for (size_t i = 0; i < cap; ++i) curAt[i] = (int)i;
                    for (size_t dst = 0; dst < cap; ++dst) {
                        const int want = perm[dst];
                        size_t src = dst;
                        while (src < cap && curAt[src] != want) ++src;
                        if (src < cap && src != dst) {
                            std::swap(grp[dst], grp[src]);
                            std::swap(isFresh[dst], isFresh[src]);
                            std::swap(curAt[dst], curAt[src]);
                        }
                    }
                    for (size_t nd = 0; nd < newDenseCount && nd < grp.size(); ++nd) {
                        if (upd.carryOldDense[nd] < 0 && !isFresh[nd] && freshIdx < pru.freshGroups.size())
                            std::swap(grp[nd], pru.freshGroups[freshIdx++]);
                    }
                }
                if (pru.fx) {
                    auto& fgrp = pru.fx->grp;
                    const size_t oldSize = fgrp.size();
                    size_t freshIdx = 0;
                    while (fgrp.size() < newDenseCount && freshIdx < pru.freshFxGroups.size())
                        fgrp.push_back(std::move(pru.freshFxGroups[freshIdx++]));
                    const size_t cap = fgrp.size();
                    std::array<bool, EngineConfig::maxGroups> isFresh{};
                    for (size_t i = oldSize; i < cap; ++i) isFresh[i] = true;
                    auto perm = buildPerm(cap);
                    std::array<int, EngineConfig::maxGroups> curAt{};
                    for (size_t i = 0; i < cap; ++i) curAt[i] = (int)i;
                    for (size_t dst = 0; dst < cap; ++dst) {
                        const int want = perm[dst];
                        size_t src = dst;
                        while (src < cap && curAt[src] != want) ++src;
                        if (src < cap && src != dst) {
                            std::swap(fgrp[dst], fgrp[src]);
                            std::swap(isFresh[dst], isFresh[src]);
                            std::swap(curAt[dst], curAt[src]);
                        }
                    }
                    for (size_t nd = 0; nd < newDenseCount && nd < fgrp.size(); ++nd) {
                        if (upd.carryOldDense[nd] < 0 && !isFresh[nd] && freshIdx < pru.freshFxGroups.size())
                            std::swap(fgrp[nd], pru.freshFxGroups[freshIdx++]);
                    }
                    const size_t stride = Engine::Impl::kFxChainGroupStride;
                    for (size_t nd = 0; nd < newDenseCount; ++nd) {
                        const int od = upd.carryOldDense[nd];
                        if (od >= 0 && ((size_t)od + 1) * stride <= pru.fx->echoD.st.size()
                            && (nd + 1) * stride <= pru.nextEchoSt.size()) {
                            std::copy_n(pru.fx->echoD.st.data() + (size_t)od * stride, stride,
                                        pru.nextEchoSt.data() + nd * stride);
                        }
                        if (od >= 0 && ((size_t)od + 1) * stride <= pru.fx->bypD.st.size()
                            && (nd + 1) * stride <= pru.nextBypSt.size()) {
                            std::copy_n(pru.fx->bypD.st.data() + (size_t)od * stride, stride,
                                        pru.nextBypSt.data() + nd * stride);
                        }
                    }
                    pru.fx->echoD.st.swap(pru.nextEchoSt);
                    pru.fx->bypD.st.swap(pru.nextBypSt);
                }
            }
            if (q.portalCur != q.portalLatest.get()) {
                q.portalCur = q.portalLatest.get();
                q.portalAck.store(q.portalLatest->serial, std::memory_order_release);
            }
        }
    };

    withAudioLock(apply);
}

Engine::Engine(const Scene& scene, const EngineConfig& cfg) : p_(new Impl(scene, cfg)) {}
Engine::~Engine() = default;
int Engine::numSources() const { return p_->S; }
int Engine::numReceivers() const { return p_->R; }
int Engine::numGroups() const { return p_->cfg.groups; }
int Engine::groupOf(int source) const { return p_->groupIds[(size_t)p_->sourceGroupIndex[(size_t)source]]; }
double Engine::sampleRate() const { return p_->sr; }
double Engine::tailSeconds() const {
    const auto samples = p_->audibleStateSamples.load(std::memory_order_relaxed);
    return std::max(samples ? samples / p_->sr : p_->renderedSeconds.load(), p_->portalTailSec.load());
}
void Engine::setSceneState(double x) noexcept {
    p_->statePosition.store(clampTo(x, 0., 1., 0.), std::memory_order_relaxed);
}

StateTailRender Engine::stateTailRender() const noexcept {
    return p_->audibleStateRender.load(std::memory_order_relaxed);
}
bool Engine::sceneStatesPauseBake() const noexcept {
    return p_->stateBakePaused.load(std::memory_order_acquire);
}
StateTailStatus Engine::stateTailStatus() const {
    auto& q = *p_;
    std::shared_ptr<const World> world;
    { std::lock_guard<std::mutex> lock(q.worldMx); world = q.latest; }
    StateTailStatus status;
    if (world->sc.stateAxes.empty()) return status;
    {
        std::lock_guard<std::mutex> lock(q.stateStatusMx);
        if (q.stateStatusScene == world->serial) status = q.stateStatus;
        else {
            const bool haveStatus = q.stateStatus.keyCount > 0;
            const bool liveMotion = (q.motionRequest.load(std::memory_order_relaxed) & 1) && !q.cfg.manualWorker;
            if (haveStatus && liveMotion) status = q.stateStatus;
            else {
                status.phase = haveStatus ? StateTailPhase::Stale : StateTailPhase::Preparing;
                status.reasonCode = haveStatus ? "state-rebuilding" : "";
            }
            const auto& keys = world->sc.stateAxes.front().keys;
            status.keyCount = (int)keys.size();
            for (size_t i = 0; i < keys.size(); ++i) {
                const auto sameKey = [&](const StateTailStatus::Key& old) { return old.ready && old.index == keys[i].index; };
                const auto end = q.stateStatus.keys.begin() + q.stateStatus.keyCount;
                const bool ready = liveMotion && std::any_of(q.stateStatus.keys.begin(), end, sameKey);
                status.keys[i] = {keys[i].index, keys[i].pos, ready};
            }
        }
    }
    status.selectedKey = q.audibleStateKey.load(std::memory_order_relaxed);
    status.bakePaused = world->pauseBake;
    return status;
}
void Engine::setPortals(const std::vector<Portal>& portals) { p_->setPortalsImpl(portals); }
void Engine::setSourcePosition(int s, double x, double y, double z) {
    p_->params[s * 4 + 0].store(x); p_->params[s * 4 + 1].store(y); p_->params[s * 4 + 2].store(z);
}
bool Engine::setScene(const Scene& s) { return p_->setScene(s,p_->currentAbsorption.load(),{}); }
bool Engine::setScene(const Scene& s, double absorption, const std::function<bool()>& cancelled, double poseScale) { return p_->setScene(s,absorption,cancelled,poseScale); }
void Engine::setReceiverSpread(double m) { p_->params[p_->S * 4 + 4].store(m); }
void Engine::setEarlyLevel(double dB) { p_->params[p_->S * 4 + 5].store(dB); }
void Engine::setEarlyDiffusion(double a) { p_->params[p_->S * 4 + 6].store(a); }
void Engine::setEco(bool enabled) noexcept {
    p_->ecoConfigVersion.fetch_add(1, std::memory_order_acq_rel);
    p_->reqEcoMode.store(enabled, std::memory_order_relaxed);
    p_->ecoConfigVersion.fetch_add(1, std::memory_order_release);
}
bool Engine::eco() const noexcept { return p_->reqEcoMode.load(std::memory_order_acquire); }
void Engine::setEcoConfig(bool enabled, int flags, double pruneEps,
                          double linearDelayMs, int keepFirstN) noexcept {
    p_->ecoConfigVersion.fetch_add(1, std::memory_order_acq_rel);
    p_->reqEcoFlags.store(flags, std::memory_order_relaxed);
    p_->reqEcoPruneEps.store(pruneEps, std::memory_order_relaxed);
    p_->reqEcoLinearDelayMs.store(linearDelayMs, std::memory_order_relaxed);
    p_->reqEcoKeepFirstN.store(keepFirstN, std::memory_order_relaxed);
    p_->reqEcoMode.store(enabled, std::memory_order_relaxed);
    p_->ecoConfigVersion.fetch_add(1, std::memory_order_release);
}
void Engine::setTailLevel(double dB) { p_->params[p_->S * 5 + 8].store(dB); }
void Engine::acknowledgePoseScale(double scale){p_->poseScaleReady.store(scale,std::memory_order_release);}
void Engine::setCreativeWet(double pd,double width,bool freeze,double duck,double release) {
    p_->requestedPredelay.store(clampTo(pd,0.,250.,0.),std::memory_order_relaxed);
    p_->requestedWidth.store(clampTo(width,0.,200.,100.),std::memory_order_relaxed);
    p_->requestedFreeze.store(freeze,std::memory_order_relaxed);
    p_->requestedDuck.store(clampTo(duck,0.,24.,0.),std::memory_order_relaxed);
    p_->requestedRelease.store(clampTo(release,50.,2000.,300.),std::memory_order_relaxed);
}
float Engine::duckReductionDb() const {return p_->publishedDuck.load(std::memory_order_relaxed);}
void Engine::setFreezeAvailable(bool available) {p_->freezeAvailable.store(available,std::memory_order_relaxed);}
void Engine::setSoloMask(int mask) { p_->soloMask.store(mask & 7, std::memory_order_relaxed); }
void Engine::setReverbMix(double amount) { p_->reverbMix.store((float)clampTo(amount, 0.0, 1.0, 1.0), std::memory_order_relaxed); }
void Engine::setTailQuality(int rays, bool adaptive) {
    const int bounded = std::clamp(rays, 8000, 384000);
    if ((p_->motionRequest.load(std::memory_order_acquire) & 1) &&
        p_->requestedRays.load() == bounded && p_->requestedAdaptive.load() == adaptive) return;
    p_->requestedRays.store(bounded);
    p_->requestedAdaptive.store(adaptive);
    p_->traceQualitySerial.fetch_add(1, std::memory_order_release);
    p_->qualitySerial.fetch_add(1, std::memory_order_release);
}
void Engine::setDecayMultipliers(double low, double mid, double high) {
    const double v[] = {low,mid,high}; bool changed = false;
    for (int g=0;g<3;++g) {
        const double x = clampTo(v[g],.3,3.,1.);
        if (p_->requestedDecay[g].exchange(x, std::memory_order_relaxed) != x) changed = true;
    }
    if (changed) p_->qualitySerial.fetch_add(1,std::memory_order_release);
}
void Engine::setDopplerStrength(double k) { p_->params[p_->S * 4 + 7].store(k); }
void Engine::setSourcePattern(int s, double p) { if (s >= 0 && s < p_->S) p_->params[p_->S * 4 + 8 + s].store(p); }
void Engine::setSourceDirectivity(int s, std::shared_ptr<const DirectivityProfile> profile, double amount,
                                  double effectivePattern, double aimAzDeg, double aimElDeg, double aimRollDeg) {
    if (s < 0 || s >= p_->S) return;
    const bool hasProf = profile != nullptr;
    const double az = hasProf ? clampTo(aimAzDeg, -180.0, 180.0, 0.0) : 0.0;
    const double el = hasProf ? clampTo(aimElDeg, -90.0, 90.0, 0.0) : 0.0;
    const double roll = hasProf ? clampTo(aimRollDeg, -180.0, 180.0, 0.0) : 0.0;
    DirectivityState state{std::move(profile), clampTo(amount, 0.0, 1.0, 1.0),
        std::isfinite(effectivePattern) ? clampTo(effectivePattern,0.,1.,0.) : 0., std::isfinite(effectivePattern),
        az, el, roll};
    const auto old=p_->srcs[(size_t)s]->directivityState.controlRead();
    const double legacy=p_->params[p_->S*4+8+s].load();
    const bool acousticChange=old.profile!=state.profile || old.amount!=state.amount
        || old.aimAzDeg!=state.aimAzDeg || old.aimElDeg!=state.aimElDeg || old.aimRollDeg!=state.aimRollDeg
        || (old.fixedPattern?old.pattern:legacy)!=(state.fixedPattern?state.pattern:legacy);
    if (state.fixedPattern) p_->params[p_->S*4+8+s].store(state.pattern);
    if (p_->srcs[(size_t)s]->directivityState.publish(std::move(state))) {
        p_->srcs[(size_t)s]->directivitySerial.fetch_add(1,std::memory_order_release);
        if(acousticChange) {
            p_->traceQualitySerial.fetch_add(1, std::memory_order_release);
            p_->qualitySerial.fetch_add(1, std::memory_order_release);
        }
    } // workers, motion and baked tables invalidate together
}
void Engine::setSourceAzimuth(int s, double deg) { p_->params[s * 4 + 3].store(deg); }
void Engine::setListener(double x, double y, double z, double yaw) {
    int o = p_->S * 4;
    p_->params[o].store(x); p_->params[o + 1].store(y); p_->params[o + 2].store(z); p_->params[o + 3].store(yaw);
}
void Engine::notifyJump() { p_->jumpSerial.fetch_add(1, std::memory_order_acq_rel); }

void Engine::requestDirectOcclusion(std::uint64_t points, bool reset) noexcept {
    if (points == p_->occlusionPoints && (!points || !reset)) return;
    if (reset) {
        p_->occlusion.fill({});
    } else {
        const auto removed = p_->occlusionPoints & ~points;
        for (int s = 0; s < kDirectOcclusionPoints; ++s)
            if (removed & (std::uint64_t{1} << s)) p_->occlusion[(size_t)s].valid = false;
    }
    p_->occlusionPoints = points;
    if (points == 0) p_->occlusionReceiverCount = 0;
}

const Engine::DirectOcclusionSnapshot* Engine::directOcclusionSnapshot() const noexcept {
    if (!p_->occlusionPoints || p_->pendingWorld.load(std::memory_order_acquire) ||
        p_->jumpSerial.load(std::memory_order_acquire) != p_->audioJumpSeen)
        return nullptr;
    if (p_->M > 1 && p_->lastSpread != std::clamp(p_->params[p_->S * 4 + 4].load(std::memory_order_relaxed), 0.0, 3.0))
        return nullptr;
    return &p_->occlusion;
}
void Engine::process(const float* const* in, float* const* out, int n, const float* detector,
                     double portalAllDb, const PortalLevelDelta* portalLevels, int portalLevelCount,
                     bool resetOverlays, const DirectivityAmountOverlay* directivityAmounts) {
    p_->process(in, out, n, detector, portalAllDb, portalLevels, portalLevelCount, resetOverlays, directivityAmounts);
}
bool Engine::directivityAmountAvailable(int point) const noexcept {
    return point >= 0 && point < p_->S && p_->spDirCache[(size_t)point] != nullptr;
}
bool Engine::portalLevelAvailable(int id) const noexcept { return p_->portalLevelAvailable(id); }
bool Engine::portalFxProbe(int id, PortalFxProbe& out) const noexcept { return p_->portalFxProbe(id, out); }
int Engine::activeTaps() const { return p_->tapsActive; }
int Engine::tailRefreshCount() const { return p_->refreshCount.load(); }
bool Engine::autoLevelMoving() const {return p_->streamPos.load(std::memory_order_relaxed)<p_->autoMovingUntil.load(std::memory_order_relaxed);}
std::shared_ptr<const AutoLevelEnergy> Engine::autoLevelEnergy() const { return std::atomic_load(&p_->autoEnergy); }
void Engine::runWorkerStep() {
    if (p_->shared) p_->sharedWorkerStep(); else p_->perSourceWorkerStep();
    p_->runBakeWorker();
    p_->stateWorkerStep();
}
Engine::MotionGraphBankInfo Engine::motionGraphBankInfo() const { return p_->motionGraphInfo(); }
Engine::MotionGraphPlay Engine::motionGraphPlay() const { return p_->motionGraphPlayInfo(); }
Engine::MotionStats Engine::motionStats() const {
    MotionStats m;
    const auto& q = *p_;
    m.legacySwaps = q.stLegacySwaps.load(); m.transitionsStarted = q.stTransStarted.load(); m.transitionsDone = q.stTransDone.load();
    m.estimates = q.stEstimates.load(); m.held = q.stHeld.load(); m.published = q.stPublished.load(); m.accepted = q.stAccepted.load();
    m.retraceCancelled = q.stCancelled.load(); m.transState = q.transState.load(); m.audioEpoch = q.audioEpoch.load();
    m.lastEstimateMs = q.stLastEstMs.load(); m.maxEstimateMs = q.stMaxEstMs.load(); m.lastRetraceMs = q.stLastRetraceMs.load(); m.maxRetraceMs = q.stMaxRetraceMs.load();
    m.lastEstimateWork = q.stLastWork.load();
    for (int i = 0; i < 4; ++i) m.refListener[i] = q.stRefLst[(size_t)i].load();
    return m;
}
uint64_t Engine::lateStateHash() const {
    const auto& q = *p_;
    uint64_t h = 1469598103934665603ull;
    auto add = [&](const void* d, size_t n) { auto b = (const unsigned char*)d; for (size_t i = 0; i < n; ++i) { h ^= b[i]; h *= 1099511628211ull; } };
    std::vector<const TailConv*> convs;
    if (q.shared) for (int r = 0; r < q.R; ++r) convs.push_back(q.sconv[(size_t)r].get());
    if (!q.shared) for (const auto& sp : q.srcs) convs.push_back(&sp->tail);
    for (const TailConv* c : convs) {
        const Slot& sl = c->slot[c->hoSlot >= 0 ? c->hoSlot : c->cur];
        add(&sl.partitions, sizeof sl.partitions);
        add(sl.re.data(), sl.re.size() * sizeof(float)); add(sl.im.data(), sl.im.size() * sizeof(float));
        const int busy = c->longN > 0 || c->hoSlot >= 0 || c->pending.load() >= 0;
        add(&busy, sizeof busy);
    }
    add(q.lateGuse.data(), q.lateGuse.size() * sizeof(float));
    return h;
}
std::vector<double> Engine::lateAppliedEnergy() const {
    const auto& q = *p_;
    std::vector<double> out;
    if (!q.shared) return out;
    std::vector<double> Ne;
    {
        std::lock_guard<std::mutex> lk(q.epochMx);
        for (const auto& e : q.epochN) if (e.first == q.audioEpoch.load()) Ne = e.second;
    }
    if (Ne.empty()) return out;
    std::vector<double> freshN;
    if(q.transState.load(std::memory_order_acquire)>=2) {
        std::lock_guard<std::mutex> lk(q.epochMx);
        for(const auto& e:q.epochN)if(e.first==q.trans.epoch)freshN=e.second;
    }
    out.assign((size_t)q.R * q.S * NB, 0.0);
    for (int r = 0; r < q.R; ++r)
        for (int s = 0; s < q.S; ++s)
            for (int b = 0; b < NB; ++b) {
                const double g = q.lateGuse[((size_t)r * q.S + s) * 8 + b];
                double energy=g*g*Ne[(size_t)r*NB+b];
                // Instantaneous injected model energy (not the delayed response):
                // both causal banks, their own normalization and covariance.
                if(!freshN.empty() && q.sconv[r]->hoSlot>=0) {
                    size_t i=((size_t)r*q.S+s)*8+b;
                    double a=q.feedA0[i]+q.feedAd[i]*(q.cfg.ctrlInterval-1),n=q.feedB0[i]+q.feedBd[i]*(q.cfg.ctrlInterval-1);
                    double ea=Ne[(size_t)r*NB+b],en=freshN[(size_t)r*NB+b];
                    energy=a*a*ea+n*n*en+2*q.sconv[r]->bandRho[b]*a*n*std::sqrt(ea*en);
                }
                out[((size_t)r * q.S + s) * NB + b] = energy;
            }
    return out;
}
uint64_t Engine::diffractionCapacityMisses() const { return p_->publishedDiffractionMisses.load(std::memory_order_relaxed); }
Engine::DiffractionStats Engine::diffractionStats() const { return p_->dstats; }
bool Engine::tailIsCurrent() const {
    const auto motion = motionTailState();
    if (motion != MotionTailState::Off) return motion == MotionTailState::Ready;
    const auto revision = p_->qualitySerial.load(std::memory_order_acquire);
    const auto scene = p_->geomSerial.load(std::memory_order_acquire);
    if (p_->cfg.tailThread && p_->jumpSerial.load(std::memory_order_acquire) != p_->workerJumpSeen.load(std::memory_order_acquire))
        return false;
    if (p_->shared) {
        if (p_->sharedBusy.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> lock(p_->irSnapshotMx);
        for (const auto& c : p_->sconv) if (c->pending.load()>=0 || c->appliedRevision.load(std::memory_order_acquire)!=revision || c->appliedScene.load(std::memory_order_acquire)!=scene) return false;
    } else for (const auto& s : p_->srcs) if (s->tail.workerBusy.load(std::memory_order_acquire) || s->tail.pending.load()>=0 || s->tail.appliedRevision.load(std::memory_order_acquire)!=revision || s->tail.appliedScene.load(std::memory_order_acquire)!=scene) return false;
    return true;
}
void Engine::setMotionTail(bool enabled) noexcept {
    auto& desired = p_->motionRequest;
    auto request = desired.load(std::memory_order_relaxed);
    while (bool(request & 1) != enabled &&
           !desired.compare_exchange_weak(request, request + 1, std::memory_order_acq_rel)) {}
}

Engine::MotionTailState Engine::motionTailState() const noexcept {
    const auto& q = *p_;
    const auto request = q.motionRequest.load(std::memory_order_acquire);
    if (!(request & 1)) return MotionTailState::Off;
    return q.motionReadyRequest.load(std::memory_order_acquire) == request &&
           q.motionReadyScene.load(std::memory_order_relaxed) == q.geomSerial.load(std::memory_order_acquire) &&
           q.motionReadyQuality.load(std::memory_order_relaxed) == q.qualitySerial.load(std::memory_order_acquire)
        ? MotionTailState::Ready : MotionTailState::Preparing;
}
std::shared_ptr<const TailDiagnostics> Engine::tailDiagnostics() const {
    std::lock_guard<std::mutex> lock(p_->diagnosticsMx);
    return p_->diagnostics;
}
std::shared_ptr<BakePool> Engine::analysisPool() const { return std::atomic_load(&p_->bakePool); }
std::shared_ptr<const Scene> Engine::sceneSnapshot() const { return std::atomic_load(&p_->analysisScene); }
bool Engine::copyTailForOffline(const Engine& reference) {
    auto& dst=*p_;auto& src=*reference.p_;
    if(&dst==&src||dst.cfg.tailThread||dst.S!=src.S||dst.R!=src.R||dst.sr!=src.sr||dst.B!=src.B||dst.shared!=src.shared)return false;
    std::lock_guard<std::mutex> lock(src.irSnapshotMx);
    const auto sourceRequest = src.motionRequest.load(std::memory_order_acquire);
    const auto targetRequest = dst.motionRequest.load(std::memory_order_acquire);
    if ((sourceRequest & 1) != (targetRequest & 1)) return false;
    const MotionPhoto* motion = nullptr;
    const Impl::MotionStateSet* motionState = nullptr;
    if (sourceRequest & 1) {
        if (reference.motionTailState() != MotionTailState::Ready) return false;
        int bank = src.motionPending.load(std::memory_order_acquire);
        if (bank < 0) bank = src.motionPublished.load(std::memory_order_acquire);
        if (bank < 0) return false;
        motion = &src.motionPhotos[bank];
        motionState = src.motionStateSets[bank].get();
        if (motion->request != sourceRequest || motion->scene != src.geomSerial.load(std::memory_order_acquire) ||
            motion->quality != src.qualitySerial.load(std::memory_order_acquire)) return false;
    }
    // Retain the audible immutable world as well: reconstructing seeded furniture
    // from rounded project coordinates must not move an obstacle in an export.
    std::shared_ptr<World> audibleWorld;
    {
        std::lock_guard<std::mutex> worldLock(src.worldMx);
        const auto audibleSerial=src.ackSerial.load(std::memory_order_acquire);
        for(const auto& world:src.worlds)if(world->serial==audibleSerial){audibleWorld=world;break;}
    }
    if(!audibleWorld || (motion && motion->scene != audibleWorld->serial))return false;
    dst.worlds.push_back(audibleWorld);dst.latest=audibleWorld;
    dst.geomSerial=audibleWorld->serial;dst.serialCounter=std::max(dst.serialCounter,audibleWorld->serial);
    const bool hasStates = !audibleWorld->sc.stateAxes.empty();
    if (dst.stateAxisPresent.exchange(hasStates, std::memory_order_relaxed) || hasStates) ++dst.refreshCount;
    dst.stateBakePaused.store(audibleWorld->pauseBake, std::memory_order_relaxed);
    std::atomic_store(&dst.analysisScene,std::shared_ptr<const Scene>(audibleWorld,&audibleWorld->sc));
    dst.pendingWorld.store(audibleWorld.get(),std::memory_order_release);
    size_t longest=0;
    // E4a: during a settle transition the target state (the static engine's IR and gains) is copied.
    const bool transition=src.shared&&src.transState.load(std::memory_order_acquire)!=0;
    int rowIndex=0;
    auto copy=[&](TailConv& to,const TailConv& from) {
        const int r=rowIndex++;
        const int index = motion ? motion->slots[(size_t)r]
            : transition ? src.trans.slotH[(size_t)r] : from.curAtomic.load(std::memory_order_acquire);
        const auto& active=from.slot[index];
        auto& target=to.slot[to.cur];
        if (motion) {
            target.samples=active.samples; target.partitions=active.partitions;
            target.re=active.re; target.im=active.im;
            target.bakeEqGain.assign((size_t)to.R, {});
            for (auto& envelope : target.bakeEqGain)
                for (auto& window : envelope) window.fill(1.f);
            target.bakeEqLp.assign((size_t)to.R, {});
            target.bakeEqSeen.assign((size_t)to.R, ~0ull);
            const size_t scratch = (size_t)to.R * kBakeWinCount * to.bins;
            to.motionPreRe.resize(scratch);
            to.motionPreIm.resize(scratch);
            to.motionFreshPreRe.resize(scratch);
            to.motionFreshPreIm.resize(scratch);
        } else target=active;
        target.revision=dst.qualitySerial.load();target.sceneRevision=dst.geomSerial.load();
        to.pending=-1;to.appliedRevision=target.revision;to.appliedScene=target.sceneRevision;
        longest=std::max(longest,target.samples);
    };
    if(dst.shared) {
        for (int r = 0; r < dst.R; ++r) {
            auto& owner = *dst.sconv[(size_t)r];
            copy(owner, *src.sconv[(size_t)r]);
            for (int row = r + dst.R; row < dst.groupRows; row += dst.R) {
                auto& conv = *dst.sconv[(size_t)row];
                auto& slot = conv.slot[conv.cur];
                slot.shareImpulse(owner.slot[owner.cur]);
                conv.appliedRevision = slot.revision;
                conv.appliedScene = slot.sceneRevision;
                if (motion) dst.prepareMotionSlot(conv, conv.cur);
            }
        }
        // Gain buffers are immutable to audio and protected from worker reuse here.
        const auto& gain=motion ? motion->feed : src.lateGbuf[src.lateGcur.load(std::memory_order_acquire)];
        dst.lateGbuf[0]=dst.lateGbuf[1]=dst.lateGuse=dst.lateGlocal=gain;
        dst.lateGcur=0;dst.lateGtarget=dst.lateGlocal.data();dst.lateGseen=dst.lateGserial.load();dst.lateGseenPub=dst.lateGseen;dst.gainMode=0;
    } else for(int s=0;s<dst.S;++s)copy(dst.srcs[s]->tail,src.srcs[s]->tail);
    if (motion) {
        auto& photo = dst.motionPhotos[0];
        photo = *motion;
        for (int i = 0; i < (dst.shared ? dst.R : dst.S); ++i)
            photo.slots[(size_t)i] = dst.motionConv(i).cur;
        photo.request = targetRequest;
        photo.quality = dst.qualitySerial.load(std::memory_order_acquire);
        auto& gains = dst.motionGains[0];
        Impl::resetMotionGains(gains, &photo);
        dst.motionActive = 0;
        dst.motionPublished.store(0, std::memory_order_release);
        dst.roomTailLength.store(photo.length, std::memory_order_relaxed);
        dst.motionReadyScene.store(photo.scene, std::memory_order_relaxed);
        dst.motionReadyQuality.store(photo.quality, std::memory_order_relaxed);
        dst.motionReadyRequest.store(photo.request, std::memory_order_release);
        if (hasStates || dst.motionStateSets[0] || dst.motionStateSets[1]) {
            // Copy immutable response data. Every stem gets fresh gain, EQ and
            // input history storage, independent of how long the host has played.
            dst.motionIncoming = -1;
            dst.motionStateDrain = -1;
            dst.audioMotionStates[0] = dst.audioMotionStates[1] = nullptr;
            dst.motionPending.store(-1, std::memory_order_relaxed);
            dst.pendingMotionState.store(nullptr, std::memory_order_relaxed);
            dst.motionStateSets[0].reset();
            dst.motionStateSets[1].reset();
            dst.motionFields[0].listenerValid = dst.motionFields[0].photoValid = dst.motionFields[0].exteriorValid = false;
            for (int i = 0; i < (dst.shared ? dst.groupRows : dst.S); ++i) {
                auto& conv = dst.motionConv(i);
                conv.hoSlot = -1;
                conv.publishedHandover.store(-1, std::memory_order_relaxed);
            }
            if (motionState) {
                auto target = std::make_unique<Impl::MotionStateSet>();
                target->world = audibleWorld;
                target->ready = motionState->ready;
                target->alternate = motionState->alternate;
                target->anchorsLimited = motionState->anchorsLimited;
                target->graphLimited = motionState->graphLimited;
                target->correlation = motionState->correlation;
                target->partitions = motionState->partitions;
                target->weights = mixStateWeights(audibleWorld->sc.stateAxes.front(),
                    dst.statePosition.load(std::memory_order_relaxed), target->ready);
                target->pair = Impl::stateBlockKeys(target->weights, target->weights, target->ready, true);
                target->blockGains.resize((size_t)dst.B);
                if (target->alternate) target->basePower.resize(dst.motionPowerCacheSize());
                target->bytes += Impl::memoryFor(target->blockGains) + Impl::memoryFor(target->basePower);
                for (size_t k = 1; k < motionState->keys.size(); ++k) {
                    const auto& key = motionState->keys[k];
                    if (!key) continue;
                    auto copy = dst.cloneMotionStateKey(*key);
                    target->keyBytes[k] = dst.motionKeyBytes(*copy);
                    target->bytes += target->keyBytes[k];
                    target->keys[k] = std::move(copy);
                }
                if (motionState->anchors) dst.cloneMotionAnchors(*target, *motionState->anchors);
                if (motionState->graph) dst.cloneMotionGraph(*target, *motionState->graph);
                dst.audioMotionStates[0] = target.get();
                dst.motionStateSets[0] = std::move(target);
            } else if (hasStates) {
                dst.rejectedMotionState = {{photo.scene, photo.quality, photo.request}};
                dst.motionStateFailure = "state-memory-budget";
            }
        }
    }
    dst.renderedSeconds.store(longest/dst.sr);
    return true;
}

}  // namespace verb


namespace verb {
void Engine::armRecordedPass(){if(!sceneStatesPauseBake())p_->passCommand.store(1,std::memory_order_release);}
void Engine::stopRecordedPass(){p_->passCommand.store(2,std::memory_order_release);}
void Engine::clearRecordedPass() {
    std::lock_guard<std::mutex> lock(p_->bakeRequestMx);
    p_->passCommand.store(0,std::memory_order_release);
    p_->passClearPending.store(true,std::memory_order_release);
    p_->recordedPaths.clear();
    auto& cache=p_->bakeCache;
    cache.erase(std::remove_if(cache.begin(),cache.end(),[](const auto& entry){return entry.table.path.recorded;}),cache.end());
    p_->applyBakedPathsLocked(p_->declaredPaths);
}
void Engine::recordPassAudio(bool playing) noexcept {
    if (sceneStatesPauseBake()) {
        int armed = 1;
        p_->passCommand.compare_exchange_strong(armed, 0, std::memory_order_acq_rel);
        if (p_->passState.load(std::memory_order_relaxed) == 1)
            p_->passCommand.store(2, std::memory_order_release);
        playing = false;
    }
    p_->recordPassAudio(playing);
}
Engine::RecordedPassStats Engine::recordedPassStats() const noexcept {
    if(p_->passClearPending.load(std::memory_order_acquire))return {};
    RecordedPassStats s;s.state=p_->passState.load(std::memory_order_acquire);s.samples=p_->passCount.load(std::memory_order_acquire);s.offPass=p_->passOff.load(std::memory_order_relaxed);return s;
}
Engine::RecordedPassData Engine::exportRecordedPass() const {
    RecordedPassData out;
    if(p_->passClearPending.load(std::memory_order_acquire)||p_->passState.load(std::memory_order_acquire)!=3)return out;
    int ready=3;
    if(!p_->passState.compare_exchange_strong(ready,4,std::memory_order_acq_rel))return out;
    struct Release { std::atomic<int>& state;~Release(){state.store(3,std::memory_order_release);} } release{p_->passState};
    if(p_->passClearPending.load(std::memory_order_acquire))return out;
    const size_t n=(size_t)p_->passCount.load(std::memory_order_acquire);
    const size_t objects=(size_t)p_->S+1,total=n*objects*4;
    if(n<2||n>Impl::passCap||p_->passBuffer.size()<total)return out;
    out.objects=(int)objects;out.samples=(int)n;
    out.poses.assign(p_->passBuffer.begin(),p_->passBuffer.begin()+(ptrdiff_t)total);
    return out;
}
void Engine::Impl::applyBakedPathsLocked(const std::vector<BakedPath>& declared) {
    auto validBaked=[&](const BakedPath& p){
        if(p.object < -1||p.object>=S||p.poses.size()<2||p.poses.size()>8193||p.distance.size()!=p.poses.size()||!std::isfinite(p.distance.back())||p.distance.back()<=0||p.distance.front()!=0||!std::is_sorted(p.distance.begin(),p.distance.end()))return false;
        if(!std::isfinite(p.startU)||!std::isfinite(p.endU)||p.startU<0.||p.endU>1.||p.endU<=p.startU||p.laps<1||p.laps>64)return false;
        double prevT=0.;
        for(const auto& k:p.timingKeys){if(!std::isfinite(k.t)||!std::isfinite(k.f)||k.t<prevT||k.t>1.||k.f<0.||k.f>1.||k.easing>3)return false;prevT=k.t;}
        for(double d:p.distance)if(!std::isfinite(d))return false;
        for(const auto&v:p.poses)for(double x:v)if(!std::isfinite(x))return false;
        return true;
    };
    for(const auto&p:declared)if(!validBaked(p))return;
    for(size_t i=0;i<declared.size();++i)for(size_t j=i+1;j<declared.size();++j)if(declared[i].object==declared[j].object)return;
    declaredPaths=declared;
    consumeRecordedPass();
    const auto declSpecs=partitionBakeGroups(declared);
    bool declHasListener=false;for(const auto&sp:declSpecs)declHasListener|=sp.movesListener;
    const bool forced=bakeForcedBlock;
    const bool blocked=(declHasListener&&declSpecs.size()>1)||forced;
    const bool useRecorded=!recordedPaths.empty()&&(blocked||declared.empty());
    const auto& paths=useRecorded?recordedPaths:declared;
    for(const auto&p:paths)if(!validBaked(p))return;
    for(size_t i=0;i<paths.size();++i)for(size_t j=i+1;j<paths.size();++j)if(paths[i].object==paths[j].object)return;
    if(bakePaths==paths&&bakeForcedApplied==forced)return;
    bakeForcedApplied=forced;
    const auto oldSpecs=partitionBakeGroups(bakePaths);
    const auto newSpecs=partitionBakeGroups(paths);
    bool hasListener=false;for(const auto&sp:newSpecs)hasListener|=sp.movesListener;
    const bool canBake=!newSpecs.empty()&&(!hasListener||newSpecs.size()==1)&&!(forced&&!useRecorded);
    auto findSpec=[&](const std::vector<BakedGroupSpec>& specs,int obj)->const BakedGroupSpec*{
        for(const auto&sp:specs)for(int o:sp.objects)if(o==obj)return &sp;
        return nullptr;
    };
    for(int idx=0;idx<=S;++idx){
        const int obj=idx-1;
        const auto*oSp=findSpec(oldSpecs,obj);
        const auto*nSp=findSpec(newSpecs,obj);
        const bool same=(!oSp&&!nSp)||(oSp&&nSp&&oSp->paths==nSp->paths&&oSp->movesListener==nSp->movesListener);
        if(!same||!canBake)bakeObjectRevision[(size_t)idx].fetch_add(1,std::memory_order_release);
    }
    bakePaths=paths;++bakeRevision;bakeRequested=false;++bakeAction;
    bakeEnabled.store(canBake,std::memory_order_release);
    bakePercent=0;bakeWaitReason=0;
    const auto prevDiag=std::atomic_load(&bakeDiagnosticList);
    auto keptDiag=std::make_shared<std::vector<BakedTable>>();
    std::vector<BakedGroupRuntime> nextGroups;nextGroups.reserve(newSpecs.size());
    bool anyValid=false,anyInvalid=false,anyOutdated=false,anyApprox=false;
    for(const auto&sp:newSpecs){
        BakedGroupRuntime gr;gr.spec=sp;
        std::shared_ptr<const BakedTable> match;
        if(canBake&&prevDiag){
            for(const auto&t:*prevDiag){
                if(t.movingPaths==sp.paths&&t.movesListener==sp.movesListener&&bakeContextTable(t,true)){
                    match=std::make_shared<BakedTable>(t);break;
                }
            }
        }
        if(match){
            gr.table=match;gr.discontinuities=match->discontinuities;
            gr.done=(int)match->u.size();gr.total=gr.done;gr.percent=100;gr.dirty=false;gr.touched=true;
            gr.state=match->discontinuities?Engine::BakeState::Approximate:Engine::BakeState::Baked;
            anyValid=true;anyApprox|=(match->discontinuities>0);
            keptDiag->push_back(*match);
        }else if(!canBake){
            gr.dirty=true;gr.state=Engine::BakeState::Blocked;anyInvalid=true;
        }else{
            bool touched=false;
            for(int o:sp.objects){const int idx=o<0?0:o+1;if(idx>=0&&idx<(int)bakeObjectTouched.size()&&bakeObjectTouched[(size_t)idx])touched=true;}
            gr.touched=touched;gr.dirty=true;
            gr.state=touched?Engine::BakeState::Outdated:Engine::BakeState::NotBaked;
            anyInvalid=true;anyOutdated|=touched;
        }
        nextGroups.push_back(std::move(gr));
    }
    std::atomic_store(&bakeDiagnosticList,std::shared_ptr<const std::vector<BakedTable>>(keptDiag));
    std::atomic_store(&bakeDiagnostic,keptDiag->empty()?std::shared_ptr<const BakedTable>{}:std::make_shared<BakedTable>(keptDiag->front()));
    bakeGroups=std::move(nextGroups);
    bakeRestored=0; // P4: group layout changed; a later install/restore stamps its own hint
    if(newSpecs.empty()){
        bakeState=Engine::BakeState::NotBaked;
    }else if(!canBake){
        bakeState=Engine::BakeState::Blocked;bakeWaitReason=10;
    }else if(!anyInvalid&&anyValid){
        bakeState=anyApprox?Engine::BakeState::Approximate:Engine::BakeState::Baked;
        bakePercent=100;
    }else if(anyOutdated){
        bakeState=Engine::BakeState::Outdated;
    }else{
        bakeState=Engine::BakeState::NotBaked;
    }
}
bool Engine::importRecordedPass(const RecordedPassData& data) {
    const size_t objects=(size_t)p_->S+1;
    if(data.objects!=(int)objects||data.samples<2||(size_t)data.samples>Impl::passCap)return false;
    const size_t total=(size_t)data.samples*objects*4;
    if(data.poses.size()!=total)return false;
    for(double v:data.poses)if(!std::isfinite(v))return false;
    std::lock_guard<std::mutex> lock(p_->bakeRequestMx);
    int st=p_->passState.load(std::memory_order_acquire);
    if(st==1||st==2||st==4)return false;
    if(!p_->passState.compare_exchange_strong(st,4,std::memory_order_acq_rel))return false;
    std::copy(data.poses.begin(),data.poses.end(),p_->passBuffer.begin());
    p_->passCount.store(data.samples,std::memory_order_release);
    p_->passCommand.store(0,std::memory_order_release);
    p_->passOff.store(false,std::memory_order_relaxed);
    p_->passGeneration.fetch_add(1,std::memory_order_acq_rel);
    p_->passState.store(3,std::memory_order_release);
    p_->applyBakedPathsLocked(p_->declaredPaths);
    return true;
}
void Engine::setBakeForcedBlock(bool blocked) {
    std::lock_guard<std::mutex> lock(p_->bakeRequestMx);
    if(p_->bakeForcedBlock==blocked)return;
    p_->bakeForcedBlock=blocked;
    p_->applyBakedPathsLocked(p_->declaredPaths);
}
void Engine::setBakedPaths(const std::vector<BakedPath>& declared, const std::vector<BakedYawMatch>& recordedYawMatch) {
    std::lock_guard<std::mutex> lock(p_->bakeRequestMx);
    if(p_->recordedYawMatch!=recordedYawMatch){
        p_->recordedYawMatch=recordedYawMatch;
        p_->recordedYawMatchChanged=true;
    }
    p_->applyBakedPathsLocked(declared);
}
void Engine::requestPathBake(unsigned workers) {
    std::lock_guard<std::mutex>lock(p_->bakeRequestMx);
    if (sceneStatesPauseBake() || (p_->motionRequest.load(std::memory_order_acquire) & 1)) return;
#if defined(_WIN32)
    if (bake_diag::enabled()) {
        p_->requestedDiagnostics.reset();
        try {
            p_->requestedDiagnostics = std::make_shared<bake_diag::Bake>(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
        } catch (const std::bad_alloc&) {} // Diagnostic allocation must never prevent baking.
    }
#endif
    if(p_->passGeneration.load(std::memory_order_acquire)!=p_->passConsumed)
        p_->applyBakedPathsLocked(p_->declaredPaths);
    if(p_->bakeEnabled.load()){
        for(auto& gr:p_->bakeGroups)for(auto& path:gr.spec.paths){
            const int idx=path.object+1;
            p_->bakeObjectTouched[(size_t)idx]=1;
            if(path.yawMatch.free&&!path.recorded){
                // Pull the reference angle from the latest declaration only on an explicit Bake.
                const auto live=std::find_if(p_->declaredPaths.begin(),p_->declaredPaths.end(),[&](const auto& q){return q.object==path.object;});
                if(live!=p_->declaredPaths.end()&&path==*live)
                    for(size_t k=0;k<path.poses.size();++k)path.poses[k][3]=live->poses[k][3];
            }
        }
    }
    p_->bakeWantedWorkers=workers;p_->bakePercent=0;p_->bakeDone=0;p_->bakeTotal=0;p_->bakeWaitReason=0;p_->bakeState=BakeState::Baking;++p_->bakeAction;p_->bakeRequested=true;p_->bakeRestored=0;
}
std::string Engine::bakeWorkerDiagnostics() const {
#if defined(_WIN32)
    std::shared_ptr<bake_diag::Bake> diagnostics;
    {
        const std::lock_guard<std::mutex> lock(p_->bakeRequestMx);
        diagnostics = p_->requestedDiagnostics;
    }
    if (diagnostics) return diagnostics->describe();
#endif
    return {};
}
void Engine::cancelPathBake() {
    std::lock_guard<std::mutex>lock(p_->bakeRequestMx);
    p_->bakeRequested=false;++p_->bakeAction;p_->bakePercent=0;p_->bakeState=BakeState::Cancelled;p_->bakeWaitReason=13;p_->bakeRestored=0;
    for(auto&gr:p_->bakeGroups)if(gr.state==BakeState::Baking||gr.dirty)gr.state=BakeState::Cancelled;
}
void Engine::clearPathBake() {
    std::lock_guard<std::mutex>lock(p_->bakeRequestMx);
    p_->bakeCache.clear();p_->bakeRestored=0;p_->bakeRestoreTriedKey=0; // P4: an explicit clear is never silently undone
    for(auto&r:p_->bakeObjectRevision)r.fetch_add(1,std::memory_order_release);  // the audio thread stops using every table at once
    p_->bakeRequested=false;++p_->bakeAction;++p_->bakeRevision;p_->bakePercent=0;p_->bakeWaitReason=0;
    std::atomic_store(&p_->bakeDiagnosticList,std::shared_ptr<const std::vector<BakedTable>>(std::make_shared<std::vector<BakedTable>>()));
    std::atomic_store(&p_->bakeDiagnostic,std::shared_ptr<const BakedTable>{});
    std::fill(p_->bakeObjectTouched.begin(),p_->bakeObjectTouched.end(),(uint8_t)0);
    const bool canBake=p_->bakeEnabled.load();
    for(auto&gr:p_->bakeGroups){gr.table.reset();gr.done=0;gr.total=0;gr.percent=0;gr.discontinuities=0;gr.dirty=true;gr.touched=false;gr.state=canBake?BakeState::NotBaked:BakeState::Blocked;}
    p_->bakeState=p_->bakeGroups.empty()?BakeState::NotBaked:canBake?BakeState::NotBaked:BakeState::Blocked;
    if(!canBake&&!p_->bakeGroups.empty())p_->bakeWaitReason=10;
}
Engine::BakeTrace Engine::bakeTrace() const {
    BakeTrace t;std::lock_guard<std::mutex>lock(p_->bakeRequestMx);
    t.stations=p_->bakeTraceStations;t.decisions=p_->bakeTraceDecisions;t.maxStepGapMs=p_->bakeMaxGapMs;t.stepCalls=p_->bakeStepCalls;t.waitSteps=p_->bakeWaitSteps;t.activeLimit=(int)p_->bakeActiveLimit;t.workers=p_->bakeWorkers.load();
    return t;
}
Engine::BakeStats Engine::bakeStats() const {
    BakeStats s;
    std::lock_guard<std::mutex>lock(p_->bakeRequestMx);
    if (sceneStatesPauseBake()) {
        s.state = BakeState::Blocked;
        s.waitReason = BakeStats::sceneStatesPaused;
        s.hash = p_->bakeHash.load();
        s.lookups = p_->bakeLookups.load();
        return s;
    }
    s.state=p_->bakeState.load();s.waitReason=p_->bakeWaitReason.load();s.workers=p_->bakeWorkers.load();
    if(p_->bakeEnabled.load()&&p_->cfg.motionMode>=2&&!p_->bakePaths.empty()){
        const auto& path=p_->bakePaths.front();
        const int passState=p_->passState.load(std::memory_order_acquire);
        if(!path.recorded)s.source=BakeStats::Source::Drawn;
        else if((passState==3||passState==4)&&p_->passCount.load(std::memory_order_acquire)>=2
                &&path.recording==p_->passGeneration.load(std::memory_order_acquire)
                &&p_->passCommand.load(std::memory_order_acquire)!=1&&!p_->passClearPending.load(std::memory_order_acquire))
            s.source=BakeStats::Source::Recorded;
    }
    s.done=p_->bakeDone.load();s.total=p_->bakeTotal.load();s.stations=p_->bakeStations.load();
    s.resets=p_->bakeResets.load();s.cancelled=p_->bakeCancelled.load();s.percent=p_->bakePercent.load();
    const auto action=p_->bakeAction.load();
    bool anyRunningStale=false;
    if(s.state==BakeState::Baking){
        auto inputs=std::atomic_load(&p_->bakeRunningInputs);
        if(inputs)for(const auto&in:*inputs)if(in.job==action&&!p_->bakeContextTable(in,false)){anyRunningStale=true;break;}
        if(anyRunningStale){s.state=BakeState::Outdated;s.percent=0;s.waitReason=11;}
    }
    bool allBaked=!p_->bakeGroups.empty(),anyInvalidated=false;
    for(auto&gr:p_->bakeGroups){
        PathGroupStats gs;
        gs.group=gr.spec.group;gs.movesListener=gr.spec.movesListener;gs.objects=gr.spec.objects;
        gs.state=gr.state;gs.percent=gr.percent;gs.discontinuities=gr.discontinuities;gs.done=gr.done;gs.total=gr.total;
        if(anyRunningStale&&gs.state==BakeState::Baking){gs.state=BakeState::Outdated;gs.percent=0;}
        if((gs.state==BakeState::Baked||gs.state==BakeState::Approximate)&&(!gr.table||!p_->bakeContextTable(*gr.table,true))){
            gs.state=BakeState::Outdated;gs.percent=0;anyInvalidated=true;
            if(!p_->bakeRequested.load()){gr.state=BakeState::Outdated;gr.percent=0;gr.dirty=true;}
        }
        allBaked&=(gs.state==BakeState::Baked||gs.state==BakeState::Approximate);
        s.groups.push_back(std::move(gs));
    }
    if((s.percent==100||s.state==BakeState::Baked||s.state==BakeState::Approximate)&&(!p_->bakeEnabled.load()||!allBaked||anyInvalidated)){
        s.percent=0;s.state=BakeState::Outdated;s.waitReason=11;
        if(anyInvalidated&&!p_->bakeRequested.load()){
            p_->bakePercent=0;p_->bakeState=BakeState::Outdated;p_->bakeWaitReason=11;p_->lastEstEpoch=~0ull;p_->bakeRestored=0;
        }
    }
    s.discontinuities=p_->bakeDiscontinuities.load();s.hash=p_->bakeHash.load();
    s.lookups=p_->bakeLookups.load();s.milliseconds=p_->bakeMilliseconds.load();
    s.restored=p_->bakeRestored.load();
    return s;
}
bool Engine::installBakedTables(const std::vector<BakedTable>& tables) {
    std::lock_guard<std::mutex>lock(p_->bakeRequestMx);
    auto&q=*p_;
    auto reject=[](const char*){return false;}; // the reason string at each call site documents why a table is refused
    const bool paused = sceneStatesPauseBake();
    if(!q.bakeEnabled.load()||(!paused&&q.bakeRequested.load())||q.bakeGroups.empty()||q.cfg.motionMode<2)return reject("precondition");
    if(tables.size()!=q.bakeGroups.size())return reject("group count");
    std::vector<BakedTable> list,shaped;list.reserve(tables.size());
    bool deferred=false;
    for(size_t gi=0;gi<q.bakeGroups.size();++gi){
        const auto&gr=q.bakeGroups[gi];
        const BakedTable* match=nullptr;
        // Serialized passes have no session generation. Compare the description and stamp the current
        // generation only after the raw pass, scene and table signature have been verified.
        for(const auto&t:tables){
            if(t.movesListener==gr.spec.movesListener&&
               std::equal(t.movingPaths.begin(),t.movingPaths.end(),gr.spec.paths.begin(),gr.spec.paths.end(),
                          [](const auto& a,const auto& b){return a.sameDescription(b);})){
                match=&t;break;
            }
        }
        if(!match)return reject("path match");
        BakedTable t=*match;
        if(t.estimator!=kBakeEstimatorVersion||t.u.size()<2||t.contentSig==0)return reject("estimator/sig");
        if(t.sources!=(int)gr.spec.groupSources.size()||t.receivers!=q.R||t.groupSources!=gr.spec.groupSources)return reject("sources/receivers");
        if(t.staticPose.size()!=(size_t)(q.S+1)*4||t.patterns.size()!=(size_t)q.S)return reject("pose/patterns size");
        if(t.amplitude.size()!=t.energy.size()||t.energy.size()!=t.u.size()*t.stride())return reject("payload size");
        if(t.winAmplitude.size()!=t.winEnergy.size()||t.winEnergy.size()!=t.u.size()*t.winStride()||t.winEss.size()!=t.winEnergy.size())return reject("win payload size");
        shaped.push_back(t);
        // The live world may still be settling right after a rebuild (the auto tail/pose is applied a moment later), so a
        // mismatch now is not final: the verified-shape tables are parked in the cache and the worker re-checks the content
        // signature until it matches (restored) or never does (edited elsewhere / old estimator / other layout: stays notBaked).
        if(paused||!q.groupSigMatch(gr.spec,true).matches(t.contentSig,true)){deferred=true;continue;}
        q.restampBakedTableLocked(t);
        if(!q.bakeContextTable(t,true))return reject("context after restamp");
        list.push_back(std::move(t));
    }
    if(deferred){for(const auto&t:shaped)q.pushBakeCacheLocked(t,true);return reject("content signature (deferred to the cache)");}
    q.publishBakedTablesLocked(std::move(list),1,true);
    q.bakeRestoreTriedKey=0;
    return true;
}
std::vector<uint64_t> Engine::bakeContentSignatures() const {
    std::lock_guard<std::mutex>lock(p_->bakeRequestMx);
    std::vector<uint64_t> out;out.reserve(p_->bakeGroups.size());
    for(const auto&gr:p_->bakeGroups)out.push_back(p_->groupContentSig(gr.spec));
    return out;
}
int Engine::bakedCacheEntries() const {
    std::lock_guard<std::mutex>lock(p_->bakeRequestMx);
    return (int)p_->bakeCache.size();
}

}

namespace verb {
std::shared_ptr<const BakedTable> Engine::bakedTableSnapshot() const {return std::atomic_load(&p_->bakeDiagnostic);}
std::vector<std::shared_ptr<const BakedTable>> Engine::bakedTablesSnapshot() const {
    std::vector<std::shared_ptr<const BakedTable>> out;
    auto list=std::atomic_load(&p_->bakeDiagnosticList);
    if(list)for(const auto&t:*list)out.push_back(std::make_shared<BakedTable>(t));
    return out;
}

Engine::TailWorkStats Engine::tailWorkStats() const noexcept {
    TailWorkStats s{};
    const auto& q = *p_;
    s.processCalls = q.tailWorkCalls;
    s.lastParts = q.tailWorkLast;
    s.maxParts = q.tailWorkMax;
    s.totalParts = q.tailWorkTotal;
    s.activeChannels = q.shared ? q.groupRows : (q.S * q.R);
    if (q.shared && !q.sconv.empty()) {
        const auto& t = *q.sconv.front();
        const int cur = t.curAtomic.load(std::memory_order_relaxed);
        if (cur >= 0 && cur < 3) s.slotPartitions = t.slot[cur].partitions;
    } else if (!q.shared && !q.srcs.empty()) {
        const auto& t = q.srcs.front()->tail;
        const int cur = t.curAtomic.load(std::memory_order_relaxed);
        if (cur >= 0 && cur < 3) s.slotPartitions = t.slot[cur].partitions;
    }
    return s;
}

void Engine::resetTailWorkStats() noexcept {
    auto& q = *p_;
    q.tailWorkCur = 0;
    q.tailWorkCalls = 0;
    q.tailWorkLast = 0;
    q.tailWorkMax = 0;
    q.tailWorkTotal = 0;
}

Engine::P7ProfileStats Engine::p7ProfileStats() const {
    P7ProfileStats s{};
    const auto& q = p_->p7;
    s.processCalls = q.processCalls;
    s.processTotalNs = q.processTotalNs;
    s.startPeriodCalls = q.startPeriodCalls;
    s.startPeriodTotalNs = q.startPeriodTotalNs;
    s.spSetupNs = q.spSetupNs;
    s.spPoseNs = q.spPoseNs;
    s.spBuildImagesNs = q.spBuildImagesNs;
    s.spSolveDirectNs = q.spSolveDirectNs;
    s.spSolveValidateNs = q.spSolveValidateNs;
    s.spSolveTapsNs = q.spSolveTapsNs;
    s.spDiffJobsNs = q.spDiffJobsNs;
    s.spSourceSkips = q.spSourceSkips;
    s.spSourceSolves = q.spSourceSolves;
    s.validateCalls = q.validateCalls;
    s.validateSupportEvals = q.validateSupportEvals;
    s.validateSoftLegEvals = q.validateSoftLegEvals;
    s.validateAmpMemoHit = q.validateAmpMemoHit;
    s.validateAmpMemoEval = q.validateAmpMemoEval;
    s.validateAmpMemoDeferred = q.validateAmpMemoDeferred;
    s.bandSplitNs = q.bandSplitNs;
    s.lateFeedNs = q.lateFeedNs;
    s.renderTapsNs = q.renderTapsNs;
    s.diffuseNs = q.diffuseNs;
    s.creativeWetNs = q.creativeWetNs;
    s.endPeriodNs = q.endPeriodNs;
    s.tailBlockNs = q.tailBlockNs;
    s.tapsSkipped = q.tapsSkipped;
    s.tapsStat = q.tapsStat;
    s.tapsMoving = q.tapsMoving;
    s.workerStepCalls = q.workerStepCalls.load(std::memory_order_relaxed);
    s.workerRebuilds = q.workerRebuilds.load(std::memory_order_relaxed);
    s.workerRebuildsCancelled = q.workerRebuildsCancelled.load(std::memory_order_relaxed);
    s.workerMotionEsts = q.workerMotionEsts.load(std::memory_order_relaxed);
    s.workerRebuildNs = q.workerRebuildNs.load(std::memory_order_relaxed);
    s.workerMotionEstNs = q.workerMotionEstNs.load(std::memory_order_relaxed);
    s.workerBakeStepNs = q.workerBakeStepNs.load(std::memory_order_relaxed);
    s.workerSettleTriggers = q.workerSettleTriggers.load(std::memory_order_relaxed);
    s.workerLegacyTriggers = q.workerLegacyTriggers.load(std::memory_order_relaxed);
    s.workerJumpTriggers = q.workerJumpTriggers.load(std::memory_order_relaxed);
    s.motionPhotoBuilds = q.motionPhotoBuilds.load(std::memory_order_relaxed);
    s.motionGridBuilds = q.motionGridBuilds.load(std::memory_order_relaxed);
    s.motionAnchorBuilds = q.motionAnchorBuilds.load(std::memory_order_relaxed);
    s.motionAnchorNs = q.motionAnchorNs.load(std::memory_order_relaxed);
    return s;
}

void Engine::resetP7ProfileStats() {
    auto& q = p_->p7;
    q.processCalls = q.processTotalNs = 0;
    q.startPeriodCalls = q.startPeriodTotalNs = 0;
    q.spSetupNs = q.spPoseNs = q.spBuildImagesNs = 0;
    q.spSolveDirectNs = q.spSolveValidateNs = q.spSolveTapsNs = q.spDiffJobsNs = 0;
    q.spSourceSkips = q.spSourceSolves = 0;
    q.validateCalls = q.validateSupportEvals = q.validateSoftLegEvals = 0;
    q.validateAmpMemoHit = q.validateAmpMemoEval = q.validateAmpMemoDeferred = 0;
    q.bandSplitNs = q.lateFeedNs = q.renderTapsNs = q.diffuseNs = 0;
    q.creativeWetNs = q.endPeriodNs = q.tailBlockNs = 0;
    q.tapsSkipped = q.tapsStat = q.tapsMoving = 0;
    q.workerStepCalls.store(0, std::memory_order_relaxed);
    q.workerRebuilds.store(0, std::memory_order_relaxed);
    q.workerRebuildsCancelled.store(0, std::memory_order_relaxed);
    q.workerMotionEsts.store(0, std::memory_order_relaxed);
    q.workerRebuildNs.store(0, std::memory_order_relaxed);
    q.workerMotionEstNs.store(0, std::memory_order_relaxed);
    q.workerBakeStepNs.store(0, std::memory_order_relaxed);
    q.workerSettleTriggers.store(0, std::memory_order_relaxed);
    q.workerLegacyTriggers.store(0, std::memory_order_relaxed);
    q.workerJumpTriggers.store(0, std::memory_order_relaxed);
    q.motionPhotoBuilds.store(0, std::memory_order_relaxed);
    q.motionGridBuilds.store(0, std::memory_order_relaxed);
    q.motionAnchorBuilds.store(0, std::memory_order_relaxed);
    q.motionAnchorNs.store(0, std::memory_order_relaxed);
}
}
