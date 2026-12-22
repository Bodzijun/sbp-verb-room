// R080-F5: the Motion pose-graph bank (B-lite step 2). The worker builds node x key photos for scenes with two or
// more openings, only under the internal switch EngineConfig::motionGraphBank. The audio thread does not read
// the bank yet (R080-F6), so these tests read it through Engine::motionGraphBankInfo().
//
//   --graph-bank       the ctest r080_f5_graph_bank (quick: C2a per-source, C5 shared, the refusals, the switch
//                      off, an edit and engines destroyed during the build)
//   --graph-bank-full  long: C1, C2a, C2b, C3, C5, C5b per-source and shared, the AmbiX and 96 kHz profiles and
//                      the node photos against Physics on more nodes (memory and build-time table of the report)

namespace graphbank {

EngineConfig setup(bool shared, bool graph, int rays) {
    auto cfg = config(shared, rays);
    cfg.motionTail = true;
    cfg.maxEarlyDelaySec = .4;
    cfg.motionGraphBank = graph;
    return cfg;
}

// The listener and its receivers moved to a node pose (all three coordinates).
Scene atPose(Scene scene, Vec3 pose) {
    for (auto& mic : scene.receivers) mic.pos = mic.pos + (pose - scene.listenerPos);
    scene.listenerPos = pose;
    return scene;
}

double mib(size_t bytes) { return (double)bytes / (1024. * 1024.); }

// Runs the worker until the graph bank of the published generation is complete or refused.
Engine::MotionGraphBankInfo drainGraph(Engine& engine) {
    drainMotion(engine);
    Audio silence(engine, hostBlock);
    for (int i = 0; i < 64; ++i) {
        auto info = engine.motionGraphBankInfo();
        if (!info.planned || info.built || info.limited) return info;
        engine.runWorkerStep();
        silence.tick(engine, 8);
    }
    return engine.motionGraphBankInfo();
}

const char* profileName(int profile) {
    return profile == 1 ? "full" : profile == 2 ? "short-tail" : profile == 3 ? "room-poses" : "none";
}

void print(const std::string& name, bool shared, const Engine::MotionGraphBankInfo& info, const StateTailStatus& status) {
    std::printf("graph-bank,%s,shared=%d,graph=%d,planned=%d,built=%d,limited=%d,reason=%s,profile=%s,short_tail=%d,"
                "nodes=%d,edges=%d,apertures=%d,keys=%d/%d,snapshots=%d,fields=%d,bank_MB=%.3f,estimate_MB=%.3f,"
                "node_estimate_MB=%.3f,base_MB=%.3f,bank_s=%.2f,base_s=%.2f,status=%d,status_reason=%s,anchors=%d,"
                "anchors_limited=%d,extra_MB=%.3f,anchor_MB=%.3f\n",
                name.c_str(), shared, info.graph, info.planned, info.built, info.limited, info.reason,
                profileName(info.profile), info.shortTail, info.nodes, info.edges, info.apertures, info.keysBuilt, info.keys,
                info.snapshotCount, info.exteriorFields, mib(info.bytes), mib(info.estimate), mib(info.snapshotEstimate),
                mib(info.baseBytes), info.seconds, info.baseSeconds, (int)status.phase, status.reasonCode,
                status.motionAnchorCount, status.motionAnchorsLimited, status.extraMemoryMB, status.motionAnchorMemoryMB);
    for (const auto& shot : info.snapshots) {
        double energy = 0.;
        for (double e : shot.energy) energy += e;
        std::printf("graph-bank-photo,%s,shared=%d,node=%d,key=%d,pose=%.3f/%.3f/%.3f,length_s=%.3f,MB=%.3f,energy=%.9g,"
                    "hash=%016llx\n", name.c_str(), shared, shot.node, shot.key, shot.x, shot.y, shot.z, shot.length,
                    mib(shot.bytes), energy, (unsigned long long)shot.hash);
    }
    const int n = info.nodes, keys = info.keys;
    for (int e = 0; e < info.edges; ++e) {
        std::printf("graph-bank-edge,%s,shared=%d,edge=%d,%d-%d,aperture=%d,rho", name.c_str(), shared, e,
                    info.edgeList[(size_t)e][0], info.edgeList[(size_t)e][1], info.edgeList[(size_t)e][2]);
        for (int k = 0; k < keys; ++k) std::printf(" %.6f", info.edgeCorrelation[(size_t)(e * keys + k)]);
        std::printf("\n");
    }
    for (int a = 0; a < n; ++a) {
        std::printf("graph-bank-node,%s,shared=%d,node=%d,key_rho", name.c_str(), shared, a);
        for (int k = 1; k < keys; ++k) std::printf(" %.6f", info.keyCorrelation[(size_t)(a * (keys - 1) + k - 1)]);
        std::printf(",next");
        for (int b = 0; b < n; ++b) std::printf(" %d", info.next[(size_t)(a * n + b)]);
        std::printf(",switch_rho_key0");
        for (int b = 0; b < n; ++b) std::printf(" %.4f", info.switchCorrelation[(size_t)((a * n + b) * keys)]);
        std::printf("\n");
    }
}

// The structure of a complete bank: photos = nodes x keys, correlations finite in [-1, 1], next[] walks edges.
// profile < 0: the whole graph, or the 2 s photo of Stereo shared when the plan needs it.
void checkBank(const std::string& name, const Engine::MotionGraphBankInfo& info, const StateTailStatus& status,
               int nodes, int keys, int profile, bool shared) {
    const int n = info.nodes;
    const bool profileOk = profile >= 0 ? info.profile == profile : info.profile == 1 || (shared && info.profile == 2);
    check(info.built && !info.limited && info.nodes == nodes && info.keysBuilt == keys && profileOk,
          "The graph bank is complete with the expected nodes, keys and profile");
    check(info.snapshotCount == info.nodes * info.keysBuilt && (int)info.snapshots.size() == info.snapshotCount,
          "The bank holds one photo per node and key");
    bool rho = !info.edgeCorrelation.empty();
    for (float v : info.edgeCorrelation) rho &= std::isfinite(v) && v >= -1.f && v <= 1.f;
    for (float v : info.keyCorrelation) rho &= std::isfinite(v) && v >= -1.f && v <= 1.f;
    for (float v : info.switchCorrelation) rho &= std::isfinite(v) && v >= -1.f && v <= 1.f;
    check(rho, "Edge, key and switch correlations are finite and within [-1, 1]");
    const auto adjacent = [&](int a, int b) {
        for (const auto& edge : info.edgeList)
            if ((edge[0] == a && edge[1] == b) || (edge[0] == b && edge[1] == a)) return true;
        return false;
    };
    bool walks = (int)info.next.size() == n * n;
    for (int a = 0; walks && a < n; ++a)
        for (int b = 0; walks && b < n; ++b) {
            int at = a, steps = 0;
            while (at != b && steps <= n) {
                const int hop = info.next[(size_t)(at * n + b)];
                if (hop < 0 || !adjacent(at, hop)) { walks = false; break; }
                at = hop;
                ++steps;
            }
            walks &= at == b && info.next[(size_t)(a * n + a)] == a;
        }
    check(walks, "next[a][b] follows graph edges from every node to every node");
    bool distinct = true;
    for (size_t i = 0; i < info.snapshots.size(); ++i)
        for (size_t j = i + 1; j < info.snapshots.size(); ++j)
            if (info.snapshots[i].key == info.snapshots[j].key && info.snapshots[i].hash == info.snapshots[j].hash)
                distinct = false;
    check(distinct, "Every node photo of a key is its own trace");
    check(status.phase == StateTailPhase::Ready && status.motionAnchorCount == info.nodes && !status.motionAnchorsLimited
          && status.extraMemoryMB <= 256., "The status reports the graph nodes within the 256 MiB budget");
}

std::string summary(const Engine::MotionGraphBankInfo& info, const Engine::MotionGraphBankInfo::Snapshot& shot) {
    double energy = 0.;
    for (double e : shot.energy) energy += e;
    char text[160];
    std::snprintf(text, sizeof text, "node=%d key=%d energy=%.9g hash=%016llx nodes=%d", shot.node, shot.key, energy,
                  (unsigned long long)shot.hash, info.nodes);
    return text;
}

// A node photo of the bank equals the base photo of a Motion engine authored at that pose, and that engine equals
// static Physics there (the R080-F1 criterion, |dB| <= 0.001 for Direct+Early and Tail).
void nodeMatchesPhysics(const std::string& name, const Scene& scene, bool shared, int rays,
                        const Engine::MotionGraphBankInfo& info, int node, double physicsLimit = .001) {
    const auto at = std::find_if(info.snapshots.begin(), info.snapshots.end(),
                                 [&](const auto& s) { return s.node == node && s.key == 0; });
    check(at != info.snapshots.end(), "The bank holds the node photo");
    if (at == info.snapshots.end()) return;
    const Vec3 pose{at->x, at->y, at->z}; // the photo's (resolved) listener
    const auto authored = atPose(scene, pose);
    Engine reference(authored, setup(shared, false, rays));
    drainMotion(reference);
    const auto own = reference.motionGraphBankInfo();
    double worst = 0.;
    bool same = true;
    for (const auto& shot : info.snapshots) {
        if (shot.node != node) continue;
        const auto match = std::find_if(own.snapshots.begin(), own.snapshots.end(),
                                        [&](const auto& s) { return s.node == 0 && s.key == shot.key; });
        if (match == own.snapshots.end() || match->energy.size() != shot.energy.size()) {
            same = false;
            continue;
        }
        same &= match->hash == shot.hash;
        for (size_t v = 0; v < shot.energy.size(); ++v) {
            // A voice silent at this pose in both photos (a source the pose does not hear) is equal.
            const double delta = shot.energy[v] == match->energy[v] ? 0. : db(shot.energy[v] / match->energy[v]);
            worst = std::max(worst, std::abs(delta));
            same &= std::isfinite(delta);
        }
        std::printf("graph-bank-node-photo,%s,shared=%d,node=%d,key=%d,pose=%.3f/%.3f/%.3f,bank={%s},reference_hash=%016llx,"
                    "same_hash=%d\n", name.c_str(), shared, node, shot.key, pose.x, pose.y, pose.z, summary(info, shot).c_str(),
                    (unsigned long long)match->hash, match->hash == shot.hash);
    }
    std::printf("graph-bank-node-photo,%s,shared=%d,node=%d,max_delta_dB=%.6f\n", name.c_str(), shared, node, worst);
    check(same && worst <= .001, "A node photo equals the photo traced at that pose (same spectra, |dB| <= 0.001)");
    auto physicsSetup = setup(shared, false, rays);
    physicsSetup.motionTail = false;
    Engine physics(authored, physicsSetup);
    drain(physics);
    double physicsWorst = 0.;
    bool finite = true;
    for (double x : {0., 1.}) {
        reference.setSceneState(x);
        physics.setSceneState(x);
        for (int mask : {3, 4}) {
            const auto a = response(reference, mask), b = response(physics, mask);
            for (size_t g = 0; g < a.size(); ++g) {
                const double ta = total(a[g]), tb = total(b[g]);
                if (ta == 0. && tb == 0.) continue;
                const double delta = db(ta / tb);
                std::printf("graph-bank-physics,%s,shared=%d,node=%d,x=%.0f,%s,group=%zu,delta_dB=%+.6f\n", name.c_str(),
                            shared, node, x, mask == 4 ? "Tail" : "Direct+Early", g, delta);
                finite &= std::isfinite(delta);
                physicsWorst = std::max(physicsWorst, std::abs(delta));
            }
        }
    }
    std::printf("graph-bank-physics,%s,shared=%d,node=%d,max_delta_dB=%.6f,limit=%.3f\n", name.c_str(), shared, node,
                physicsWorst, physicsLimit);
    check(finite && physicsWorst <= physicsLimit, physicsLimit <= .001
          ? "At the node pose the photo plays as static Physics (|dB| <= 0.001)"
          : "At the node pose the shared photo plays as static Physics (the R080-F1 shared bound)");
}

struct Case {
    const char* name;
    std::string text;
    int nodes, keys;
};

Engine::MotionGraphBankInfo runCase(const Case& c, bool shared, int rays, int profile, int nodes = -1) {
    const auto scene = parsed(c.text, c.name);
    const auto start = Clock::now();
    Engine engine(scene, setup(shared, true, rays));
    const auto info = drainGraph(engine);
    const auto status = engine.stateTailStatus();
    print(c.name, shared, info, status);
    std::printf("graph-bank-time,%s,shared=%d,wall_s=%.2f\n", c.name, shared,
                std::chrono::duration<double>(Clock::now() - start).count());
    checkBank(c.name, info, status, nodes < 0 ? c.nodes : nodes, c.keys, profile, shared);
    return info;
}

// The switch off: the scene is exactly the R080-F4 engine (single anchor, no graph, no bank).
void switchOff(const std::string& name, const Scene& scene, bool shared, int rays) {
    Engine engine(scene, setup(shared, false, rays));
    drainMotion(engine);
    engine.runWorkerStep();
    const auto info = engine.motionGraphBankInfo();
    const auto status = engine.stateTailStatus();
    print(name + " (switch off)", shared, info, status);
    check(!info.graph && !info.planned && !info.built && !info.limited && status.motionAnchorCount == 1 &&
          status.phase == StateTailPhase::Unavailable &&
          std::strcmp(status.reasonCode, "motion-door-topology-single-anchor") == 0,
          "Switch off: no graph, no bank, the single-anchor status as before");
}

void refusal(const std::string& name, const Scene& scene, int rays, const char* expectedOff) {
    for (bool graph : {false, true}) {
        Engine engine(scene, setup(false, graph, rays));
        drainMotion(engine);
        engine.runWorkerStep();
        const auto info = engine.motionGraphBankInfo();
        const auto status = engine.stateTailStatus();
        print(name + (graph ? " (switch on)" : " (switch off)"), false, info, status);
        const char* expected = graph ? "motion-door-topology-graph-limit" : expectedOff;
        check(!info.planned && !info.built && status.phase == StateTailPhase::Unavailable &&
              std::strcmp(status.reasonCode, expected) == 0 && status.motionAnchorCount <= 1,
              graph ? "A refused graph reports motion-door-topology-graph-limit" : "Switch off keeps the code of today");
    }
}

// An edit rebuilds the bank; engines destroyed while the bank is being built leave no memory behind.
void lifetime(const Scene& scene, int rays) {
    {
        Engine engine(scene, setup(false, true, rays));
        const auto first = drainGraph(engine);
        const size_t heapFirst = testLiveHeapBytes.load();
        auto edited = scene;
        for (auto& material : edited.mats)
            if (material.name == "Live_wall")
                for (auto& alpha : material.alpha) alpha = std::min(.95, alpha * 1.5);
        check(engine.setScene(edited), "The edited scene is accepted");
        const auto second = drainGraph(engine);
        const size_t heapSecond = testLiveHeapBytes.load();
        std::printf("graph-bank-edit,first_MB=%.3f,second_MB=%.3f,heap_first_MB=%.3f,heap_second_MB=%.3f,"
                    "first_hash=%016llx,second_hash=%016llx\n", mib(first.bytes), mib(second.bytes), mib(heapFirst),
                    mib(heapSecond), first.snapshots.empty() ? 0ull : (unsigned long long)first.snapshots.back().hash,
                    second.snapshots.empty() ? 0ull : (unsigned long long)second.snapshots.back().hash);
        check(first.built && second.built && second.nodes == first.nodes && second.snapshotCount == first.snapshotCount &&
              !first.snapshots.empty() && !second.snapshots.empty() &&
              first.snapshots.back().hash != second.snapshots.back().hash,
              "An edit of the scene rebuilds the whole bank");
        check(heapSecond <= heapFirst + (size_t)(first.bytes / 4) + 16u * 1024u * 1024u,
              "The previous generation and its bank are released after the edit");
    }
    // A real worker thread; the engine is destroyed before, during and after the bank build.
    size_t baseline = 0;
    for (int cycle = 0; cycle < 4; ++cycle) {
        const size_t before = testLiveHeapBytes.load();
        double waited = 0.;
        int anchors = -1;
        {
            auto cfg = setup(false, true, rays);
            cfg.manualWorker = false;
            cfg.tailThread = true;
            Engine engine(scene, cfg);
            Audio audio(engine, hostBlock);
            const auto start = Clock::now();
            const double limit = cycle == 0 ? 2. : cycle == 1 ? 30. : 60.;
            while ((waited = std::chrono::duration<double>(Clock::now() - start).count()) < limit) {
                audio.tick(engine, 4);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                const auto status = engine.stateTailStatus();
                anchors = status.motionAnchorCount;
                // cycle 1: the base set plays, the bank is being built; cycle 2: the bank is complete.
                if (cycle == 1 && status.phase == StateTailPhase::Ready && anchors == 1 && waited > 1.) break;
                if (cycle >= 2 && anchors > 1) break;
            }
            if (cycle == 1) std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        }
        const size_t after = testLiveHeapBytes.load();
        if (cycle == 0) baseline = after;
        std::printf("graph-bank-destroy,cycle=%d,waited_s=%.2f,anchors=%d,heap_before_MB=%.3f,heap_after_MB=%.3f\n", cycle,
                    waited, anchors, mib(before), mib(after));
        if (cycle > 0)
            check(after <= baseline + 2u * 1024u * 1024u,
                  cycle == 1 ? "Destroying the engine during the bank build leaves no memory behind"
                             : "Destroying an engine with a complete bank leaves no memory behind");
    }
}

void quick() {
    const auto start = Clock::now();
    constexpr int rays = 8000;
    // The switch off: as R080-F4 (the regression suite checks the hashes).
    const auto c2a = parsed(chain(), "C2a");
    switchOff("C2a chain of rooms", c2a, false, rays);

    // C2a per-source: 7 nodes x 2 keys; two room nodes against Physics.
    const Case chainCase{"C2a chain of rooms", chain(), 7, 2};
    const auto info = runCase(chainCase, false, rays, 1);
    nodeMatchesPhysics("C2a chain of rooms", c2a, false, rays, info, 3);
    nodeMatchesPhysics("C2a chain of rooms", c2a, false, rays, info, 6);

    // C5 shared: two parallel openings between the same rooms (6 nodes).
    runCase({"C5 door and window in one partition", doorAndWindow(), 6, 2}, true, rays, 1);

    // Refusals: one code for the graph limits, cycles and listeners outside the plan, only with the switch on.
    const auto house = parsed(verb::test::motionHouse, "House");
    auto fourExits = parsed(houseFourExits(), "4 exits");
    refusal("four exits of one house", fourExits, rays, "motion-door-topology-single-anchor");
    refusal("three rooms in a ring", parsed(threeRoomRing, "ring"), rays, "motion-door-topology-single-anchor");

    lifetime(c2a, rays);
    std::printf("graph-bank,seconds=%.1f\n", std::chrono::duration<double>(Clock::now() - start).count());
}

void full() {
    const auto start = Clock::now();
    constexpr int rays = 24000; // the R080-F1 probe configuration (erOrder 1, two rebuild threads)
    const std::array<Case, 6> cases{{
        {"C1 two halls and a corridor", aperture::corridor, 7, 2},
        {"C2a chain of rooms", chain(), 7, 2},
        {"C2b chain, three keys", chainSequence(), 7, 3},
        {"C3 house with two exits", houseTwoExits(), 7, 2},
        {"C5 door and window in one partition", doorAndWindow(), 6, 2},
        {"C5b door and street window", doorAndStreetWindow(), 7, 2}}};
    for (bool shared : {false, true})
        for (const auto& c : cases) {
            // C1 shared does not fit at full length: the 2 s photo of the Stereo shared profile.
            const bool shortTail = shared && std::strcmp(c.name, "C1 two halls and a corridor") == 0;
            const auto info = runCase(c, shared, rays, shortTail ? 2 : -1);
            if (shortTail) check(info.shortTail, "C1 shared fits the budget with the 2 s photo");
        }
    // Node photos against Physics on further scenes and nodes (per-source; shared reports the deltas).
    const auto c3 = parsed(houseTwoExits(), "C3");
    {
        Engine engine(c3, setup(false, true, rays));
        const auto info = drainGraph(engine);
        nodeMatchesPhysics("C3 house with two exits", c3, false, rays, info, 1); // back-door threshold indoors
        nodeMatchesPhysics("C3 house with two exits", c3, false, rays, info, 3); // 3w outside the back door
    }
    const auto c5 = parsed(doorAndWindow(), "C5");
    {
        Engine engine(c5, setup(false, true, rays));
        const auto info = drainGraph(engine);
        nodeMatchesPhysics("C5 door and window in one partition", c5, false, rays, info, 3); // room B, both openings
        nodeMatchesPhysics("C5 door and window in one partition", c5, false, rays, info, 2); // window threshold in B
    }
    // Shared: the node photo is the photo traced at the pose; the shared Motion path itself differs from Physics by
    // up to 0.016 dB at an authored listener (R080-F1, 1.4), so that bound applies there.
    const auto c2a = parsed(chain(), "C2a");
    {
        Engine engine(c2a, setup(true, true, rays));
        const auto info = drainGraph(engine);
        nodeMatchesPhysics("C2a chain of rooms", c2a, true, rays, info, 3, .02);
    }
    // Two-pose profiles: AmbiX receivers (shared) and Stereo shared at 96 kHz keep the room poses.
    {
        auto ambix = parsed(chain(), "C2a AmbiX");
        ambix.receivers = makeReceiverArray(Layout::AmbiX1, ambix.listenerPos, .1);
        Engine engine(ambix, setup(true, true, rays));
        const auto info = drainGraph(engine);
        const auto status = engine.stateTailStatus();
        print("C2a AmbiX FOA", true, info, status);
        check(info.built && info.profile == 3 && info.nodes == 3, "AmbiX keeps the room poses of the graph");
    }
    {
        auto high = parsed(chain(), "C2a 96 kHz");
        high.sr = 96000;
        Engine engine(high, setup(true, true, rays));
        const auto info = drainGraph(engine);
        const auto status = engine.stateTailStatus();
        print("C2a Stereo shared 96 kHz", true, info, status);
        check(info.built && info.profile == 3 && info.nodes == 3, "Stereo shared at 96 kHz keeps the room poses of the graph");
    }
    const auto c1 = parsed(aperture::corridor, "C1");
    refusal("C1, listener outside the plan", atPose(c1, Vec3{-3., 4., 1.4}), 8000, "motion-door-topology-single-anchor");
    std::printf("graph-bank-full,seconds=%.1f\n", std::chrono::duration<double>(Clock::now() - start).count());
}

} // namespace graphbank
