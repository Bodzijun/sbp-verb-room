// R080-F6: the audio controller of the Motion pose graph (B-lite step 3). With EngineConfig::motionGraphBank the
// audio thread mixes two graph nodes x two keys (MotionGraphControl); these tests listen to it.
//
//   --graph-audio   the ctest r080_f6_graph_audio: a listener standing at a node plays static Physics (C1, C2a,
//                   C3, C5, C5b), walks through the openings without discontinuities, a bank that appears while
//                   the set plays, an edit while walking, hysteresis, the direct slide outside, leaving Motion,
//                   engines destroyed with a live graph, one opening bit for bit with the switch on

namespace graphaudio {

using graphbank::atPose;
using graphbank::drainGraph;
using graphbank::setup;

constexpr int rays = 4000; // the node photos and Physics use the same rays: the comparisons hold at any count
constexpr double tickSeconds = (double)hostBlock / rate;
// Largest change of the node weights in one 128-sample control period: the pair's weight slews 0.05 s per unit,
// so the L1 distance of the node weights moves by at most twice that step (one node loses what the other gains).
const double periodStep = 128. / (.05 * rate);
const double weightLimit = 2. * periodStep + 1e-5;
// A click raises the 4-8 kHz energy of a 5 ms window by more than 6.02 dB over both neighbours two windows away
// (the C1b criterion of the multiroom walk, path()).
constexpr double spikeLimit = 6.02;
// Envelope: the level of 50 ms windows of a noise-driven tail. A walk at 1 m/s changes the static Physics tail by
// at most ~0.5 dB per 50 ms (a door at 15 dB over 1.5 m), noise itself moves a 50 ms level by ~0.3 dB; a step of
// 3 dB (half the power) in 50 ms is a dropout or a jump that the slew of 0.05 s per pose unit must not produce.
constexpr double envelopeLimit = 3.;

std::array<double, kMaxMotionPoses> nodeWeights(const Engine::MotionGraphPlay& play) {
    std::array<double, kMaxMotionPoses> w{};
    if (!play.active) {
        w[0] = 1.;
        return w;
    }
    w[(size_t)play.a] += 1. - play.position;
    w[(size_t)play.b] += play.position;
    return w;
}

double weightDistance(const std::array<double, kMaxMotionPoses>& a, const std::array<double, kMaxMotionPoses>& b) {
    double d = 0.;
    for (size_t i = 0; i < a.size(); ++i) d += std::abs(a[i] - b[i]);
    return d;
}

// Ticks silence until the controller renders the graph.
bool waitActive(Engine& engine, int maxTicks = 12 * second) {
    Audio audio(engine, hostBlock);
    for (int i = 0; i < maxTicks; ++i) {
        if (engine.motionGraphPlay().active) return true;
        audio.tick(engine);
    }
    return engine.motionGraphPlay().active;
}

// Ticks until the pair holds one node (the slew settled at a node pose).
bool settleAt(Engine& engine, int node, int maxTicks = 4 * second) {
    Audio audio(engine, hostBlock);
    for (int i = 0; i < maxTicks; ++i) {
        const auto play = engine.motionGraphPlay();
        if (play.active && play.a == node && play.b == node) {
            audio.tick(engine, second / 2);
            return true;
        }
        audio.tick(engine);
    }
    return false;
}

struct Trace {
    std::vector<float> out;        // first output channel
    bool finite = true;
    double maxWeightStep = 0.;     // largest L1 change of the node weights between two control periods
    double spike = 0.;             // dB, 4-8 kHz, tone input
    double envelope = 0.;          // dB, largest change of a 50 ms level, noise input
    int directPeriods = 0, nodePeriods = 0, activePeriods = 0, handovers = 0;
    double rootWeightMax = 0.;     // largest weight of node 0 during the marked part
    std::vector<int> pairs;        // a * 8 + b of every active period (for the path report)
    struct Tick { float x, y, position; int a, b, aperture, edge; bool direct, active; };
    std::vector<Tick> ticks;       // recorded ticks (t >= 0), for the report of the largest envelope step
};

double spikeOf(const std::vector<float>& x) {
    std::vector<double> hf;
    for (int i = 0; i + 240 <= (int)x.size(); i += 120) hf.push_back(bandEnergy(x, i));
    double highest = 1.;
    for (size_t i = 2; i + 2 < hf.size(); ++i) highest = std::max(highest, hf[i] / std::max({1e-28, hf[i - 2], hf[i + 2]}));
    return db(highest);
}

double envelopeOf(const std::vector<float>& x, size_t* at = nullptr) {
    constexpr int window = rate / 20;
    std::vector<double> level;
    for (int i = 0; i + window <= (int)x.size(); i += window) {
        double e = 0.;
        for (int j = 0; j < window; ++j) e += (double)x[(size_t)(i + j)] * x[(size_t)(i + j)];
        level.push_back(db(e / window));
    }
    double worst = 0.;
    for (size_t i = 1; i < level.size(); ++i)
        if ((level[i] > -90. || level[i - 1] > -90.) && std::abs(level[i] - level[i - 1]) > worst) {
            worst = std::abs(level[i] - level[i - 1]);
            if (at) *at = i * (size_t)window;
        }
    return worst;
}

using Point = std::array<double, 2>;

// Walks the polyline at `speed` m/s; tone (C1b generator) or noise into every source; `each(tick)` runs before
// every tick (worker steps, edits). `mark(position)` selects the periods counted in rootWeightMax.
template<class Each, class Mark>
Trace walk(Engine& engine, const Scene& scene, const std::vector<Point>& path, double speed, bool tone, int mask,
           double settleSeconds, Each each, Mark mark) {
    Audio audio(engine, hostBlock);
    engine.setSoloMask(mask);
    std::vector<double> lengths{0.};
    for (size_t i = 1; i < path.size(); ++i)
        lengths.push_back(lengths.back() + std::hypot(path[i][0] - path[i - 1][0], path[i][1] - path[i - 1][1]));
    const auto at = [&](double s) {
        s = std::clamp(s, 0., lengths.back());
        size_t i = 1;
        while (i + 1 < lengths.size() && lengths[i] < s) ++i;
        const double u = lengths[i] > lengths[i - 1] ? (s - lengths[i - 1]) / (lengths[i] - lengths[i - 1]) : 0.;
        return Point{path[i - 1][0] + u * (path[i][0] - path[i - 1][0]), path[i - 1][1] + u * (path[i][1] - path[i - 1][1])};
    };
    Trace trace;
    std::uint32_t seed = 0x83a4b971u;
    const int settle = (int)std::lround(settleSeconds / tickSeconds);
    const int moving = (int)std::lround(lengths.back() / speed / tickSeconds);
    auto previous = nodeWeights(engine.motionGraphPlay());
    int previousBank = engine.motionGraphPlay().bank;
    bool havePrevious = false;
    for (int t = -settle; t < moving + second; ++t) {
        const auto p = at(t <= 0 ? 0. : t * tickSeconds * speed);
        engine.setListener(p[0], p[1], scene.listenerPos.z, scene.listenerYaw);
        each(t);
        for (int i = 0; i < hostBlock; ++i) {
            const int frame = ((t + settle) * hostBlock + i) % 240;
            const double phase = 2. * kPi * frame / 240.;
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            const float sample = tone ? (float)(.06 * std::sin(3. * phase) + .03 * std::sin(10. * phase) + .04 * std::sin(35. * phase))
                                      : .24f * ((seed >> 8) / 16777216.f - .5f);
            for (auto& row : audio.in) row[(size_t)i] = sample;
        }
        audio.tick(engine);
        for (const auto& row : audio.out)
            for (float v : row) trace.finite &= std::isfinite(v);
        const auto play = engine.motionGraphPlay();
        const auto weights = nodeWeights(play);
        if (play.bank != previousBank) havePrevious = false, ++trace.handovers; // another generation's controller
        previousBank = play.bank;
        if (havePrevious) trace.maxWeightStep = std::max(trace.maxWeightStep, weightDistance(previous, weights));
        previous = weights;
        havePrevious = true;
        if (t < 0) continue;
        trace.out.insert(trace.out.end(), audio.out[0].begin(), audio.out[0].end());
        trace.ticks.push_back({(float)p[0], (float)p[1], play.position, play.a, play.b, play.aperture, play.edge, play.direct,
                               play.active});
        if (!play.active) continue;
        ++trace.activePeriods;
        trace.directPeriods += play.direct;
        trace.nodePeriods += play.a == play.b;
        if (trace.pairs.empty() || trace.pairs.back() != play.a * 8 + play.b) trace.pairs.push_back(play.a * 8 + play.b);
        if (mark(p)) trace.rootWeightMax = std::max(trace.rootWeightMax, weights[0]);
    }
    if (tone) trace.spike = spikeOf(trace.out);
    else {
        size_t at = 0;
        trace.envelope = envelopeOf(trace.out, &at);
        if (trace.envelope <= envelopeLimit) return trace;
        // Where the largest step of the envelope is: the listener and the controller around it.
        const size_t centre = at / hostBlock;
        for (size_t i = centre >= 40 ? centre - 40 : 0; i < std::min(trace.ticks.size(), centre + 20); i += 4) {
            const auto& k = trace.ticks[i];
            double e = 0.;
            for (int j = 0; j < hostBlock; ++j) e += (double)trace.out[i * hostBlock + j] * trace.out[i * hostBlock + j];
            std::printf("graph-audio-envelope-at,tick=%zu,x=%.3f,y=%.3f,active=%d,pair=%d-%d,position=%.4f,aperture=%d,edge=%d,"
                        "direct=%d,level_dB=%.2f%s\n", i, k.x, k.y, k.active, k.a, k.b, k.position, k.aperture, k.edge,
                        k.direct, db(e / hostBlock), i / 4 == centre / 4 ? " <- step" : "");
        }
    }
    return trace;
}

template<class Each>
Trace walk(Engine& engine, const Scene& scene, const std::vector<Point>& path, double speed, bool tone, int mask,
           double settleSeconds, Each each) {
    return walk(engine, scene, path, speed, tone, mask, settleSeconds, each, [](Point) { return false; });
}

std::string pairPath(const Trace& trace) {
    std::string text;
    for (int pair : trace.pairs) {
        if (!text.empty()) text += ' ';
        text += std::to_string(pair / 8) + "-" + std::to_string(pair % 8);
    }
    return text;
}

// A walk with tone and noise, mask Tail and the full mix: continuity criteria of the report.
void walkChecks(Engine& engine, const Scene& scene, const std::string& name, const std::vector<Point>& path) {
    const auto none = [](int) {};
    const auto noise = walk(engine, scene, path, 1., false, 4, 1., none);
    const auto tone = walk(engine, scene, path, 1., true, 4, 1., none);
    const auto full = walk(engine, scene, path, 1., true, 0, 1., none);
    std::printf("graph-audio-walk,%s,periods=%d,node_periods=%d,direct_periods=%d,max_weight_step=%.5f(limit %.5f),"
                "envelope_dB=%.3f,spike_tail_dB=%.3f,spike_full_dB=%.3f,finite=%d,pairs=%s\n", name.c_str(),
                noise.activePeriods, noise.nodePeriods, noise.directPeriods, noise.maxWeightStep, weightLimit,
                noise.envelope, tone.spike, full.spike, noise.finite && tone.finite && full.finite, pairPath(noise).c_str());
    check(noise.finite && tone.finite && full.finite, "The walk through the openings stays finite (no NaN or Inf)");
    check(noise.activePeriods > 0 && noise.maxWeightStep <= weightLimit && tone.maxWeightStep <= weightLimit,
          "Node weights slew continuously along the graph (<= two slew steps per control period)");
    check(noise.envelope <= envelopeLimit, "The tail envelope has no step above 3 dB in 50 ms");
    check(tone.spike <= spikeLimit && full.spike <= spikeLimit, "Tail and full mix pass the 4-8 kHz, 5 ms spike threshold");
}

// The listener stands at a node: the graph plays that node photo, Direct+Early and Tail as static Physics.
void nodeIsPhysics(Engine& engine, const Scene& scene, const std::string& name, const Engine::MotionGraphBankInfo& info,
                   int node, bool shared) {
    const auto shot = std::find_if(info.snapshots.begin(), info.snapshots.end(),
                                   [&](const auto& s) { return s.node == node && s.key == 0; });
    check(shot != info.snapshots.end(), "The bank holds the node photo");
    if (shot == info.snapshots.end()) return;
    const Vec3 pose{shot->x, shot->y, shot->z};
    engine.setListener(pose.x, pose.y, pose.z, scene.listenerYaw);
    const bool settled = settleAt(engine, node);
    auto physicsSetup = setup(shared, false, rays);
    physicsSetup.motionTail = false;
    Engine physics(atPose(scene, pose), physicsSetup);
    drain(physics);
    double worst = 0.;
    bool finite = true;
    for (double x : {0., 1.}) {
        engine.setSceneState(x);
        physics.setSceneState(x);
        for (int mask : {3, 4}) {
            const auto a = response(engine, mask), b = response(physics, mask);
            for (size_t g = 0; g < a.size(); ++g) {
                const double ta = total(a[g]), tb = total(b[g]);
                if (ta == 0. && tb == 0.) continue;
                const double delta = db(ta / tb);
                finite &= std::isfinite(delta);
                worst = std::max(worst, std::abs(delta));
                std::printf("graph-audio-node,%s,shared=%d,node=%d,pose=%.3f/%.3f/%.3f,x=%.0f,%s,group=%zu,delta_dB=%+.5f\n",
                            name.c_str(), shared, node, pose.x, pose.y, pose.z, x, mask == 4 ? "Tail" : "Direct+Early", g, delta);
            }
        }
    }
    const auto play = engine.motionGraphPlay();
    std::printf("graph-audio-node,%s,shared=%d,node=%d,settled=%d,pair=%d-%d,max_delta_dB=%.5f\n", name.c_str(), shared,
                node, settled, play.a, play.b, worst);
    check(settled && play.a == node && play.b == node, "A listener at a node pose plays that node alone");
    check(finite && worst <= .05, "At the node the graph plays static Physics (|dB| <= 0.05, Direct+Early and Tail)");
    engine.setSceneState(1.);
}

struct GraphScene {
    const char* name;
    std::string text;
    int nodes;
    std::array<int, 2> physicsNodes;
    std::vector<Point> path;
    std::vector<std::vector<Point>> sweeps; // across the switching line of two openings (R080-F4, 8)
};

// Tail level (first channel, noise) of a listener standing at a node pose.
double nodeLevel(Engine& engine, const Scene& scene, const Engine::MotionGraphBankInfo& info, int node) {
    const auto shot = std::find_if(info.snapshots.begin(), info.snapshots.end(),
                                   [&](const auto& s) { return s.node == node && s.key == 0; });
    if (shot == info.snapshots.end()) return 0.;
    const std::vector<Point> stay{{shot->x, shot->y}, {shot->x, shot->y}};
    engine.setListener(shot->x, shot->y, scene.listenerPos.z, scene.listenerYaw);
    settleAt(engine, node);
    const auto trace = walk(engine, scene, stay, 1., false, 4, .5, [](int) {});
    double e = 0.;
    for (float v : trace.out) e += (double)v * v;
    return db(e / (double)std::max<size_t>(1, trace.out.size()));
}

// A sweep across the switching line: the route runs through the room node (two slides of <= 50 ms each), so the
// tail may step by the level difference of the nodes it passes within one 50 ms window, never more (+1 dB of
// noise), and without a click.
void sweepChecks(Engine& engine, const Scene& scene, const std::string& name, const Engine::MotionGraphBankInfo& info,
                 const std::vector<Point>& path) {
    const auto graph = buildMotionPoseGraph(scene, scene.listenerPos);
    const bool inside = graph.roomAt({path.front()[0], path.front()[1], scene.listenerPos.z}) >= 0;
    const auto none = [](int) {};
    const auto noise = walk(engine, scene, path, 1., false, 4, 1., none, [](Point) { return true; });
    const auto tone = walk(engine, scene, path, 1., true, 0, 1., none);
    std::array<bool, kMaxMotionPoses> visited{};
    for (int pair : noise.pairs) visited[(size_t)(pair / 8)] = visited[(size_t)(pair % 8)] = true;
    std::array<double, kMaxMotionPoses> level{};
    double spread = 0., low = 1e9, high = -1e9;
    std::string levels;
    for (int node = 0; node < info.nodes; ++node) {
        if (!visited[(size_t)node]) continue;
        level[(size_t)node] = nodeLevel(engine, scene, info, node);
        low = std::min(low, level[(size_t)node]);
        high = std::max(high, level[(size_t)node]);
        levels += " " + std::to_string(node) + ":" + std::to_string(level[(size_t)node]);
    }
    spread = high - low;
    std::printf("graph-audio-sweep,%s,pairs=%s,through_room=%d,node_levels_dB=%s,node_spread_dB=%.3f,envelope_dB=%.3f,"
                "spike_full_dB=%.3f,max_weight_step=%.5f,direct_periods=%d,finite=%d\n", name.c_str(), pairPath(noise).c_str(), visited[0],
                levels.c_str(), spread, noise.envelope, tone.spike, std::max(noise.maxWeightStep, tone.maxWeightStep),
                noise.directPeriods, noise.finite && tone.finite);
    check(noise.finite && tone.finite && noise.maxWeightStep <= weightLimit && tone.maxWeightStep <= weightLimit,
          "A sweep across the switching line slews the node weights (finite)");
    if (inside) check(visited[0], "The switch between the openings of one room runs through its room node");
    else check(noise.directPeriods > 0 && noise.rootWeightMax == 0. && !visited[0],
               "Outside, the leaves of two exits slide directly (switchCorrelation), never through the house");
    check(noise.envelope <= spread + 1. && tone.spike <= spikeLimit,
          "The sweep steps no more than the level spread of the nodes it passes, without a click");
}

// C1, C2a, C3, C5, C5b per-source: node = Physics and the walks through the openings.
void scenes(const std::string& only) {
    const std::vector<GraphScene> cases{
        {"C1 two halls and a corridor", aperture::corridor, 7, {{3, 5}}, {{5.8, 4.}, {16., 4.}}},
        {"C2a chain of rooms", chain(), 7, {{3, 6}}, {{2.5, 3.}, {14., 3.}}},
        {"C3 house with two exits", houseTwoExits(), 7, {{3, 5}}, {{3., 3.}, {3., -3.}, {3., 3.}, {3., 9.}, {3., 3.}},
         {{{.1, .5}, {.1, 5.5}}, {{-2., -3.}, {-2., 9.}}}},
        {"C5 door and window in one partition", doorAndWindow(), 6, {{3, 2}}, {{2.5, 3.}, {8.5, 3.}, {8.5, 1.3}, {2.5, 1.3}},
         {{{4.9, .5}, {4.9, 3.5}}}},
        {"C5b door and street window", doorAndStreetWindow(), 7, {{3, 6}}, {{2.5, 3.}, {-3., 3.}, {2.5, 3.}, {8.5, 3.}}}};
    for (const auto& c : cases) {
        if (!only.empty() && std::strncmp(c.name, only.c_str(), only.size()) != 0) continue;
        const auto scene = parsed(c.text, c.name);
        const auto start = Clock::now();
        Engine engine(scene, setup(false, true, rays));
        const auto info = drainGraph(engine);
        const bool active = waitActive(engine);
        std::printf("graph-audio-scene,%s,built=%d,nodes=%d,active=%d,build_s=%.1f\n", c.name, info.built, info.nodes,
                    active, std::chrono::duration<double>(Clock::now() - start).count());
        check(info.built && info.nodes == c.nodes && active, "The graph bank is built and the controller renders it");
        if (!active) continue;
        engine.setSceneState(1.);
        for (int node : c.physicsNodes) nodeIsPhysics(engine, scene, c.name, info, node, false);
        walkChecks(engine, scene, c.name, c.path);
        {
            // Reference: the same walk with the switch off (node 0 and the keys only), full mix with the tone.
            Engine off(scene, setup(false, false, rays));
            drainMotion(off);
            off.setSceneState(1.);
            const auto reference = walk(off, scene, c.path, 1., true, 0, 1., [](int) {});
            std::printf("graph-audio-walk-off,%s,spike_full_dB=%.3f,finite=%d\n", c.name, reference.spike, reference.finite);
        }
        for (const auto& sweep : c.sweeps) sweepChecks(engine, scene, c.name, info, sweep);
        if (std::strcmp(c.name, "C5 door and window in one partition") == 0) {
            // Hysteresis on the partition between the window and the door (R080-F4, 8: a jump of 1.6).
            const auto graph = buildMotionPoseGraph(scene, scene.listenerPos);
            const double x = 4.9, z = scene.listenerPos.z;
            // The first change of the located opening along the partition, then bisected to the line.
            double lo = .2, hi = -1.;
            const int below = graph.locate({x, lo, z}).aperture;
            for (double y = .2; y <= 5.8 && hi < 0.; y += .01)
                if (graph.locate({x, y, z}).aperture != below) hi = y;
                else lo = y;
            check(hi > 0., "locate() changes the opening along the partition");
            if (hi < 0.) continue;
            for (int i = 0; i < 60; ++i) {
                const double mid = .5 * (lo + hi);
                (graph.locate({x, mid, z}).aperture == below ? lo : hi) = mid;
            }
            Audio audio(engine, hostBlock);
            engine.setListener(x, lo, z, scene.listenerYaw);
            audio.tick(engine, second);
            const auto before = engine.motionGraphPlay().switches;
            int flips = 0, last = graph.locate({x, lo, z}).aperture;
            bool finite = true;
            for (int t = 0; t < 2 * second; ++t) {
                const double y = (t & 1) ? lo + .0005 : lo - .0005;
                engine.setListener(x, y, z, scene.listenerYaw);
                const int now = graph.locate({x, y, z}).aperture;
                flips += now != last;
                last = now;
                audio.tick(engine);
                for (const auto& row : audio.out)
                    for (float v : row) finite &= std::isfinite(v);
            }
            const auto switches = engine.motionGraphPlay().switches - before;
            std::printf("graph-audio-hysteresis,%s,line_y=%.6f,locate_flips=%d,controller_switches=%llu\n", c.name, lo,
                        flips, (unsigned long long)switches);
            check(flips > 100 && switches <= 1 && finite,
                  "A listener jittering on the switching line keeps the committed opening (hysteresis 0.05)");
        }
        if (std::strcmp(c.name, "C2a chain of rooms") == 0) {
            // Leaving Motion with the graph in room C returns through the graph to node 0 before the set is released.
            Audio audio(engine, hostBlock);
            engine.setListener(14., 3., scene.listenerPos.z, scene.listenerYaw);
            settleAt(engine, 6);
            engine.setMotionTail(false);
            int lastA = -1, lastB = -1, ticks = 0;
            bool finite = true;
            for (; ticks < 4 * second; ++ticks) {
                const auto play = engine.motionGraphPlay();
                if (play.active) lastA = play.a, lastB = play.b;
                else if (lastA >= 0) break;
                audio.tick(engine);
                for (const auto& row : audio.out)
                    for (float v : row) finite &= std::isfinite(v);
            }
            std::printf("graph-audio-leave,%s,last_pair=%d-%d,ticks=%d\n", c.name, lastA, lastB, ticks);
            check(lastA == 0 && lastB == 0 && finite, "Leaving Motion returns the graph to node 0 before the set is released");
            engine.setMotionTail(true);
        }
    }
}

// Shared C2a: the bank appears while the set plays; its lanes fill first, then the graph slides from node 0.
void bankAppears() {
    const auto scene = parsed(chain(), "C2a");
    Engine engine(scene, setup(true, true, rays));
    drainMotion(engine);
    engine.setSceneState(1.);
    const auto before = engine.motionGraphPlay();
    check(!before.live && !before.latched && !before.active, "The base set plays before its bank");
    // The listener stands in room B; the worker builds the bank between ticks.
    uint64_t latchedAt = 0, activeAt = 0, warmUntil = 0;
    int firstA = -1, firstB = -1;
    float firstPosition = -1.f;
    uint64_t ticks = 0;
    const auto each = [&](int t) {
        if (t % 40 == 0 && !engine.motionGraphPlay().live) engine.runWorkerStep();
        const auto play = engine.motionGraphPlay();
        if (play.latched && !latchedAt) latchedAt = ticks, warmUntil = play.warmUntil;
        if (play.active && !activeAt) {
            activeAt = ticks;
            firstA = play.a, firstB = play.b, firstPosition = play.position;
        }
        ++ticks;
    };
    const std::vector<Point> stay{{7.5, 3.}, {7.5, 3.}};
    auto trace = walk(engine, scene, stay, 1., false, 4, 1., [&](int t) { if (t >= 0) each(t); });
    for (int round = 0; round < 40 && !engine.motionGraphPlay().active; ++round) {
        const auto more = walk(engine, scene, stay, 1., false, 4, 0., [&](int t) { each(t); });
        trace.out.insert(trace.out.end(), more.out.begin(), more.out.end());
        trace.finite &= more.finite;
        trace.maxWeightStep = std::max(trace.maxWeightStep, more.maxWeightStep);
    }
    // Then on to room C and back.
    const auto on = walk(engine, scene, {{7.5, 3.}, {14., 3.}, {7.5, 3.}}, 1., false, 4, 0., [&](int t) { each(t); });
    trace.out.insert(trace.out.end(), on.out.begin(), on.out.end());
    trace.finite &= on.finite;
    trace.maxWeightStep = std::max(trace.maxWeightStep, on.maxWeightStep);
    const double envelope = envelopeOf(trace.out);
    const auto info = engine.motionGraphBankInfo();
    std::printf("graph-audio-appear,shared=1,built=%d,latched_tick=%llu,active_tick=%llu,warm_s=%.3f,first_pair=%d-%d,"
                "first_position=%.4f,max_weight_step=%.5f,envelope_dB=%.3f,finite=%d\n", info.built,
                (unsigned long long)latchedAt, (unsigned long long)activeAt,
                (double)(activeAt - latchedAt) * tickSeconds, firstA, firstB, firstPosition, trace.maxWeightStep, envelope,
                trace.finite);
    check(info.built && latchedAt > 0 && activeAt > latchedAt, "The bank joins the playing set and renders later");
    check((double)(activeAt - latchedAt) * tickSeconds >= (double)info.snapshots.front().length - .05,
          "Shared lanes of a joining bank fill for the length of its photos before the graph renders");
    check(firstA == 0 && firstPosition <= (float)periodStep + 1e-6f, "The graph starts from node 0 (as the set played)");
    check(trace.finite && trace.maxWeightStep <= weightLimit && envelope <= envelopeLimit,
          "The bank appears without a step: weights slew, the envelope stays within 3 dB per 50 ms");
    (void)warmUntil;
}

// Per-source C2a: the scene is edited while the listener walks; the next generation's bank appears later.
void editWhileWalking() {
    const auto scene = parsed(chain(), "C2a");
    Engine engine(scene, setup(false, true, rays));
    drainGraph(engine);
    waitActive(engine);
    engine.setSceneState(1.);
    auto edited = scene;
    for (auto& material : edited.mats)
        if (material.name == "Live_wall")
            for (auto& alpha : material.alpha) alpha = std::min(.95, alpha * 1.5);
    bool editedOnce = false, accepted = true;
    const Scene* next = &edited;
    int handovers = 0;
    const uint64_t startedBefore = engine.motionStats().transitionsStarted;
    const auto each = [&](int t) {
        if (!editedOnce && t == 2 * second) {
            accepted &= engine.setScene(*next);
            editedOnce = true;
        }
        if (editedOnce && t % 25 == 0) engine.runWorkerStep();
    };
    const std::vector<Point> path{{2.5, 3.}, {14., 3.}, {2.5, 3.}, {14., 3.}, {7.5, 3.}};
    const Trace trace = walk(engine, scene, path, 1., false, 4, 0., each);
    // The same walk with a tone, edited back: the handover and the new bank once more.
    editedOnce = false;
    next = &scene;
    const Trace tone = walk(engine, scene, path, 1., true, 4, 0., each);
    for (int i = 0; i < 40 && !engine.motionGraphPlay().active; ++i) {
        engine.runWorkerStep();
        Audio audio(engine, hostBlock);
        audio.tick(engine, 16);
    }
    handovers = (int)(engine.motionStats().transitionsStarted - startedBefore);
    const auto play = engine.motionGraphPlay();
    std::printf("graph-audio-edit,accepted=%d,handovers=%d,active=%d,nodes=%d,max_weight_step=%.5f,envelope_dB=%.3f,"
                "spike_dB=%.3f,finite=%d,pairs=%s\n", accepted, handovers, play.active, play.nodes,
                std::max(trace.maxWeightStep, tone.maxWeightStep), trace.envelope, tone.spike,
                trace.finite && tone.finite, pairPath(trace).c_str());
    check(accepted && handovers >= 2 && trace.handovers + tone.handovers >= 2 && play.active && play.nodes == 7,
          "Edits while walking hand over and rebuild the graph");
    check(trace.finite && tone.finite && trace.maxWeightStep <= weightLimit && tone.maxWeightStep <= weightLimit,
          "Walking through edits keeps the node weights of every generation continuous and finite");
    check(tone.spike <= spikeLimit, "No click through the edits (4-8 kHz, 5 ms)");
    // The envelope across a handover is reported, not bounded: the incoming generation has no bank yet (R080-F5
    // builds it after the base set plays), so it starts at node 0 and slides back once its bank is live.
    std::printf("graph-audio-edit-envelope,handover_to_node0_dB=%.3f (reported; see the report, 4.4)\n", trace.envelope);
}

// A real worker thread; the engine is destroyed while the graph renders, and in the middle of a handover.
void destroyLive() {
    const auto scene = parsed(chain(), "C2a");
    size_t baseline = 0;
    for (int cycle = 0; cycle < 3; ++cycle) {
        const size_t before = testLiveHeapBytes.load();
        double waited = 0.;
        bool active = false;
        {
            auto cfg = setup(cycle == 2, true, rays);
            cfg.manualWorker = false;
            cfg.tailThread = true;
            Engine engine(scene, cfg);
            Audio audio(engine, hostBlock);
            engine.setSceneState(1.);
            const auto start = Clock::now();
            const double limit = cycle == 0 ? 2. : 90.;
            bool edited = false;
            for (int t = 0; (waited = std::chrono::duration<double>(Clock::now() - start).count()) < limit; ++t) {
                const double s = std::fmod(t * tickSeconds, 23.);
                const double x = 2.5 + (s < 11.5 ? s : 23. - s);
                engine.setListener(x, 3., scene.listenerPos.z, scene.listenerYaw);
                audio.tick(engine, 4);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                active = engine.motionGraphPlay().active;
                if (cycle == 1 && active) break; // destroyed while the graph renders
                if (cycle == 2 && active && !edited) {
                    auto changed = scene;
                    for (auto& material : changed.mats)
                        if (material.name == "Live_wall")
                            for (auto& alpha : material.alpha) alpha = std::min(.95, alpha * 1.5);
                    engine.setScene(changed);
                    edited = true;
                }
                if (cycle == 2 && edited && engine.motionStats().transitionsStarted > engine.motionStats().transitionsDone)
                    break; // destroyed in the middle of the handover, the old bank still held
            }
        }
        const size_t after = testLiveHeapBytes.load();
        if (cycle == 0) baseline = after;
        std::printf("graph-audio-destroy,cycle=%d,waited_s=%.2f,active=%d,heap_before_MB=%.3f,heap_after_MB=%.3f\n", cycle,
                    waited, active, graphbank::mib(before), graphbank::mib(after));
        if (cycle > 0)
            check(active && after <= baseline + 2u * 1024u * 1024u,
                  cycle == 1 ? "Destroying the engine while the graph renders leaves no memory behind"
                             : "Destroying the engine during a handover from a live graph leaves no memory behind");
    }
}

// One opening with the switch on: the anchors path of today, sample for sample (exterior house, both stems).
void oneOpeningBitExact() {
    std::istringstream input(verb::test::motionHouse);
    const auto house = parseScene(input, "One room and exterior test");
    for (bool shared : {false, true}) {
        std::array<uint64_t, 2> hashes{};
        for (bool graph : {false, true}) {
            Engine engine(house, setup(shared, graph, 4000));
            drainMotion(engine);
            Audio audio(engine, hostBlock);
            std::vector<float> out;
            std::uint32_t seed = 0x1234567u;
            for (int t = 0; t < 6 * second; ++t) {
                const double s = t * tickSeconds;
                engine.setListener(3., 3. + 6. * std::sin(.4 * s), house.listenerPos.z, house.listenerYaw);
                engine.setSceneState(.5 + .5 * std::sin(1.3 * s));
                for (auto& row : audio.in)
                    for (auto& v : row) {
                        seed = 1664525u * seed + 1013904223u;
                        v = .2f * ((float)(seed >> 8) / 16777216.f - .5f);
                    }
                audio.tick(engine);
                for (const auto& row : audio.out) out.insert(out.end(), row.begin(), row.end());
            }
            hashes[graph] = impulseHash(out);
            const auto play = engine.motionGraphPlay();
            check(!play.latched, "One opening: no graph bank");
        }
        std::printf("graph-audio-one-opening,shared=%d,off=%016llx,on=%016llx\n", shared, (unsigned long long)hashes[0],
                    (unsigned long long)hashes[1]);
        check(hashes[0] == hashes[1], "One opening with the switch on renders bit for bit as with it off");
    }
}

// only: a scene name prefix (C1, C2a, C3, C5, C5b) runs only that scene's checks (diagnostics, not the ctest).
void run(const std::string& only) {
    const auto start = Clock::now();
    if (!only.empty()) {
        scenes(only);
        return;
    }
    oneOpeningBitExact();
    scenes(only);
    bankAppears();
    editWhileWalking();
    destroyLive();
    std::printf("graph-audio,seconds=%.1f\n", std::chrono::duration<double>(Clock::now() - start).count());
}

} // namespace graphaudio
