// Real-time engine.
//  - Early field: per-source 7-band delay line, one interpolated tap per valid image-source path and receiver.
//    Paths are re-solved every `ctrlInterval` samples when the source/listener moved; delays and gains glide
//    linearly between solves (=> physically correct Doppler). Occluded/new paths fade out/in.
//  - Late field: ray-traced tail IR (refreshed by a worker thread when poses change) applied by a uniform
//    partitioned FFT convolution. Tail IRs are shifted by the convolver block so the total latency is zero.
//  - process() never allocates or locks. Setters are thread-safe (atomics, last value wins).
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <limits>

#include "scene.hpp"
#include "tail.hpp"
#include "baked_path.hpp"
#include "baked_persist.hpp"
#include "state_bank.hpp"

namespace verb {

struct EngineConfig {
    std::function<bool()> cancelled; // construction/control only, never called from process()
    int erOrder = 2;          // discrete reflection order (1..4); higher orders come from the tail
    int ctrlInterval = 128;   // path solve / glide period, samples
    int tailBlock = 512;      // convolver block (multiple of ctrlInterval)
    int motionCallbackFrames = 0; // prepareToPlay block size, 0 when the host size is unknown
    int tailRays = 20000;     // rays per tail refresh
    bool adaptiveTail = false; // refine sparse traces off-thread, up to 4x tailRays
    int tailRefreshMs = 300;  // minimum time between tail refreshes of one source
    bool tailThread = true;   // false: legacy builds once; Motion needs runWorkerStep() or an offline photo copy
    // Many sources: instead of one late-field convolver per source (memory and CPU grow with sources x outputs),
    // keep ONE convolver per output channel and feed it the sum of all sources, each weighted per band and per
    // channel by its traced late-field energy. Exact for a diffuse late field; the temporal shape of the tail is
    // the average over sources. tailRays is then the total ray budget (split over the sources).
    bool sharedTail = false;
    double maxEarlyDelaySec = 0.75;  // length of the per-source delay line (longest early path)
    // Experimental: each output channel is the coherent average over `spatialTaps` (1, 2 or 4) points around the
    // microphone. Measured: it does NOT reduce the Rayleigh-like ripple of a diffuse field (only the comb of a
    // single dominant reflection) and costs spatialTaps x early-field CPU, so it is off by default.
    double absorptionScale = 1.; // applied after seeded geometry generation, never to authored materials
    std::array<double, 3> decayMultipliers{{1, 1, 1}}; // initial creative decay, worker updates below
    // E3d: work units per control period for the multi-end diffraction search on the audio thread (0 = the default,
    // Engine::kDefaultDiffractionUnits). One-end answers are always immediate; see DiffMemo in rt_engine.cpp.
    long long diffractionUnits = 0;
    int spatialTaps = 1;
    double spatialRadius = 0.3;  // initial spread in metres, can be automated with setReceiverSpread
    // E4a: shared late field (sharedTail) while the listener or a source moves.
    //  0 = as before E4a: a full re-trace and a 10 ms IR swap every tailRefreshMs while the pose keeps moving.
    //  1 = no re-trace while moving (late gains held); one full re-trace after the pose has settled, crossfaded in.
    //  2 = as 1, and the late gains follow the move from a cheap estimate on the worker (default).
    // A pose has settled when it stayed within the dead-band of one point for motionSettleSec. The re-trace is then
    // crossfaded over motionFadeSec (equal power, corrected for the correlation of the two IRs) and ends exactly in
    // the state a static engine computes for that pose. Geometry, material, quality, decay and directivity changes
    // keep the immediate re-trace and the short swap. Static scenes are not affected (bit-identical output).
    int motionMode = 2;
    double motionSettleSec = 0.4;
    double motionDeadbandM = 0.008, motionDeadbandDeg = 1.0;  // held-mouse jitter of +-2 mm per axis spans up to 6.9 mm
    double motionFadeSec = 0.75;
    double motionSlewDbPerSec = 24;  // largest change of any late gain while following a move
    double motionHoldDb = 3;         // an estimate whose own standard deviation exceeds this keeps the previous gain
    int motionForwardRays = 128, motionReciprocalRays = 2048;
    int motionIntervalMs = 50;       // shortest time between two estimates
    // Tests: no worker thread even with tailThread; the caller runs the worker with Engine::runWorkerStep().
    bool manualWorker = false;
    unsigned rebuildWorkers = 0; // internal/test override;0=hardware concurrency-1,1=serial
    bool motionTail = false; // fixed photo with pose-dependent late-field gains, independent of E4a
    // R080-C1: manual ECO mode (off by default; bit-exact output when false)
    bool ecoMode = false;
    int ecoFlags = 0;                 // E1/E3 mask when ecoMode is enabled
    double ecoPruneEps = 0.01;        // E1: discarded early reflection energy share epsilon
    int ecoKeepFirstN = 8;            // E1: earliest reflections protected per link
    double ecoLinearDelayMs = 12.0;   // E3: delay threshold T (ms) above which early reflections use linear interp
    // R080-F5, internal/test only (not a parameter, preset field or UI control): build the Motion pose-graph bank
    // (node x key photos) for scenes with two or more switching openings. Off: no graph is built and every scene
    // behaves, allocates and reports exactly as before. Nothing on the audio thread reads the bank yet (R080-F6).
    bool motionGraphBank = false;
    static constexpr int maxGroups = 4;
    int groups = 1;
    std::vector<int> sourceGroups; // empty = all in group 0; otherwise one group index per source
};

// Last complete worker result, unit source excitation, omni listener energy.
struct AutoLevelEnergy {
    struct Point { std::array<double, NB> direct{}, early{}, late{}; };
    std::vector<Point> points;
};
struct PortalLevelDelta {
    int id = 0;
    double db = 0.0;
};
// 0.6.1 FX portal diagnostics (tests): which paths and cascades of one portal ran in the last control period and how many
// samples (x groups x channels) each cascade position has processed since the portal's state was created.
struct PortalFxProbe {
    bool fx = false;            // the portal has FX state (Echo off or Dispersion on at some point)
    bool echoLive = false, bypassLive = false;
    int echoChainPos = -1;      // 0 pre (before Echo), 1 loop (Build-up), 2 post (after Echo)
    int echoChainSections = 0, bypassChainSections = 0;
    bool echoChainFading = false, bypassChainFading = false;
    uint64_t preSamples = 0, loopSamples = 0, postSamples = 0, bypassSamples = 0;
};

// Only entries selected by points are read. An omitted point targets unity.
struct DirectivityAmountOverlay {
    static constexpr int maxPoints = 64;
    std::array<double, maxPoints> amount;
    std::uint64_t points = 0;
};

class Engine {
public:
    Engine(const Scene& scene, const EngineConfig& cfg);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    int numSources() const;
    int numReceivers() const;
    int numGroups() const;
    int groupOf(int source) const; // source in [0, numSources())
    double sampleRate() const;
    double tailSeconds() const;  // length of the late tail the engine renders (at least the scene length, longer for a long decay)
    void setSceneState(double x) noexcept; // pass the control-period value after host/modulation slew
    StateTailStatus stateTailStatus() const; // control thread only
    StateTailRender stateTailRender() const noexcept;
    bool sceneStatesPauseBake() const noexcept;

