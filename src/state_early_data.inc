// Immutable geometry and audio-owned early solver storage. The worker sizes and
// publishes these with the StateBank, then reclaims them after audio retirement.
using EarlyStateGains = std::array<float, kMaxStateKeys>;
constexpr EarlyStateGains kBaseEarlyGains{{1.f, 0.f, 0.f}};

struct DiffMemo {
    Vec3 S{}, R{};
    double c = 0;
    uint64_t serial = 0;
    bool valid = false, found = false;
    DiffPath dp;
    DiffSeq seq;
    bool want = false, urgent = false;
    Vec3 wS{}, wR{};
    uint64_t wantPeriod = 0, wantSince = 0;
    DiffPath held;
    int hold = 0;
    uint64_t epoch = 0;
    bool exact = true;
};
struct SoftMemo {Vec3 a{},b{},point{};uint64_t serial=0,generation=0;double speed=0;float gain[NB]={};bool ok=false;};
struct AmpMemo {uint64_t serial=0,epoch=0,revision=0;double len=0,early=0,speed=0;Found value;};

struct EarlySolveData {
    const World* world = nullptr; // null means the live base world
    std::vector<SoftMemo> soft;
    std::vector<AmpMemo> amp;
    std::vector<DiffMemo> diffraction;
    int stride = 0;
    int64_t spent = 0;
    size_t cursor = 0, next = 0;
    bool deferred = false;
    DiffractionScratch scratch;
    DiffractionSearch job;
    int jobSlot = -1;
    uint64_t jobMisses = 0, jobSince = 0;

    void prepare(size_t links, int surfaces, int walls) {
        stride = surfaces;
        soft.resize(links * (size_t)stride * 4);
        amp.resize(links * (size_t)stride);
        diffraction.resize(links * 2);
        scratch.prepare((size_t)walls);
    }
};

struct StateEarlyPaths {
    std::vector<Found> paths; // link * capacity, image traversal order
    std::vector<size_t> counts;
    std::vector<float> directTransmission;
    std::vector<double> earlyLevel;
    std::vector<uint64_t> poseEpoch;
    size_t capacity = 0;

    void prepare(size_t links, size_t sources, size_t count) {
        capacity = count;
        paths.resize(links * capacity);
        counts.resize(links);
        directTransmission.resize(links);
        earlyLevel.resize(sources);
        poseEpoch.resize(sources);
    }
    const Found* at(size_t link) const noexcept { return paths.data() + link * capacity; }
    void store(size_t link, const std::vector<Found>& found) {
        assert(found.size() <= capacity);
        counts[link] = found.size();
        std::copy(found.begin(), found.end(), paths.begin() + link * capacity);
    }
};

struct StateEarlyKey {
    std::unique_ptr<World> world;
    EarlySolveData solve;
};

struct StateEarlyBank {
    std::array<std::unique_ptr<StateEarlyKey>, kMaxStateKeys> keys;
    std::array<StateEarlyPaths, kMaxStateKeys> paths;
    unsigned worldMask = 1;
    std::vector<unsigned> pathMasks; // per source, for the last solved pose
    std::vector<unsigned> settledMasks; // paths awaiting soft-leg or diffraction work stay on the solve schedule
    std::vector<Found> mixed;
};
