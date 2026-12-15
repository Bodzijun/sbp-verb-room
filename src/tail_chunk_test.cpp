#include "state_test_support.hpp"
#include "bake_pool.hpp"

namespace {
bool sameMoments(const TailHist& a, const TailHist& b) {
    if (a.nBins != b.nBins || a.h.size() != b.h.size()) return false;
    const auto bytes = a.nBins * sizeof(double);
    for (size_t r = 0; r < a.h.size(); ++r)
        for (int band = 0; band < NB; ++band)
            if (std::memcmp(a.h[r][band].data(), b.h[r][band].data(), bytes) ||
                std::memcmp(a.h2[r][band].data(), b.h2[r][band].data(), bytes))
                return false;
    return true;
}

std::pair<uint64_t, uint64_t> sharedEngine(const Scene& scene, unsigned width) {
    auto cfg = config(true, 3073);
    cfg.rebuildWorkers = width;
    cfg.tailThread = true;
    cfg.motionMode = 1;
    Engine engine(scene, cfg);
    Audio audio(engine);
    const auto initial = engine.lateStateHash();
    for (int step = 1; step <= 20; ++step) {
        const auto p = scene.listenerPos;
        engine.setListener(p.x + .02 * step, p.y, p.z, scene.listenerYaw);
        audio.tick(engine);
        engine.runWorkerStep();
    }
    for (int blockIndex = 0; blockIndex < 500 && !engine.motionStats().transitionsDone; ++blockIndex) {
        audio.tick(engine);
        engine.runWorkerStep();
    }
    check(engine.motionStats().transitionsDone > 0, "settle completed the shared handover");
    const auto settled = engine.lateStateHash();
    check(initial != settled, "moved pose rebuilt the shared tail");
    std::printf("rebuildWorkers=%u initial=%016llx settled=%016llx\n", width,
                (unsigned long long)initial, (unsigned long long)settled);
    return {initial, settled};
}
}  // namespace

int main() {
    BakePool pool(14);
    for (int sourceCount : {1, 8, 32}) {
        auto scene = smallRoom(sourceCount);
        scene.stateAxes.clear();
        scene.length = 1.25;
        std::vector<TailTraceSource> requests;
        std::vector<TailHist> reference;
        for (int s = 0; s < sourceCount; ++s) {
            const int seed = scene.seed + 131 * s;
            requests.push_back({scene.sources[s], seed});
            reference.push_back(traceTail(scene, requests.back().source, scene.receivers, 1, 3073, seed, false));
        }
        for (unsigned width : {1u, 2u, 4u, 14u}) {
            const auto result = traceTailBatch(scene, requests, scene.receivers, 1, 3073, {&pool, width});
            check(result.size() == reference.size() &&
                  std::equal(reference.begin(), reference.end(), result.begin(), sameMoments),
                  "ordered batch moments match individual serial traces byte for byte");
        }
        if (sourceCount == 8) {
            std::atomic<int> polls{0};
            try {
                traceTailBatch(scene, requests, scene.receivers, 1, 3073, {&pool, 14, [&] { return ++polls > 20; }});
                check(false, "cancelled batch throws");
            } catch (const std::runtime_error&) {
                const auto retry = traceTailBatch(scene, requests, scene.receivers, 1, 3073, {&pool, 14});
                check(std::equal(reference.begin(), reference.end(), retry.begin(), sameMoments),
                      "cancelled batch joins all workers and permits a bit-exact retry");
            }
            const auto serial = sharedEngine(scene, 1);
            for (unsigned width : {2u, 4u, 14u})
                check(sharedEngine(scene, width) == serial, "shared initial and settled states are bit-identical");
        }
    }
    check(audioAllocations == 0, "audio callback does not allocate");
    std::printf("Tail chunks %d/%d\n", checks - failures, checks);
    return failures != 0;
}