    // Live group-routing update (control thread only): updates group count (1..maxGroups) and per-source group
    // assignments without re-tracing the room or tail or discarding early paths. `prepareGroupRouting` allocates
    // any needed scratch/group buffers off the audio thread; `commitGroupRouting` acquires internal worker locks
    // and invokes `withAudioLock(apply)` so the caller can synchronize with process() in O(1) with zero allocations.
    struct GroupRoutingUpdate;
    std::shared_ptr<GroupRoutingUpdate> prepareGroupRouting(
        int groups, const std::vector<int>& sourceGroups,
        const std::array<int, EngineConfig::maxGroups>& newGroupBus,
        const std::array<int, EngineConfig::maxGroups>& oldGroupBus);
    void commitGroupRouting(
        std::shared_ptr<GroupRoutingUpdate>& update,
        const std::function<void(const std::function<void()>&)>& withAudioLock);

    // Replaces walls, surface materials, floor/ceiling and height while the engine runs (sources, receivers and the
    // topology are kept; IR length is recomputed). Early paths follow within one control period; the late field is re-traced in the
    // background and crossfaded in. Returns false (and changes nothing) if the scene does not fit the engine.
    // Any thread, lock-free for the audio thread.
    bool setScene(const Scene& scene); // retains the current absorption
    bool setScene(const Scene& scene, double absorptionScale, const std::function<bool()>& cancelled = {}, double constructionPoseScale = 1.);

