// R080-F7: quick accuracy regression of the Motion pose graph against static Physics (the R080-F1 5.4 method on a
// few points; the full grid and its tables are out/R080/F7/probe). With EngineConfig::motionGraphBank a listener
// away from the root room hears the graph within the thresholds of the walk tests (|dDE| <= 2 dB, |dTail| <= 4 dB,
// shape <= 4 dB) at x = 0 and 1; the same points with the switch off (0.8.0: node 0 and the keys) are reported.
//
//   --graph-accuracy   the ctest r080_f7_graph_accuracy (C2a per-source, 4000 rays: room B on the edge, room B
//                      a quarter of the way to the second door, room C off every node pose)

namespace graphaccuracy {

using graphbank::atPose;
using graphbank::drainGraph;
using graphbank::setup;

constexpr int rays = 4000; // the node photos and Physics use the same rays (as r080_f6_graph_audio)

// motion_multiroom_test comparePoses: RMS of the window-share error over the windows above 4 % of the energy.
double shape(const Windows& actual, const Windows& expected) {
    const double a = total(actual), b = total(expected);
    double s = 0.;
    for (size_t w = 0; w < actual.size(); ++w) {
        const double share = expected[w] / b;
        if (share <= .04) continue;
        const double error = db((actual[w] / a) / share);
        s += share * error * error;
    }
    return std::sqrt(s);
}

void run() {
    const auto start = Clock::now();
    const auto scene = parsed(chain(), "C2a");
    Engine graph(scene, setup(false, true, rays));
    const auto info = drainGraph(graph);
    const bool active = graphaudio::waitActive(graph);
    check(info.built && info.nodes == 7 && active, "C2a: the graph bank is built and renders");
    if (!active) return;
    Engine off(scene, setup(false, false, rays));
    drainMotion(off);
    struct Point { const char* name; double x, y; };
    const Point points[] = {{"room B, ap0 +1.5w", 7.1, 3.}, {"room B, quarter to the second door", 8.75, 3.},
                            {"room C, off the nodes", 12.8, 4.2}};
    double offWorst = 0.;
    for (const auto& p : points) {
        const Vec3 at{p.x, p.y, scene.listenerPos.z};
        graph.setListener(at.x, at.y, at.z, scene.listenerYaw);
        off.setListener(at.x, at.y, at.z, scene.listenerYaw);
        auto physicsSetup = setup(false, false, rays);
        physicsSetup.motionTail = false;
        Engine physics(atPose(scene, at), physicsSetup);
        drain(physics, 40);
        for (double x : {0., 1.}) {
            graph.setSceneState(x);
            off.setSceneState(x);
            physics.setSceneState(x);
            bool within = true;
            for (int mask : {3, 4}) {
                const auto expected = response(physics, mask)[0];
                const auto a = response(graph, mask)[0];
                const auto o = response(off, mask)[0];
                const double level = db(total(a) / total(expected)), offLevel = db(total(o) / total(expected));
                const double form = mask == 4 ? shape(a, expected) : 0.;
                std::printf("graph-accuracy,%s,listener=%.2f/%.2f,x=%.0f,%s,graph_dB=%+.3f,shape_dB=%.3f,off_dB=%+.3f\n",
                            p.name, p.x, p.y, x, mask == 4 ? "Tail" : "Direct+Early", level, form, offLevel);
                within &= std::isfinite(level) && std::abs(level) <= (mask == 3 ? 2. : 4.) && form <= 4.;
                if (mask == 4) offWorst = std::max(offWorst, std::abs(offLevel));
            }
            check(within, "Away from the root room the graph matches static Physics (|dDE| <= 2, |dTail| <= 4, shape <= 4 dB)");
        }
    }
    std::printf("graph-accuracy,switch_off_worst_tail_dB=%.3f,seconds=%.1f\n", offWorst,
                std::chrono::duration<double>(Clock::now() - start).count());
    check(offWorst > 10., "The same points without the graph (0.8.0) miss Physics by more than 10 dB (the case the graph fixes)");
    graph.setSceneState(1.);
}

} // namespace graphaccuracy
