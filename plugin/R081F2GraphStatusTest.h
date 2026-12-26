#pragma once

// R081-F2: the Scene States status must not read Ready while the Motion pose graph is still being built. In 0.8.1
// the graph bank is on by default (EngineConfig::motionGraphBank); the engine reports Ready as soon as node 0 (the
// root room, the base set) plays, and builds the other nodes afterwards, one per worker step. Until the bank is
// complete the room plays node 0, as 0.8.0. The engine phase stays as it was (the offline render, Freeze, the
// saved state and the IR export depend on it); the web status shows Preparing with reasonCode
// "motion-graph-building" and the progress. A graph that will not be built (here: the bank off, so a scene with
// two openings falls back to one anchor) keeps its own status and reason code, never "building".
//
// Uses only the bridge snapshot (JSON) and the engine status fields that existed before the fix, so the same test
// compiles against the processor before the fix and fails there.
// Needs R080F7GraphPresetTest.h (fixtures, prepare, graphReady).

#include "EditorBridge.h"

namespace r081f2test {

constexpr int inputs = 2;

static juce::var sceneStatesJson(verbweb::EditorBridge& bridge) {
    const auto envelope = bridge.snapshot();
    return envelope.getProperty("payload", {}).getProperty("load", {}).getProperty("sceneStates", {});
}

struct Sample {
    bool valid = false;
    verb::StateTailPhase phase = verb::StateTailPhase::Unavailable;
    int anchors = 0;
    juce::var json;
};

// The engine status before and after the snapshot must agree, else the snapshot may straddle a change.
static Sample sample(VerbProcessor& p, verbweb::EditorBridge& bridge) {
    const auto before = p.sceneStateTailStatus();
    auto json = sceneStatesJson(bridge);
    const auto after = p.sceneStateTailStatus();
    Sample s;
    s.valid = before.phase == after.phase && before.motionAnchorCount == after.motionAnchorCount
        && before.keyCount == after.keyCount && json.isObject();
    s.phase = after.phase;
    s.anchors = after.motionAnchorCount;
    s.json = std::move(json);
    return s;
}

static juce::String text(const juce::var& json, const char* name) { return json.getProperty(name, {}).toString(); }

static void graphBuilding() {
    std::printf("R081-F2 graph on: C3 house with two exits, 8000 rays\n");
    constexpr int nodes = 7;
    VerbProcessor p;
    r080f7test::prepare(p, inputs, true);
    p.setMotionTailEnabled(true);
    p.loadSceneText(r080f7test::houseTwoExits(), "R081F2-C3", true);
    verbweb::EditorBridge bridge(p);

    const auto start = juce::Time::getMillisecondCounterHiRes();
    const auto deadline = start + 240000.;
    juce::AudioBuffer<float> audio(inputs, r080f7test::frames);
    juce::MidiBuffer midi;
    int building = 0, shownReady = 0, wrongProgress = 0, decreasing = 0, lastReady = 0, distinct = 0, unexpectedReason = 0;
    double firstReadyMs = -1., builtMs = -1.;
    Sample last;
    for (int i = 0; juce::Time::getMillisecondCounterHiRes() < deadline; ++i) {
        audio.clear();
        stage2Process(p, audio, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
        if (i % 8) continue;
        const auto s = sample(p, bridge);
        if (!s.valid || s.phase != verb::StateTailPhase::Ready) continue;
        const auto now = juce::Time::getMillisecondCounterHiRes() - start;
        if (firstReadyMs < 0.) firstReadyMs = now;
        if (s.anchors < nodes) {
            // Node 0 plays, the graph is not complete yet.
            ++building;
            const auto phase = text(s.json, "phase");
            const auto reason = text(s.json, "reasonCode");
            const auto total = s.json.getProperty("motionGraphNodes", {});
            const auto ready = s.json.getProperty("motionGraphNodesReady", {});
            if (phase == "ready") ++shownReady;
            if (reason != "motion-graph-building") ++unexpectedReason;
            const bool progress = total.isInt() && (int)total == nodes && ready.isInt() && (int)ready >= 1 && (int)ready <= nodes;
            const bool changed = progress && (int)ready != lastReady;
            if (!progress) ++wrongProgress;
            else {
                if ((int)ready < lastReady) ++decreasing;
                if (changed) ++distinct;
                lastReady = (int)ready;
            }
            if (building == 1 || changed)
                std::printf("R081-F2   t=%.1f s engine Ready, %d anchor(s): ui phase=%s reason=%s nodes=%s/%s\n", now / 1000.,
                            s.anchors, phase.toRawUTF8(), reason.toRawUTF8(), ready.toString().toRawUTF8(),
                            total.toString().toRawUTF8());
            continue;
        }
        builtMs = now;
        last = s;
        break;
    }
    std::printf("R081-F2 first engine Ready %.1f s, graph built %.1f s; %d samples while building: shown ready %d, "
                "reason not motion-graph-building %d, wrong progress %d, decreasing %d, progress values %d\n",
                firstReadyMs / 1000., builtMs / 1000., building, shownReady, unexpectedReason, wrongProgress, decreasing,
                distinct);
    check(builtMs >= 0., "F2 the graph bank of C3 is built (status counts its 7 nodes)");
    check(building > 0, "F2 the engine is Ready with node 0 before the graph is complete (the case under test occurs)");
    check(building > 0 && shownReady == 0, "F2 the Scene States status is not Ready while the pose graph is being built");
    check(building > 0 && unexpectedReason == 0 && wrongProgress == 0,
          "F2 while building: reasonCode motion-graph-building and nodes N of 7 (1 <= N <= 7)");
    check(building > 0 && decreasing == 0 && distinct >= 2, "F2 the graph progress only grows and is reported between nodes");
    if (builtMs >= 0.) {
        std::printf("R081-F2 built: ui phase=%s reason=%s graph-fields=%d\n", text(last.json, "phase").toRawUTF8(),
                    text(last.json, "reasonCode").toRawUTF8(),
                    (int)(last.json.hasProperty("motionGraphNodes") || last.json.hasProperty("motionGraphNodesReady")));
        check(text(last.json, "phase") == "ready" && text(last.json, "reasonCode") != "motion-graph-building"
                  && !last.json.hasProperty("motionGraphNodes") && !last.json.hasProperty("motionGraphNodesReady"),
              "F2 once the graph is built the status is Ready without graph progress");
    }
}

// No bank (the switch off, as a graph that will not be built): the single-anchor fallback keeps its status.
static void graphNotBuilt() {
    std::printf("R081-F2 graph off: the same scene falls back to one anchor\n");
    VerbProcessor p;
    r080f7test::prepare(p, inputs, false);
    p.setMotionTailEnabled(true);
    p.loadSceneText(r080f7test::houseTwoExits(), "R081F2-C3-off", true);
    verbweb::EditorBridge bridge(p);
    const bool settled = r080f7test::graphReady(p, inputs, 1, 120.);
    check(settled, "F2 bank off: the scene settles as Unavailable motion-door-topology-single-anchor (0.8.0)");
    if (!settled) return;
    const auto s = sample(p, bridge);
    std::printf("R081-F2 bank off: ui phase=%s reason=%s graph-fields=%d\n", text(s.json, "phase").toRawUTF8(),
                text(s.json, "reasonCode").toRawUTF8(), (int)s.json.hasProperty("motionGraphNodes"));
    check(s.valid && text(s.json, "phase") == "unavailable" && text(s.json, "reasonCode") == "motion-door-topology-single-anchor"
              && !s.json.hasProperty("motionGraphNodes") && !s.json.hasProperty("motionGraphNodesReady"),
          "F2 a graph that is not built keeps its status and reason code, without graph progress");
}

static int run() {
#ifdef _WIN32
    const verb::bake_diag::ScopedDenormalMode pluginFpMode(1);
#endif
    const int before = fails;
    graphBuilding();
    graphNotBuilt();
    return fails != before;
}

} // namespace r081f2test