    // Thread-safe; positions in metres, angles in degrees.
    void setSourcePosition(int src, double x, double y, double z);
    void setSourceAzimuth(int src, double deg);
    void setListener(double x, double y, double z, double yawDeg);
    void notifyJump();

    struct DirectOcclusionPoint {
        double sumT2;
        int receiverCount;
        bool valid;
    };
    static constexpr int kDirectOcclusionPoints = 64;
    using DirectOcclusionSnapshot = std::array<DirectOcclusionPoint, kDirectOcclusionPoints>;
    // Audio owner only, between calls to process(). The plugin derives this request
    // from its lock-free route mailbox. Bit i tracks acoustic source point i.
    void requestDirectOcclusion(std::uint64_t points, bool reset = false) noexcept;
    // Null during a pending world or transport change. Any untracked point is invalid.
    const DirectOcclusionSnapshot* directOcclusionSnapshot() const noexcept;
    void setReceiverSpread(double metres);  // radius of the pickup cloud (no effect when spatialTaps == 1)
    // Level of the discrete early reflections relative to the direct sound, dB (-60..+6). Lowering it reduces the
    // depth of the comb filtering that direct sound + a strong reflection produce (the "flanger" colour).
    void setEarlyLevel(double dB);
    void setSourcePattern(int s, double p);  // directivity 0 omni .. 0.5 cardioid .. 1 figure-8, live
    // Control thread only (allocations/ownership retirement); process only reads the mailbox.
    void setSourceDirectivity(int s, std::shared_ptr<const DirectivityProfile> profile, double amount = 1.0,
                              double effectivePattern = std::numeric_limits<double>::quiet_NaN(),
                              double aimAzDeg = 0.0, double aimElDeg = 0.0, double aimRollDeg = 0.0);
    void setTailLevel(double dB);  // level of the late field (the reverberant tail) alone, -60..+12 dB, live
    // 0 = all components; bits 1 direct, 2 early, 4 tail. Changes ramp over 10 ms.
    void setSoloMask(int mask);
    // Positioned dry/wet: keep the direct field intact, scale early reflections and tail (0..1, 10 ms ramp).
    void setReverbMix(double amount);
    // Retraces and crossfades the tail on its worker without resetting audio history.
    // With tailThread=false, later quality requests are not applied.
    void setTailQuality(int baseRays, bool adaptive);
    void setDecayMultipliers(double low, double mid, double high); // atomics only; worker rebuild + crossfade
    void acknowledgePoseScale(double constructionRelativeScale); // after publishing every scaled pose, before process()
    // Predelay, width and Freeze state are per group. Duck gain and Freeze capture analysis are shared.
    void setCreativeWet(double predelayMs, double widthPercent, bool freeze, double duckDb, double duckReleaseMs);
    float duckReductionDb() const;
    // Creative mode: Freeze can be engaged, so a short tail history (one store per output sample) is kept.
    // Physical mode: false -> the Freeze component does no work at all. Default true.
    void setFreezeAvailable(bool available);
    void setDopplerStrength(double k);  // 0 = none, 1 = physical, up to 2 = exaggerated; live
    // 0..1: smears every early reflection (not the direct sound) in time with energy-preserving all-pass
    // diffusers, like rough real surfaces do. Turns the regular comb ("flanger/phaser") of mirror-like
    // reflections into an irregular, diffuse colouration.
    void setEarlyDiffusion(double amount);
    // R080-C1: manual ECO mode (false by default; bit-exact when false).
    static constexpr int kEcoE1 = 1;
    static constexpr int kEcoE3 = 4;
    void setEco(bool enabled) noexcept;
    bool eco() const noexcept;
    // Publish from one control thread. The audio callback picks up complete configurations at control boundaries.
    void setEcoConfig(bool enabled, int flags, double pruneEps,
                      double linearDelayMs = 12.0, int keepFirstN = 8) noexcept;
    // Echo portals (at most kMaxPortals, sanitized here). Control thread only: builds an immutable set off the audio thread
    // (DSP state of a portal is kept by its id across edits; a new id gets fresh, zeroed state) and hands it to process()
    // lock-free. Never re-traces or rebuilds the world. Without enabled portals the output is bit-identical to no portals.
    void setPortals(const std::vector<Portal>& portals);
    // Note: a mono voice on a stereo track arrives identically in every input; fed to several sources in different
    // places it adds coherently with deep, position-dependent phase holes (see rt_test, Test 9). Hosts/plugins
    // should sum such inputs into ONE source before calling process().

