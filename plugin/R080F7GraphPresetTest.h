#pragma once

// R080-F7: scenes with two openings (the B-lite pose graph) through VerbProcessor. The graph bank is switched on only
// by test access (R080F7Access: EngineConfig::motionGraphBank), never by a parameter, a preset field or the UI.
// For C1 (two halls and a corridor), C2a (chain of three rooms) and C3 (house with two exits): the graph bank
// builds in the plugin, an impulse into the first and the last group is finite and not silent at x = 0 and 1,
// the .verbroom round trip with Keep I/O off reloads the same tail, Keep I/O on keeps the local routing and plays
// the same tail, the same tail as static Physics within the graph thresholds (reported against the bank off),
// and processBlock allocates nothing.

#include "../src/motion_aperture_fixture.hpp"
#include "../src/motion_house_fixture.hpp"

struct R080F7Access {
    static void graph(VerbProcessor& p, bool on) { p.motionGraphBankForTest.store(on); }
};

namespace r080f7test {

constexpr int frames = 128;
constexpr int rate = 48000;

static std::string edited(std::string text, std::initializer_list<std::pair<const char*, const char*>> edits) {
    for (const auto& [from, to] : edits) {
        const auto at = text.find(from);
        const bool once = at != std::string::npos && text.find(from, at + 1) == std::string::npos;
        check(once, "F7 fixture edit applies exactly once");
        if (once) text.replace(at, std::strlen(from), to);
    }
    return text;
}

// C2a of R080-F1 (motion_aperture_test.inc chain()): rooms A-B-C in a row, both doors in one group.
static std::string chain() {
    namespace aperture = verb::test::aperture;
    return edited(aperture::studio, {
        {"seed 101\n", "seed 105\n"},
        {"wall 5 0 12 0 Live_wall\nwall 12 0 12 6 Live_wall\nwall 12 6 5 6 Live_wall\n",
         "wall 5 0 10 0 Live_wall\nwall 10 0 18 0 Hall_wall\nwall 18 0 18 6 Hall_wall\n"
         "wall 18 6 10 6 Hall_wall\nwall 10 6 5 6 Live_wall\n"},
        {"wall 5 2.3 5 3.7 Wooden_door 0 2.2\n",
         "wall 5 2.3 5 3.7 Wooden_door 0 2.2\nwall 10 0 10 2.3 Studio_partition\n"
         "wall 10 3.7 10 6 Studio_partition\nwall 10 2.3 10 3.7 Studio_partition 2.2 3.2\n"
         "wall 10 2.3 10 3.7 Wooden_door 0 2.2\n"},
        {"source Live_Src 8.5 3.0 1.5 180 0 0 0\n", "source Hall_Src 14.0 3.0 1.5 180 0 0 0\n"},
        {"#@verbroom-editor-v1 wall 9 \"Studio Door\" \"Studio_Door\" 0 0\n",
         "#@verbroom-editor-v1 wall 11 \"Door A-B\" \"Chain_Doors\" 0 0\n"
         "#@verbroom-editor-v1 wall 15 \"Door B-C\" \"Chain_Doors\" 0 0\n"},
        {"stateSet 1 1 group \"Studio_Door\"", "stateSet 1 1 group \"Chain_Doors\""}});
}

// C3 of R080-F1 (motion_pose_graph_test.inc houseTwoExits()): one room, a back and a front door in one group.
static std::string houseTwoExits() {
    return edited(verb::test::motionHouse, {
        {"wall 0 0 6 0 shell\n", "wall 0 0 2 0 shell\nwall 2 0 4 0 leaf\nwall 4 0 6 0 shell\n"},
        {"#@verbroom-editor-v1 wall 3 \"\" \"Door\" 0 0\n#@verbroom-editor-v1 wall 5 \"\" \"Side\" 0 0\n",
         "#@verbroom-editor-v1 wall 1 \"Back door\" \"Doors\" 0 0\n#@verbroom-editor-v1 wall 5 \"Front door\" \"Doors\" 0 0\n"},
        {"stateAxis 1 \"Door\"", "stateAxis 1 \"Doors\""},
        {"stateSet 1 1 group \"Door\" open", "stateSet 1 1 group \"Doors\" open"}});
}

// A second source in the root room, so the first and the last group are different sources.
static std::string withLocalSource(const std::string& text, const char* name, verb::Vec3 pos) {
    std::istringstream input(text);
    auto scene = verb::parseScene(input, name);
    auto local = scene.sources.front();
    local.name = "Local";
    local.pos = pos;
    local.azimuthDeg = 0.;
    scene.sources.insert(scene.sources.begin(), local);
    return verb::serializeScene(scene, 17);
}

struct Case {
    const char* name;
    std::string text;
    int nodes;
    double farX, farY; // a listener position away from the root room and off every node pose
};

static void prepare(VerbProcessor& p, int inputs, bool graph) {
    R080F7Access::graph(p, graph);
    p.setTailSettings({8000, false});
    p.setPlayConfigDetails(inputs, 2, rate, frames);
    p.prepareToPlay(rate, frames);
    p.setKeepRoutingEnabled(false);
}

// Ready with both keys; with the graph: the bank of `nodes` photos per key is built (the status counts its nodes).
static bool graphReady(VerbProcessor& p, int inputs, int nodes, double seconds = 240.) {
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.;
    juce::AudioBuffer<float> audio(inputs, frames);
    juce::MidiBuffer midi;
    while (juce::Time::getMillisecondCounterHiRes() < deadline) {
        audio.clear();
        stage2Process(p, audio, midi);
        const auto s = p.sceneStateTailStatus();
        // Without the bank (nodes == 1) a scene with two openings is Unavailable (motion-door-topology-single-anchor)
        // while its keys play at the listener, as in 0.8.0.
        const bool phase = s.phase == verb::StateTailPhase::Ready ||
            (nodes == 1 && s.phase == verb::StateTailPhase::Unavailable && s.reasonCode &&
             std::strcmp(s.reasonCode, "motion-door-topology-single-anchor") == 0);
        if (phase && s.motionAnchorCount == nodes && s.keyCount == 2 && s.keys[0].ready && s.keys[1].ready) {
            std::printf("F7 ready nodes=%d after %.1f s (wall, 8000 rays) extra_MB=%.1f anchor_MB=%.1f reason=%s\n", nodes,
                        seconds - (deadline - juce::Time::getMillisecondCounterHiRes()) / 1000., s.extraMemoryMB,
                        s.motionAnchorMemoryMB, s.reasonCode ? s.reasonCode : "");
            return true;
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
    }
    const auto s = p.sceneStateTailStatus();
    std::printf("F7 wait timed out phase=%d reason=%s anchors=%d (want %d)\n", (int)s.phase, s.reasonCode,
                s.motionAnchorCount, nodes);
    return false;
}

// Physics (Motion off): Ready after the listener moved (the static tail is traced at the listener).
// The status may still read Ready from the previous position while the worker has not run yet (seen on a loaded CI
// runner), so the tail must also be current: the audio blocks register the move as a jump until it is rebuilt.
static bool physicsReady(VerbProcessor& p, int inputs, double seconds = 240.) {
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.;
    juce::AudioBuffer<float> audio(inputs, frames);
    juce::MidiBuffer midi;
    int stable = 0;
    while (juce::Time::getMillisecondCounterHiRes() < deadline) {
        audio.clear();
        stage2Process(p, audio, midi);
        const auto s = p.sceneStateTailStatus();
        stable = p.isTailCurrent() && p.getLoadState() == 2 && s.phase == verb::StateTailPhase::Ready && s.keys[0].ready && s.keys[1].ready
            ? stable + 1 : 0;
        if (stable > 400) return true;
        juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
    }
    return false;
}

static void configureInputs(VerbProcessor& p, int first) {
    auto sources = p.getSources();
    for (size_t i = 0; i < sources.size(); ++i) {
        auto& cfg = sources[i];
        cfg.format = 0;
        cfg.channels = 1;
        cfg.firstIn = first + (int)i;
        cfg.sum = false;
    }
    p.setSources(sources);
}

// An impulse into one input after 8.53 s of silence (the graph slews to the listener and the tail of the previous
// impulse, up to 7.1 s in C1, has died away), then 2.4 s of Tail.
static std::vector<float> impulse(VerbProcessor& p, int inputs, int input, float x) {
    p.sceneStateParameter(0)->setValue(x);
    juce::AudioBuffer<float> audio(inputs, frames);
    juce::MidiBuffer midi;
    for (int b = 0; b < 3200; ++b) {
        audio.clear();
        stage2Process(p, audio, midi);
    }
    std::vector<float> out;
    out.reserve(900u * frames * 2);
    for (int b = 0; b < 900; ++b) {
        audio.clear();
        if (b == 0) audio.setSample(input, 0, 1.f);
        stage2Process(p, audio, midi);
        for (int r = 0; r < 2; ++r) out.insert(out.end(), audio.getReadPointer(r), audio.getReadPointer(r) + frames);
    }
    return out;
}

static bool finite(const std::vector<float>& x) {
    for (float v : x)
        if (!std::isfinite(v)) return false;
    return true;
}

static double relative(const std::vector<float>& a, const std::vector<float>& b) {
    double residual = 0.;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) residual += (double)(a[i] - b[i]) * (a[i] - b[i]);
    return std::sqrt(residual / std::max(1.e-30, r070c2test::energy(a)));
}

static double ratioDb(double a, double b) { return 10. * std::log10(std::max(1.e-30, a) / std::max(1.e-30, b)); }

static void moveListener(VerbProcessor& p, double x, double y) {
    setP(p, "lx", x);
    setP(p, "ly", y);
}

static void runCase(const Case& c) {
    std::printf("F7 %s\n", c.name);
    constexpr int inputs = 2;
    VerbProcessor original;
    prepare(original, inputs, true);
    original.setMotionTailEnabled(true);
    original.loadSceneText(c.text, c.name, true);
    const bool loaded = waitReady(original, 90.) && original.getSources().size() == 2;
    check(loaded, "F7 graph scene loads with two sources");
    if (!loaded) return;
    configureInputs(original, 0);
    r070d5test::tailOnly(original);
    const bool built = waitReady(original, 90.) && graphReady(original, inputs, c.nodes);
    check(built, "F7 the plugin builds the graph bank (status counts its nodes, both keys ready)");
    if (!built) return;
    const auto engine = E9bAccess::engine(original);
    const auto preset = original.getRoomPresetText(); // saved with the listener at its authored position

    // Impulses into the first and the last group, in the root room and away from it, x = 0 and 1.
    std::array<std::array<std::vector<float>, 2>, 2> far{}; // [input][x]
    for (int at = 0; at < 2; ++at) {
        if (at) moveListener(original, c.farX, c.farY);
        for (int input = 0; input < inputs; ++input)
            for (int k = 0; k < 2; ++k) {
                auto ir = impulse(original, inputs, input, (float)k);
                const double e = r070c2test::energy(ir);
                std::printf("F7 %s listener=%s input=%d x=%d tail_energy=%.9g finite=%d\n", c.name, at ? "far" : "home",
                            input + 1, k, e, finite(ir));
                check(finite(ir) && e > 1.e-8, "F7 impulse into the first and the last group is finite and not silent");
                if (at) far[(size_t)input][(size_t)k] = std::move(ir);
            }
    }
    const auto play = engine ? engine->motionGraphPlay() : verb::Engine::MotionGraphPlay{};
    std::printf("F7 %s far graph live=%d active=%d pair=%d-%d position=%.4f nodes=%d same_engine=%d\n", c.name, play.live,
                play.active, play.a, play.b, play.position, play.nodes, E9bAccess::engine(original) == engine);
    check(engine && E9bAccess::engine(original) == engine && play.active && play.nodes == c.nodes,
          "F7 moving the listener keeps the engine and the graph renders");

    // Keep I/O off: a fresh processor reloads the same tail.
    VerbProcessor restored;
    prepare(restored, inputs, true);
    juce::String error;
    const bool reopened = restored.loadRoomPresetText(preset, error) && waitReady(restored, 90.) &&
        graphReady(restored, inputs, c.nodes);
    const auto routes = restored.getSources();
    check(reopened && restored.motionTailEnabled() && restored.getDisplayScene().stateAxes == original.getDisplayScene().stateAxes &&
          routes.size() == 2 && routes[0].firstIn == 0 && routes[1].firstIn == 1,
          "F7 Keep I/O off: the .verbroom reloads states, Motion, routing and the graph bank");
    if (!reopened) return;
    moveListener(restored, c.farX, c.farY);
    for (int input = 0; input < inputs; ++input)
        for (int k = 0; k < 2; ++k) {
            const auto b = impulse(restored, inputs, input, (float)k);
            const double rel = relative(far[(size_t)input][(size_t)k], b);
            std::printf("F7 %s reload input=%d x=%d residual/energy=%.6g\n", c.name, input + 1, k, rel * rel);
            check(finite(b) && rel < 1.e-3, "F7 reload renders the same graph tail for each group and key");
        }

    // Keep I/O on: local routing (inputs 3 and 4), the room and the graph from the preset.
    constexpr int keepInputs = 4;
    VerbProcessor keep;
    prepare(keep, keepInputs, true);
    const bool localReady = waitReady(keep, 60.);
    auto local = routes;
    local[0].name = "Kept local";
    local[0].firstIn = 2;
    local[1].firstIn = 3;
    keep.setSources(local);
    keep.setKeepRoutingEnabled(true);
    error.clear();
    const bool kept = localReady && keep.loadRoomPresetText(preset, error) && waitReady(keep, 90.) &&
        graphReady(keep, keepInputs, c.nodes);
    const auto keptRoutes = keep.getSources();
    check(kept && keptRoutes.size() == 2 && keptRoutes[0].name == "Kept local" && keptRoutes[0].firstIn == 2 &&
          keptRoutes[1].firstIn == 3 && keep.getDisplayScene().stateAxes == original.getDisplayScene().stateAxes,
          "F7 Keep I/O on: local routing stays, the room, its states and the graph bank load");
    if (kept) {
        r070d5test::tailOnly(keep);
        moveListener(keep, c.farX, c.farY);
        for (int input = 0; input < inputs; ++input) {
            const auto b = impulse(keep, keepInputs, input + 2, 1.f);
            const double rel = relative(far[(size_t)input][1], b);
            std::printf("F7 %s keep-io input=%d x=1 residual/energy=%.6g\n", c.name, input + 3, rel * rel);
            check(finite(b) && rel < 1.e-3, "F7 Keep I/O on renders the same graph tail through the local inputs");
        }
    }

    // The same far position with the bank off (0.8.0) and in Physics (Motion off): the graph against both.
    VerbProcessor off, physics;
    prepare(off, inputs, false);
    prepare(physics, inputs, false);
    const bool offReady = off.loadRoomPresetText(preset, error) && waitReady(off, 90.) && graphReady(off, inputs, 1);
    physics.loadRoomPresetText(preset, error);
    physics.setMotionTailEnabled(false);
    const bool physicsLoaded = waitReady(physics, 90.);
    if (offReady) {
        r070d5test::tailOnly(off);
        moveListener(off, c.farX, c.farY);
    }
    if (physicsLoaded) {
        r070d5test::tailOnly(physics);
        moveListener(physics, c.farX, c.farY);
    }
    const bool physicsAt = physicsLoaded && waitReady(physics, 90.) && physicsReady(physics, inputs);
    check(offReady && physicsAt, "F7 the bank-off and the Physics references load");
    if (!offReady || !physicsAt) return;
    for (int input = 0; input < inputs; ++input)
        for (int k = 0; k < 2; ++k) {
            const double g = r070c2test::energy(far[(size_t)input][(size_t)k]);
            const double o = r070c2test::energy(impulse(off, inputs, input, (float)k));
            const double p = r070c2test::energy(impulse(physics, inputs, input, (float)k));
            std::printf("F7 %s vs-physics input=%d x=%d graph_dTail=%+.3f off_dTail=%+.3f\n", c.name, input + 1, k,
                        ratioDb(g, p), ratioDb(o, p));
            // Within 4 dB, or at least no farther from Physics than 0.8.0: outside the C3 house the tail of the inside
            // source with the doors closed is a known miss of the node interpolation (REPORT.uk.md, section 2.4).
            check(std::abs(ratioDb(g, p)) <= std::max(4., std::abs(ratioDb(o, p))),
                  "F7 the plugin graph tail is within 4 dB of Physics or nearer to it than the bank-off tail");
        }
}

static int run() {
#ifdef _WIN32
    const verb::bake_diag::ScopedDenormalMode pluginFpMode(1);
#endif
    const auto allocations = stage2AudioAllocations;
    const int before = fails;
    const std::vector<Case> cases{
        {"C1 two halls and a corridor", withLocalSource(verb::test::aperture::corridor, "C1", {2.5, 2., 1.5}), 7, 16., 6.},
        {"C2a chain of rooms", withLocalSource(chain(), "C2a", {1.5, 4.8, 1.5}), 7, 12.8, 4.2},
        {"C3 house with two exits", houseTwoExits(), 7, 2.2, 8.4}};
    const char* only = std::getenv("VERB_F7_CASE");
    for (const auto& c : cases)
        if (!only || std::strncmp(c.name, only, std::strlen(only)) == 0) runCase(c);
    std::printf("F7 native processBlock allocations=%zu\n", stage2AudioAllocations - allocations);
    check(stage2AudioAllocations == allocations, "F7 graph scenes allocate nothing in processBlock");
    return fails != before;
}

} // namespace r080f7test