    // Audio thread. in[numSources()], out[numGroups()*numReceivers()], any n >= 0.
    // Group g, receiver r is out[g*numReceivers()+r].
    void process(const float* const* in, float* const* out, int n, const float* dryDetector = nullptr,
                 double portalAllDb = 0.0, const PortalLevelDelta* portalLevels = nullptr,
                 int portalLevelCount = 0, bool resetOverlays = false,
                 const DirectivityAmountOverlay* directivityAmounts = nullptr);
    // Audio thread only. Reads the profile used by the last control period.
    bool directivityAmountAvailable(int point) const noexcept;
    // Audio thread only. Zero addresses all currently enabled portals.
    bool portalLevelAvailable(int id) const noexcept;
    // Audio thread only (or between process() calls): FX portal state of portal `id`; false if unknown / inactive.
    bool portalFxProbe(int id, PortalFxProbe& out) const noexcept;

    // Diagnostics (audio thread safe).
    int activeTaps() const;
    int tailRefreshCount() const;
    uint64_t diffractionCapacityMisses() const; // published by process(); zero with a correctly prepared wall budget
    // E3d: the bounded diffraction search. Plain audio-thread counters: read them only while process() is not running.
    static constexpr long long kDefaultDiffractionUnits = 12000;  // ~60 us per period here (~5 ns per unit)
    struct DiffractionStats {
        long long budget = 0;                   // work units per control period for the multi-end search
        unsigned long long periods = 0;         // control periods so far
        long long unitsLast = 0, unitsMax = 0;  // all diffraction work in one period (one-end + follow + search)
        long long softActualUnitsLast=0,softActualUnitsMax=0;
        unsigned long long softEvaluations=0,softCacheHits=0;
        long long softEdgeUnitsLast = 0, softEdgeUnitsMax = 0; // E5 conservative linear-work bound, separate from resumable search
        long long searchUnitsMax = 0;           // multi-end search work in one period, largest (<= budget + one loop step)
        unsigned long long unitsTotal = 0;
        unsigned long long quick = 0, follows = 0, jobsStarted = 0, jobsFinished = 0, holdPeriods = 0;
        unsigned long long maxLatencyPeriods = 0;  // longest wait from a request to its finished search (control periods)
        unsigned long long latencySumPeriods = 0;  // sum over finished searches (mean = latencySumPeriods / jobsFinished)
        long long jobUnitsMax = 0;            // the largest single search, work units
    };
    DiffractionStats diffractionStats() const;
    bool tailIsCurrent() const; // all audio convolvers have consumed the latest geometry/decay/quality revision
    enum class MotionTailState { Off, Preparing, Ready };
    void setMotionTail(bool enabled) noexcept;
    MotionTailState motionTailState() const noexcept;
    // Message/control threads only. Immutable snapshot; never called by process().
    std::shared_ptr<const TailDiagnostics> tailDiagnostics() const;
    // Actual immutable modeled geometry, including the seeded roughness/clutter.
    // Control threads only; retaining it never involves the audio callback.
    std::shared_ptr<const Scene> sceneSnapshot() const;
    std::shared_ptr<BakePool> analysisPool() const;
    // Control/offline only: destination must have tailThread=false and no concurrent
    // process(). Copies the reference's audible IR and immutable modeled geometry,
    // never its audio history.
    // Only the reference worker is locked; its process() does not acquire this mutex.
    bool copyTailForOffline(const Engine& reference);

    // Control thread only. Empty or conflicting moving listener + uncoupled sources select the legacy estimator.
    void armRecordedPass(); // control; actual capture happens after setters on audio thread
    void stopRecordedPass();
    void clearRecordedPass(); // Discards capture and invalidates only tables baked from it.
    void recordPassAudio(bool playing) noexcept;
    struct RecordedPassStats { int state=0,samples=0;bool offPass=false; };
    RecordedPassStats recordedPassStats() const noexcept;
    struct RecordedPassData {
        int objects=0,samples=0;
        std::vector<double> poses; // row-major: samples * objects * 4
    };
    RecordedPassData exportRecordedPass() const;
    bool importRecordedPass(const RecordedPassData& data);
    // Optional recorded-pass matching policy in pose order (listener, then source points).
    void setBakedPaths(const std::vector<BakedPath>& paths, const std::vector<BakedYawMatch>& recordedYawMatch = {});
    // E19: true when an object's orientation depends on an independently moving target. Behaves like an uncoupled moving listener:
    // Blocked unless a recorded pass is available. Control thread only.
    void setBakeForcedBlock(bool blocked);
    enum class BakeState { NotBaked, Baking, Baked, Outdated, Cancelled, Blocked, Approximate, Failed };
    // Control thread requests only. workers=0 selects hardware concurrency minus one.
    void requestPathBake(unsigned workers=0);
    void cancelPathBake();
    // Drops every baked table (and any running bake); declared paths stay, state returns to NotBaked. Control thread only.
    // P4: also clears the undo cache, so an explicit clear is never silently undone by a cache restore.
    void clearPathBake();
    // P4: install tables restored from a saved project/preset. Control thread only. Every table must carry a
    // content signature equal to the freshly computed one of its group (and the current estimator); matching
    // tables are re-stamped with the live session counters and published exactly like a finished bake
    // (lock-free for the audio thread). Returns false and changes nothing when any table does not match.
    bool installBakedTables(const std::vector<BakedTable>& tables);
    // P4: current content signature of every bake group (control thread; same order as bakeStats().groups).
    std::vector<uint64_t> bakeContentSignatures() const;
    // P4: number of tables held in the bounded undo cache (<= kBakeCacheCap).
    int bakedCacheEntries() const;
    struct PathGroupStats {
        int group=-1;
        bool movesListener=false;
        std::vector<int> objects;
        BakeState state=BakeState::NotBaked;
        int percent=0,discontinuities=0,done=0,total=0;
    };
    struct BakeStats {
        enum class Source { None, Drawn, Recorded };
        static constexpr int sceneStatesPaused = 17;
        BakeState state=BakeState::NotBaked;
        Source source=Source::None;
        int percent=0, discontinuities=0,waitReason=0,workers=0,done=0,total=0;
        int restored=0; // P4: 0 = traced this session, 1 = restored from saved state, 2 = restored from the undo cache
        uint64_t hash=0,lookups=0,stations=0,resets=0,cancelled=0;
        double milliseconds=0;
        std::vector<PathGroupStats> groups;
    };
    // P1 diagnostics: worker-side timing of bake stations (steady_clock on the bake worker only; never the audio thread).
    struct BakeTraceStation { int group=0; double u=0; int kind=0; /*0 initial,1 validation*/ int rays=0; double queuedMs=0,doneMs=0; int activeAtQueue=0; bool retry=false; };
    struct BakeTraceDecision { int group=0; double a=0,b=0,error=0; int decision=0; /*0 accept,1 split,2 approximate*/ size_t nodes=0; double ms=0; };
    struct BakeTrace { std::vector<BakeTraceStation> stations; std::vector<BakeTraceDecision> decisions; double maxStepGapMs=0; uint64_t stepCalls=0,waitSteps=0; int activeLimit=0,workers=0; };
    BakeTrace bakeTrace() const;
    std::string bakeWorkerDiagnostics() const; // opt-in Windows station counters, control thread only
    BakeStats bakeStats() const;
    std::shared_ptr<const BakedTable> bakedTableSnapshot() const;
    std::vector<std::shared_ptr<const BakedTable>> bakedTablesSnapshot() const;
    // E4a. Tests with EngineConfig::manualWorker: one pass of the late-field worker, synchronously (control thread,
    // never while process() runs).
    void runWorkerStep();
    std::shared_ptr<const AutoLevelEnergy> autoLevelEnergy() const;
    bool autoLevelMoving() const;
    struct MotionStats {
        unsigned long long legacySwaps = 0;       // short (one block) IR swaps: geometry, quality, decay, directivity, mode 0
        unsigned long long transitionsStarted = 0, transitionsDone = 0;  // settle re-traces crossfaded in
        unsigned long long estimates = 0, held = 0, published = 0, accepted = 0;  // motion gain cycles; held (r,s,band) values
        unsigned long long retraceCancelled = 0;
        int transState = 0;                       // 0 idle, 1 published, 2 crossfading, 3 normalization handover
        uint64_t audioEpoch = 0;
        double lastEstimateMs = 0, maxEstimateMs = 0, lastRetraceMs = 0, maxRetraceMs = 0;
        long long lastEstimateWork = 0;
        double refListener[4] = {0, 0, 0, 0};    // listener pose of the newest late-field build
    };
    MotionStats motionStats() const;
    // R080-F5 (tests, EngineConfig::manualWorker): the pose-graph bank of the published Motion generation. Control
    // thread, never while process() or runWorkerStep() runs. Node 0 is the root room: its photos are the base set.
    struct MotionGraphBankInfo {
        bool graph = false;      // the world has a pose graph with two or more openings (EngineConfig::motionGraphBank)
        bool planned = false;    // the published generation waits for or holds a bank
        bool built = false;      // a complete bank is published
        bool limited = false;    // the bank did not fit (or failed); the status falls back as for anchors
        const char* reason = ""; // motionGraphReasonCode of a refused graph, "" otherwise
        int profile = 0;         // 0 none, 1 full, 2 short tail (2 s, Stereo shared), 3 room poses (keepRoomPoses)
        bool shortTail = false;  // the plan bounded the photos to 2 s (Stereo shared); also with room poses
        int nodes = 0, edges = 0, apertures = 0, keys = 0, keysBuilt = 0, snapshotCount = 0, exteriorFields = 0;
        size_t bytes = 0;        // graph bank alone (photos of nodes 1.., correlations, fields, gains)
        size_t estimate = 0;     // its estimate before the build
        size_t snapshotEstimate = 0; // estimated bytes of one node photo (all keys) used by the plan
        size_t baseBytes = 0;    // node 0: the base photo and its keys
        double seconds = 0., baseSeconds = 0.; // worker build time of the bank and of node 0
        struct Snapshot {
            int node = 0, key = 0;
            double x = 0., y = 0., z = 0.; // pose of the photo (resolved listener)
            double length = 0.;
            size_t bytes = 0;
            std::vector<double> energy;    // spectrum energy per voice (source, or receiver when shared)
            uint64_t hash = 0;             // FNV-1a of the spectra
        };
        std::vector<Snapshot> snapshots;
        std::vector<std::array<int, 3>> edgeList;  // a, b, aperture
        std::vector<float> edgeCorrelation;        // [edge][key]
        std::vector<float> keyCorrelation;         // [node][key - 1]
        std::vector<float> switchCorrelation;      // [a][b][key]
        std::vector<int> next;                     // [a][b]: first node on the way from a to b
    };
    MotionGraphBankInfo motionGraphBankInfo() const;
    // R080-F6 (tests): what the audio controller of the pose graph plays in the active Motion generation. Read
    // between process() calls on the thread that runs them (the controller state is audio-thread only).
    struct MotionGraphPlay {
        bool live = false;       // the generation's bank is published to the audio thread (graphLive)
        bool latched = false;    // the audio thread holds the bank (its photos are fed)
        bool active = false;     // the graph renders (else node 0 and the keys as before the bank)
        int bank = -1;           // the playing generation slot (changes at a handover)
        int nodes = 0;
        int a = 0, b = 0;        // nodes mixed in this FFT block
        float position = 0.f;    // weight of b
        bool direct = false;     // a direct two-node slide (no graph edge)
        int edge = -1;           // graph edge of the pair, -1 for a single node or a direct slide
        int aperture = -1;       // committed aperture (hysteresis)
        int targetA = -1, targetB = -1;
        float targetT = 0.f;
        uint64_t warmUntil = 0;  // sample count when a bank that joined a playing set starts to render
        int handoverNode = -1;
        uint64_t switches = 0;   // committed aperture changes since the bank was latched
    };
    MotionGraphPlay motionGraphPlay() const;
    // Late energy actually applied per receiver/source/band: (applied gain)^2 x (band energy of the IR it feeds),
    // [(r*S + s)*7 + b]. Control thread, only while process() is not running.
    std::vector<double> lateAppliedEnergy() const;
    // Hash of the late-field state that decides the sound from now on: the IR spectra each shared convolver uses and
    // the gains applied. Equal hashes = the same late field for the same input. Control thread, process() not running.
    uint64_t lateStateHash() const;

    struct TailWorkStats {
        uint64_t processCalls = 0;
        uint64_t lastParts = 0;    // active FDL partition MACs in the last process() call
        uint64_t maxParts = 0;     // peak active FDL partition MACs in any single process() call
        uint64_t totalParts = 0;
        int activeChannels = 0;    // current shared tail channels (groupRows) or S*R
        int slotPartitions = 0;    // current IR partitions in active slot
    };
    TailWorkStats tailWorkStats() const noexcept;
    void resetTailWorkStats() noexcept;

    // P7 Step 2 profiler (zero cost when VERB_P7_PROFILE != 1).
    struct P7ProfileStats {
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
        uint64_t workerStepCalls = 0, workerRebuilds = 0, workerRebuildsCancelled = 0;
        uint64_t workerMotionEsts = 0, workerRebuildNs = 0, workerMotionEstNs = 0, workerBakeStepNs = 0;
        uint64_t workerSettleTriggers = 0, workerLegacyTriggers = 0, workerJumpTriggers = 0;
        uint64_t motionPhotoBuilds = 0, motionGridBuilds = 0, motionAnchorBuilds = 0, motionAnchorNs = 0;
    };
    P7ProfileStats p7ProfileStats() const;
    void resetP7ProfileStats();

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

}  // namespace verb
