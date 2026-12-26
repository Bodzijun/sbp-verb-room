#include "bake_pool.hpp"
#include "BoundedDiffraction.h"
#include "EditorBridge.h"
#include "WebContractDefaults.h"
#include "RoomLibrary.h"
#include "geometry.hpp"
#include "dsp.hpp"
#include "dispersion.hpp"
#include <cstring>
#include <mutex>
#ifndef VERB_WEB_PLUGIN_VERSION
#define VERB_WEB_PLUGIN_VERSION "development"
#endif
namespace verbweb {
namespace {
juce::var tagJson(const verb::SurfaceTag& t) { return obj({{"name", juce::String(t.name)}, {"group", juce::String(t.group)}, {"hidden", t.hidden}, {"locked", t.locked}}); }
juce::var polarSlicesJson(const verb::DirectivityProfile& p, double amount, double aimAzDeg = 0.0, double aimElDeg = 0.0, double aimRollDeg = 0.0) {
    juce::Array<juce::var> bands;
    for (int b : {0, 3, 6}) {
        const auto s = p.horizontalSlice(b, 72, amount, aimAzDeg, aimElDeg, aimRollDeg);
        juce::Array<juce::var> slice;
        for (float v : s) slice.add(std::max(0.0, (double)v));
        bands.add(slice);
    }
    return bands;
}
juce::var sourceJson(const verbp::SourceCfg& s) {
    juce::Array<juce::var> offsets;
    if (s.freePoints) for (size_t i = 0; i < s.ox.size() && i < s.oy.size() && i < s.oz.size(); ++i) offsets.add(array({s.ox[i], s.oy[i], s.oz[i]}));
    auto r = obj({{"name", juce::String(s.name)}, {"format", s.format}, {"channels", s.channels}, {"firstIn", s.firstIn}, {"sum", s.sum}, {"spreadM", s.spread}, {"pattern", s.pattern}, {"freePoints", s.freePoints}, {"offsetsM", offsets},
        {"instrument", juce::String(s.instrument.empty() ? "none" : s.instrument)}, {"instrumentAmount", std::clamp(s.instrumentAmount, 0.0, 1.0)},
        {"customDirectivityName", juce::String(s.customDirectivityName)}, {"directivityWarning", juce::String(s.directivityWarning)}});
    if (!s.instrument.empty() && s.instrument != "none") {
        if (s.aimAzDeg != 0.0) r.getDynamicObject()->setProperty("aimAzDeg", s.aimAzDeg);
        if (s.aimElDeg != 0.0) r.getDynamicObject()->setProperty("aimElDeg", s.aimElDeg);
        if (s.aimRollDeg != 0.0) r.getDynamicObject()->setProperty("aimRollDeg", s.aimRollDeg);
    }
    r.getDynamicObject()->setProperty("stem", s.stem);
    if (!s.color.empty()) r.getDynamicObject()->setProperty("color", juce::String(s.color));
    if (s.directivity != nullptr) r.getDynamicObject()->setProperty("polarSlices", polarSlicesJson(*s.directivity, s.instrumentAmount, s.aimAzDeg, s.aimElDeg, s.aimRollDeg));
    return r;
}
// R061-D5: chirp length (ms) the Dispersion design actually reaches for the module parameters at `sr` (read-only
// `dispersion.effectiveMs`). The same designer as the engine (verb::designDispersion); computed on the message thread and
// cached per (length, centre, width, direction, sample rate). Off or Length 0 -> the requested length.
double effectiveDispersionMs(const verb::DispersionParams& d, double sr) {
    if (!d.enabled || !(d.lengthMs > 0.0)) return d.lengthMs;
    if (!(sr > 0.0) || !std::isfinite(sr)) sr = 48000.0;
    struct Entry { double len, centre, width, sr; bool up; double ms; };
    static std::mutex lock;
    static std::vector<Entry> cache;  // small LRU (most recent last)
    const bool up = d.direction == verb::DispersionDirection::Up;
    {
        std::lock_guard<std::mutex> g(lock);
        for (size_t i = 0; i < cache.size(); ++i) {
            const auto& c = cache[i];
            if (c.len == d.lengthMs && c.centre == d.centreHz && c.width == d.widthOct && c.sr == sr && c.up == up) {
                const Entry hit = c; cache.erase(cache.begin() + (std::ptrdiff_t)i); cache.push_back(hit); return hit.ms;
            }
        }
    }
    const auto design = std::make_unique<verb::DispersionDesign>(verb::designDispersion(d.lengthMs, d.centreHz, d.widthOct, up, sr));
    const double ms = design->n > 0 && std::isfinite(design->chirpSec) ? design->chirpSec * 1000.0 : d.lengthMs;
    std::lock_guard<std::mutex> g(lock);
    if (cache.size() >= 64) cache.erase(cache.begin());
    cache.push_back({d.lengthMs, d.centreHz, d.widthOct, sr, up, ms});
    return ms;
}
juce::File libraryDir() { return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("SBP/Verb Room/Rooms"); }
juce::File profilesDir() { return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("SBP/Verb Room/Profiles"); }
}
juce::var materialJson(const verb::Material& m) {
    return obj({{"name", juce::String(m.name)}, {"classId", m.cls}, {"alpha", numbers(m.alpha)}, {"tau", numbers(m.tau)}, {"scatterLF", m.scatter}, {"scatterHF", m.scatterHf < 0 ? juce::var() : juce::var(m.scatterHf)}});
}
juce::var sceneJson(const verb::Scene& s, const verbp::AutomationRange& range, const double* home, bool includeStateAxes) {
    juce::Array<juce::var> mats, walls;
    for (const auto& m : s.mats) mats.add(materialJson(m));
    for (const auto& w : s.walls) walls.add(obj({{"a", array({w.ax, w.ay})}, {"b", array({w.bx, w.by})}, {"zBottomM", w.z0}, {"zTopM", w.z1 >= 1e5 ? juce::var() : juce::var(w.z1)}, {"material", w.mat}, {"editor", tagJson(w.editor)}}));
    const auto zones = [](const std::vector<verb::Zone>& list) { juce::Array<juce::var> a; for (const auto& z : list) { juce::Array<juce::var> vertices; for (const auto& p : z.poly) vertices.add(array({p.first, p.second})); a.add(obj({{"vertices", vertices}, {"heightM", z.z < 0 ? juce::var() : juce::var(z.z)}, {"material", z.mat < 0 ? juce::var() : juce::var(z.mat)}, {"editor", tagJson(z.editor)}})); } return juce::var(a); };
    juce::Array<juce::var> footprint;
    for(const auto& p : verb::CeilingPlan(s).polygons) { juce::Array<juce::var> vertices; for(auto v:p.poly) vertices.add(array({v.first,v.second})); footprint.add(vertices); }
    auto r = obj({{"ceilingExtent", s.ceilingInfinite ? "infinite" : "walls"}, {"ceilingFootprint", footprint}, {"heightM", s.height}, {"tempC", s.tempC}, {"humidityPct", s.humidity}, {"floorMaterial", s.floorMat}, {"ceilingMaterial", s.ceilMat < 0 ? juce::var() : juce::var(s.ceilMat)},
        {"materials", mats}, {"walls", walls}, {"floorZones", zones(s.floorZones)}, {"ceilingZones", zones(s.ceilZones)}, {"floorEditor", tagJson(s.floorEditor)}, {"ceilingEditor", tagJson(s.ceilEditor)},
        {"clutter", obj({{"count", s.clutter.count}, {"minLenM", s.clutter.minLen}, {"maxLenM", s.clutter.maxLen}, {"minHeightM", s.clutter.hMin}, {"maxHeightM", s.clutter.hMax}, {"tlMinDb", s.clutter.tlMin}, {"tlMaxDb", s.clutter.tlMax}, {"minDistM", s.clutter.minDist}, {"seed", s.clutter.seed}, {"material", juce::String(s.clutter.material.empty() ? "Furniture_clutter" : s.clutter.material)}})},
        {"roughness", s.roughness}, {"roughSeed", s.roughSeed}, {"diffraction", s.diffraction}, {"preserved", obj({{"sr", s.sr}, {"lengthS", s.length}, {"order", s.order}, {"rays", s.rays}, {"seed", s.seed}, {"detectRadiusM", s.detectRadius}})},
        {"automationRange", obj({{"xM", array({range.xMin, range.xMax})}, {"yM", array({range.yMin, range.yMax})}, {"zM", array({range.zMin, range.zMax})}})}});
    if (home) r.getDynamicObject()->setProperty("home", obj({{"x", home[0]}, {"y", home[1]}, {"z", home[2]}, {"yawDeg", home[3]}}));
    if (includeStateAxes && !s.stateAxes.empty()) {
        juce::Array<juce::var> axes;
        for (const auto& ax : s.stateAxes) {
            juce::Array<juce::var> keys;
            for (const auto& k : ax.keys) {
                juce::Array<juce::var> overrides;
                for (const auto& ov : k.overrides) {
                    juce::var tgt = (ov.targetKind == verb::StateOverrideTarget::Group)
                        ? obj({{"group", juce::String::fromUTF8(ov.targetGroup.c_str())}})
                        : obj({{"material", ov.targetMat}});
                    overrides.add(obj({{"target", tgt}, {"material", ov.mat}}));
                }
                keys.add(obj({{"index", k.index}, {"pos", k.pos}, {"name", juce::String::fromUTF8(k.name.c_str())}, {"overrides", overrides}}));
            }
            axes.add(obj({{"id", ax.id}, {"name", juce::String::fromUTF8(ax.name.c_str())}, {"interp", juce::String(verb::stateInterpName(ax.interp))}, {"minMs", ax.minMs}, {"keys", keys}}));
        }
        r.getDynamicObject()->setProperty("stateAxes", axes);
    }
    return r;
}
EditorBridge::EditorBridge(VerbProcessor& p, Emit e) : proc(p), parameters(p), emit(std::move(e)), cpuBlocksSeen(p.webAudioBlockCount()) {
    proc.getEditorSession().setRedoEnabled(true);
    proc.getEditorSession().setSceneStatesEnabled(true);
    pathsRequest = obj({{"sourceIndex", 0}, {"maxOrder", 1}, {"maxPaths", 128}});
    setSceneStatesStatusProvider([this] { return liveSceneStatesStatus(); });
}
EditorBridge::~EditorBridge() { proc.getEditorSession().setSceneStatesEnabled(true); if (windowSizeChanged) savePreferences(obj()); proc.setWebMetersActive(false); lifetime.reset(); analysisCancel = true; if (analysisWorker.joinable()) analysisWorker.join(); parameters.endAll(); }
juce::var EditorBridge::envelope(const char* kind, juce::var payload, const juce::String& id) const {
    auto r = obj({{"schemaVersion", 1}, {"sessionId", sessionId}, {"kind", kind}, {"payload", finiteJson(payload)}}); if (id.isNotEmpty()) r.getDynamicObject()->setProperty("requestId", id); return r;
}
juce::var EditorBridge::ack(const juce::String& id, const juce::String& job) const {
    auto r = obj({{"requestId", id}, {"revision", decimal(proc.getRevision())}, {"status", "accepted"}}); if (job.isNotEmpty()) r.getDynamicObject()->setProperty("jobId", job); return envelope("ack", r, id);
}
juce::var EditorBridge::error(const juce::String& id, const char* code, const juce::String& message, bool resync, const juce::String& reasonCode) const {
    auto p = obj({{"code", code}, {"message", message}, {"currentRevision", decimal(proc.getRevision())}, {"resync", resync}});
    if (id.isNotEmpty()) p.getDynamicObject()->setProperty("requestId", id);
    if (reasonCode.isNotEmpty()) p.getDynamicObject()->setProperty("reasonCode", reasonCode);
    return envelope("error", p, id);
}
juce::var EditorBridge::sceneStateValuesJson() const {
    juce::Array<juce::var> values, effective;
    for (int i = 0; i < 4; ++i) {
        values.add(std::clamp((double)proc.sceneStateValue(i), 0.0, 1.0));
        effective.add(std::clamp((double)proc.effectiveSceneState(i), 0.0, 1.0));
    }
    return obj({{"values", values}, {"effective", effective}});
}
verbp::SceneStatesStatus EditorBridge::liveSceneStatesStatus() const {
    using Phase = verbp::SceneStatesPhase;
    using KeyState = verbp::SceneStateKeyState;
    verbp::SceneStatesStatus status;
    for (int i = 0; i < 4; ++i) {
        status.values[(size_t)i] = static_cast<float>(proc.sceneStateValue(i));
        status.effective[(size_t)i] = static_cast<float>(proc.effectiveSceneState(i));
    }
    const auto tail = proc.sceneStateTailStatus();
    if (!proc.isWebSceneCurrent()) {
        const auto scene = proc.getDisplayScene();
        if (scene.stateAxes.empty()) return status;
        const bool replacing = tail.keyCount > 0;
        status.phase = replacing ? Phase::Stale : Phase::Preparing;
        if (replacing) status.reasonCode = "state-rebuilding";
        status.extraMemoryMB = tail.extraMemoryMB;
        status.motionTailFixed = proc.motionTailEnabled();
        status.bakePaused = verb::sceneHasStateOverrides(scene);
        for (const auto& key : scene.stateAxes.front().keys)
            status.keys.push_back({key.index, replacing ? KeyState::Stale : KeyState::Preparing, {}});
        return status;
    }
    if (!tail.keyCount) return status;

    KeyState waiting = KeyState::Unavailable;
    switch (tail.phase) {
        case verb::StateTailPhase::Preparing: status.phase = Phase::Preparing; waiting = KeyState::Preparing; break;
        case verb::StateTailPhase::Ready: status.phase = Phase::Ready; break;
        case verb::StateTailPhase::Stale: status.phase = Phase::Stale; waiting = KeyState::Stale; break;
        case verb::StateTailPhase::Unavailable:
            status.phase = Phase::Unavailable;
            if (std::strcmp(tail.reasonCode, "state-build-failed") == 0) waiting = KeyState::Error;
            break;
    }
    if (tail.tailFixedInMotion) waiting = KeyState::Unavailable;
    status.reasonCode = tail.reasonCode;
    // R081-F2: Ready with node 0 only while the pose graph is still being built: shown as Preparing with the graph
    // progress. Only the panel status changes; the engine phase (offline render, Freeze, state, IR export) does not.
    if (tail.phase == verb::StateTailPhase::Ready && tail.motionGraphNodes >= 2) {
        status.phase = Phase::Preparing;
        status.reasonCode = "motion-graph-building";
        status.motionGraphNodes = tail.motionGraphNodes;
        status.motionGraphNodesReady = std::clamp(tail.motionGraphNodesReady, 1, tail.motionGraphNodes);
    }
    status.extraMemoryMB = tail.extraMemoryMB;
    status.motionTailFixed = tail.tailFixedInMotion;
    status.bakePaused = tail.bakePaused;
    bool selectedReady = false;
    for (int i = 0; i < tail.keyCount; ++i) {
        const auto& key = tail.keys[(size_t)i];
        if (key.ready && key.index == tail.selectedKey) selectedReady = true;
        status.keys.push_back({key.index, key.ready ? KeyState::Ready : waiting, {}});
    }
    if (selectedReady) status.selectedKey = tail.selectedKey;
    return status;
}
juce::var EditorBridge::sceneStatesStatusJson() const {
    const auto st = sceneStatesProvider ? sceneStatesProvider() : liveSceneStatesStatus();
    juce::Array<juce::var> keys;
    for (const auto& k : st.keys) {
        auto ko = obj({{"index", k.index}, {"state", juce::String(verbp::sceneStateKeyStateName(k.state))}});
        if (!k.error.empty()) ko.getDynamicObject()->setProperty("error", juce::String::fromUTF8(k.error.c_str()).substring(0, 256));
        keys.add(ko);
    }
    auto out = obj({
        {"phase", juce::String(verbp::sceneStatesPhaseName(st.phase))},
        {"keys", keys},
        {"motionTailFixed", st.motionTailFixed},
        {"bakePaused", st.bakePaused},
        {"extraMemoryMB", std::clamp(std::isfinite(st.extraMemoryMB) ? st.extraMemoryMB : 0.0, 0.0, 4096.0)}
    });
    if (!st.reasonCode.empty())
        out.getDynamicObject()->setProperty("reasonCode", juce::String(st.reasonCode));
    if (st.motionGraphNodes >= 2) {
        out.getDynamicObject()->setProperty("motionGraphNodes", st.motionGraphNodes);
        out.getDynamicObject()->setProperty("motionGraphNodesReady", std::clamp(st.motionGraphNodesReady, 0, st.motionGraphNodes));
    }
    out.getDynamicObject()->setProperty("selectedKey",
        st.selectedKey && *st.selectedKey >= 0 ? juce::var(*st.selectedKey) : juce::var());
    juce::Array<juce::var> vArr, eArr;
    for (int i = 0; i < 4; ++i) {
        vArr.add(verb::clampTo((double)st.values[(size_t)i], 0., 1., 0.));
        eArr.add(verb::clampTo((double)st.effective[(size_t)i], 0., 1., 0.));
    }
    out.getDynamicObject()->setProperty("x", eArr[0]);
    out.getDynamicObject()->setProperty("values", vArr);
    out.getDynamicObject()->setProperty("effective", eArr);
    return out;
}
juce::String EditorBridge::hostSignature() const { return juce::JSON::toString(host(), true); }
juce::var EditorBridge::host() const {
    const auto mask = proc.getStemBusMask();
    const auto inputs = proc.hostInputBusLayout();
    juce::Array<juce::var> inputBuses, buses, warnings;
    for (int bus = 0; bus < VerbProcessor::kInputBusCount; ++bus)
        inputBuses.add((inputs.mask & (uint32_t{1} << bus)) != 0);
    int aux = 0;
    for (int bus = 0; bus < VerbProcessor::kStemBusCount; ++bus) {
        const bool enabled = (mask & (1u << bus)) != 0;
        buses.add(enabled);
        if (enabled && bus != 0) ++aux;
    }
    const int width = proc.hostOutputChannels(), layout = proc.effectiveLayout();
    if (aux >= 2 && (width >= 12 || layout == (int)verb::Layout::AmbiX3) && proc.getSources().size() >= 8)
        warnings.add("Multiple outputs may increase CPU load.");
    return obj({{"inputChannels", inputs.addressableChannels()}, {"inputBusWidth", inputs.width}, {"inputBuses", inputBuses},
                {"outputChannels", width}, {"renderedChannels", proc.numOutputChannels()},
                {"effectiveLayout", layout}, {"numPoints", proc.numPoints()}, {"sampleRate", proc.getSampleRate()},
                {"stemBuses", buses}, {"stemWarnings", warnings}});
}
juce::var EditorBridge::history() {
    auto& s = proc.getEditorSession(); return obj({{"event", "history.changed"}, {"canUndo", s.canUndo()}, {"undoDepth", s.undoDepth()}, {"canRedo", s.canRedo()}, {"undoLabel", juce::String(s.undoLabel()).substring(0, 60)}, {"redoLabel", juce::String(s.redoLabel()).substring(0, 60)}});
}
juce::var EditorBridge::document() const {
    double home[4]; const auto scene = proc.getDisplayScene(home); juce::Array<juce::var> sources;
    for (const auto& s : proc.getSources()) sources.add(sourceJson(s));
    const auto output = proc.getOutputCfg(); const auto tail = proc.getTailSettings(); const auto layers = proc.getLayerModes();
    juce::Array<juce::var> paths;
    for(int o=0;o<=verbp::kMaxSources;++o){auto p=proc.getMovementPath(o);juce::Array<juce::var> pts;for(auto& q:p.points)pts.add(array({q[0],q[1],q[2]}));auto po=obj({{"points",pts},{"enabled",p.enabled},{"closed",p.closed},{"smooth",p.smooth},{"orient",p.orient},{"laps",p.laps}});if(p.endless)po.getDynamicObject()->setProperty("endless",true);if(p.endless||p.endlessPeriodS!=verbp::kDefaultEndlessPeriodS)po.getDynamicObject()->setProperty("endlessPeriodS",p.endlessPeriodS);if(p.lookAt){po.getDynamicObject()->setProperty("lookAt",true);if(p.lookPoint)po.getDynamicObject()->setProperty("lookPos",array({p.lookPos[0],p.lookPos[1],p.lookPos[2]}));else if(p.lookTarget>=0)po.getDynamicObject()->setProperty("lookTarget",p.lookTarget);}if(p.orientOffset!=0.0)po.getDynamicObject()->setProperty("orientOffset",p.orientOffset);if(p.group>=0)po.getDynamicObject()->setProperty("group",p.group);if(p.start!=0.0)po.getDynamicObject()->setProperty("start",p.start);if(p.end!=100.0)po.getDynamicObject()->setProperty("end",p.end);bool anyTime=false;for(const auto& t:p.times)if(t.has_value()){anyTime=true;break;}if(anyTime&&p.times.size()==p.points.size()){juce::Array<juce::var> ts;for(const auto& t:p.times)ts.add(t.has_value()?juce::var(*t):juce::var());po.getDynamicObject()->setProperty("times",ts);}bool anyEase=false;for(auto e:p.easings)if(e!=verbp::PathEasing::Linear){anyEase=true;break;}if(anyEase&&p.easings.size()==p.points.size()){juce::Array<juce::var> es;for(auto e:p.easings){const char* en="linear";if(e==verbp::PathEasing::EaseIn)en="easeIn";else if(e==verbp::PathEasing::EaseOut)en="easeOut";else if(e==verbp::PathEasing::EaseInOut)en="easeInOut";es.add(juce::String(en));}po.getDynamicObject()->setProperty("easings",es);}if(!p.azKeys.empty()){juce::Array<juce::var> aks;for(const auto& k:p.azKeys){const char* en="linear";if(k.easing==verbp::AzimuthEasing::EaseIn)en="easeIn";else if(k.easing==verbp::AzimuthEasing::EaseOut)en="easeOut";else if(k.easing==verbp::AzimuthEasing::EaseInOut)en="easeInOut";else if(k.easing==verbp::AzimuthEasing::Hold)en="hold";aks.add(obj({{"t",k.t},{"az",k.azDeg},{"easing",juce::String(en)}}));}po.getDynamicObject()->setProperty("azKeys",aks);}if(!p.lfo.isDefault()){po.getDynamicObject()->setProperty("lfo",obj({{"enabled",p.lfo.enabled},{"shape",juce::String(verbp::lfoShapeName(p.lfo.shape))},{"rateHz",p.lfo.rateHz},{"depth",p.lfo.depth},{"phaseDeg",p.lfo.phaseDeg},{"seed",(int)p.lfo.seed}}));}if(!p.wander.isDefault()){po.getDynamicObject()->setProperty("wander",obj({{"enabled",p.wander.enabled},{"ampHorizM",p.wander.ampHorizM},{"ampVertM",p.wander.ampVertM},{"rateHz",p.wander.rateHz},{"smoothness",p.wander.smoothness},{"pinEnds",p.wander.pinEnds},{"horizOnly",p.wander.horizOnly},{"seed",(int)p.wander.seed}}));}if(p.follow.active() && (p.follow.target != verbp::kListener || clientMinor >= 7)){
        auto follow = obj({{"target",p.follow.target},{"offset",array({p.follow.offset[0],p.follow.offset[1],p.follow.offset[2]})},{"followWander",p.follow.followWander}});
        if (p.follow.listenerFrame || p.follow.target != verbp::kListener)
            follow.getDynamicObject()->setProperty("frame", p.follow.listenerFrame ? "listener" : "path");
        po.getDynamicObject()->setProperty("follow",follow);
    }paths.add(po);}
    auto doc = obj({{"paths",paths},{"sceneName", proc.getSceneName()}, {"scene", sceneJson(scene, proc.getAutomationRange(), home, clientMinor >= 6)}, {"sources", sources}, {"output", obj({{"layout", output.layout}, {"radiusM", output.radius}, {"micPattern", output.micPattern},
          {"ambisonicsNormalization", output.ambisonicsNormalization}, {"ambisonicsLevelDb", output.ambisonicsLevelDb}, {"dryFoldDown", output.dryFoldDown},
          {"deccaSpacingM", output.deccaSpacingM}, {"deccaCenterForwardM", output.deccaCenterForwardM}, {"deccaCenterTrimDb", output.deccaCenterTrimDb}, {"abSpacingM", output.abSpacingM}})},
        {"tail", obj({{"baseRays", tail.rays}, {"adaptive", tail.adaptive}})}, {"editorFlags", obj({{"navLocked", proc.navigationLocked()}, {"outlinerVisible", proc.outlinerVisible()}, {"mixerCompact", proc.mixerCompactEnabled()}, {"inputMeters", proc.inputMetersEnabled()}, {"keepRouting", proc.keepRoutingEnabled()}, {"keepProcessing", proc.keepProcessingEnabled()}, {"ecoMode", juce::String(verbp::ecoModeName(proc.getEcoMode()))},
        {"layerModes", obj({{"walls", layers[0]}, {"floors", layers[1]}, {"ceilings", layers[2]}, {"plates", layers[3]}})}})}});
    if (proc.motionTailEnabled()) doc.getDynamicObject()->setProperty("motionTail", true);
    const auto modRoutes = proc.getModulationRoutes();
    if (!modRoutes.empty()) {
        juce::Array<juce::var> mArr;
        for (const auto& r : modRoutes) {
            juce::Array<juce::var> nodes;
            for (int ni = 0; ni < r.curve.nodeCount && ni < verbp::kMaxCurveNodes; ++ni) {
                const auto& nd = r.curve.nodes[(size_t)ni];
                nodes.add(obj({{"x", nd.x}, {"y", nd.y}, {"smooth", nd.smooth}}));
            }
            auto rObj = obj({
                {"enabled", r.enabled},
                {"object", r.object},
                {"driver", juce::String(verbp::modDriverName(r.driver))},
                {"curve", obj({
                    {"inputRange", array({r.curve.inputMin, r.curve.inputMax})},
                    {"outputRange", array({r.curve.outputMin, r.curve.outputMax})},
                    {"invert", r.curve.invert},
                    {"clamp", r.curve.clamp},
                    {"nodes", nodes}
                })},
                {"targetObject", r.targetObject},
                {"target", juce::String(verbp::modTargetName(r.target))},
                {"attackMs", r.attackMs},
                {"releaseMs", r.releaseMs}
            });
            if (r.hostOut > 0)
                rObj.getDynamicObject()->setProperty("hostOut", r.hostOut);
            if (r.driver == verbp::ModDriver::DistanceToPoint)
                rObj.getDynamicObject()->setProperty("point", array({r.pointX, r.pointY, r.pointZ}));
            if (verbp::modDriverUsesZone(r.driver) && r.zoneId > 0)
                rObj.getDynamicObject()->setProperty("zoneId", r.zoneId);
            if (r.portalId > 0) rObj.getDynamicObject()->setProperty("portalId", r.portalId);
            if (r.outBus > 0) rObj.getDynamicObject()->setProperty("outBus", r.outBus);
            if (r.stateAxis > 0) rObj.getDynamicObject()->setProperty("stateAxis", r.stateAxis);
            if (r.driver == verbp::ModDriver::SourceToSourceDistance && r.refObject >= 0)
                rObj.getDynamicObject()->setProperty("refObject", r.refObject);
            if (r.midi.enabled()) {  // V04e: omitted when the route sends no MIDI (old documents unchanged)
                const auto& mo = r.midi;
                rObj.getDynamicObject()->setProperty("midi", obj({
                    {"mode", juce::String(verbp::modMidiModeName(mo.mode))}, {"channel", mo.channel}, {"number", mo.number},
                    {"velocity", mo.velocity}, {"velocityFromValue", mo.velocityFromValue}, {"threshold", mo.threshold},
                    {"hysteresis", mo.hysteresis}, {"lengthMs", mo.lengthMs}, {"ccLo", mo.ccLo}, {"ccHi", mo.ccHi}, {"program", mo.program}}));
            }
            mArr.add(rObj);
        }
        doc.getDynamicObject()->setProperty("modulation", obj({{"routes", mArr}}));
    }
    // V04c: trigger zones, omitted when there are none (old documents unchanged).
    const auto zones = proc.getTriggerZones();
    if (!zones.empty()) {
        juce::Array<juce::var> zArr;
        for (const auto& z : zones) {
            juce::Array<juce::var> pts;
            for (const auto& q : z.points) pts.add(array({q.first, q.second}));
            auto zo = obj({{"id", z.id}, {"name", juce::String::fromUTF8(z.name.c_str())}, {"kind", z.polygon ? "polygon" : "box"}, {"points", pts},
                           {"zMin", z.zMin}, {"zMax", z.zMax}, {"edge", z.edge}, {"hysteresis", z.hysteresis}, {"enabled", z.enabled}, {"visible", z.visible}});
            if (!z.colour.empty()) zo.getDynamicObject()->setProperty("colour", juce::String(z.colour));
            zArr.add(zo);
        }
        doc.getDynamicObject()->setProperty("zones", zArr);
    }
    // 0.6 echo portals, omitted when there are none (old documents unchanged). Contract 1.4 (0.6.1 FX portal): `type` stays
    // "echo" (1.3); every portal carries echo.enabled, `dispersion` and `order` (all modules, processing order).
    const auto portals = proc.getPortals();
    if (!portals.empty()) {
        juce::Array<juce::var> pArr;
        for (const auto& pt : portals) {
            const auto& e = pt.echo;
            const auto& d = pt.disp;
            juce::Array<juce::var> order;
            for (auto mod : pt.order) order.add(juce::String(verb::portalModuleName(mod)));
            pArr.add(obj({{"id", pt.id}, {"name", juce::String::fromUTF8(pt.name.c_str())}, {"type", "echo"}, {"enabled", pt.enabled},
                          {"positionM", array({pt.pos.x, pt.pos.y, pt.pos.z})}, {"azimuthDeg", pt.azimuthDeg}, {"widthM", pt.widthM}, {"levelDb", pt.levelDb},
                          {"echo", obj({{"enabled", e.enabled}, {"delayMode", juce::String(verb::echoDelayModeName(e.delayMode))}, {"delayMs", e.delayMs},
                                        {"feedback", e.feedback}, {"taps", e.taps}, {"diffusion", e.diffusion}, {"damping", e.damping}, {"spread", e.spread},
                                        {"modDepth", e.modDepth}})},
                          {"dispersion", obj({{"enabled", d.enabled}, {"lengthMs", d.lengthMs}, {"centreHz", d.centreHz}, {"widthOct", d.widthOct},
                                              {"direction", juce::String(verb::dispersionDirectionName(d.direction))}, {"buildUp", d.buildUp},
                                              {"effectiveMs", effectiveDispersionMs(d, proc.getSampleRate())}})},
                          {"order", order}}));
        }
        doc.getDynamicObject()->setProperty("portals", pArr);
    }
    return doc;
}
static juce::var stemMeterPeaks(VerbProcessor& proc, bool consume) {
    juce::Array<juce::var> peaks;
    for (int bus = 0; bus < VerbProcessor::kStemBusCount; ++bus)
        peaks.add(proc.webStemPeak(bus, consume));
    return peaks;
}

static juce::var stemMeterChannelPeaks(VerbProcessor& proc, bool consume) {
    juce::Array<juce::var> peaks;
    for (int bus = 0; bus < VerbProcessor::kStemBusCount; ++bus)
        peaks.add(juce::var(juce::Array<juce::var>{proc.webStemChannelPeak(bus, 0, consume),
                                                  proc.webStemChannelPeak(bus, 1, consume)}));
    return peaks;
}

juce::var EditorBridge::snapshot() { return snapshotAttempt(2); }
juce::var EditorBridge::snapshotAttempt(int retries) {
    documentAvailable = true;
    const auto revision = proc.getRevision(), sceneSerial = proc.getSceneSerial(), loadSerial = proc.getLoadSerial();
    const int loadState = proc.getLoadState();
    auto caps = juce::JSON::parse(capabilityJson); caps.getDynamicObject()->setProperty("pluginVersion", VERB_WEB_PLUGIN_VERSION);
    prop(caps, "features").getDynamicObject()->setProperty("tail.motion", obj({{"available", true}, {"status", "available"}}));
    caps.getDynamicObject()->setProperty("contractMinor", clientMinor);
    if (clientMinor < 6) prop(caps, "features").getDynamicObject()->removeProperty("scene.states");
    if (clientMinor < 7) prop(caps, "features").getDynamicObject()->removeProperty("path.followListener");
    const auto motion = proc.webMotionTailState();
    const bool snapshotTailCurrent = motion == verb::Engine::MotionTailState::Off
        ? tailCurrent : motion == verb::Engine::MotionTailState::Ready;
    auto params = parameters.snapshot(snapshotTailCurrent); params.getDynamicObject()->setProperty("descriptors", parameters.descriptors());
    auto prefs = preferences.clone(); const auto view = proc.getEditorSession().viewState(); if (view.isObject()) prefs.getDynamicObject()->setProperty("sessionViewState", view);
    auto loadObj = obj({{"state", loadState}, {"status", proc.getStatus()}, {"tailCurrent", snapshotTailCurrent}});
    if (clientMinor >= 6)
        loadObj.getDynamicObject()->setProperty("sceneStates", sceneStatesStatusJson());
    auto payload = obj({{"revision", decimal(revision)}, {"sceneSerial", decimal(sceneSerial)}, {"loadSerial", decimal(loadSerial)}, {"capabilities", caps}, {"limits", juce::JSON::parse(limitJson)},
        {"parameters", params}, {"document", document()}, {"host", host()}, {"stemPeaks", stemMeterPeaks(proc, false)}, {"stemChannelPeaks", stemMeterChannelPeaks(proc, false)}, {"load", loadObj}, {"preferences", prefs},
        {"jobs", obj({{"export", obj({{"state", proc.getExportState()}, {"message", proc.getExportMessage()}})}, {"rt60", obj({{"state", proc.getTargetRT60State()}})}, {"analysis", analysisRunning ? obj({{"jobId", analysisId}, {"state", "running"}, {"progress", analysisProgress.load()}}) : juce::var()}})}});
    if (clientMinor >= 6)
        payload.getDynamicObject()->setProperty("sceneState", sceneStateValuesJson());
    const auto cmp = proc.getEditorSession().comparisonState();
    payload.getDynamicObject()->setProperty("comparison", obj({
        {"active", juce::String::charToString(cmp.active)},
        {"populated", obj({{"A", cmp.hasA}, {"B", cmp.hasB}})}
    }));
    if (motion != verb::Engine::MotionTailState::Off)
        prop(payload, "load").getDynamicObject()->setProperty("motionTail", motion == verb::Engine::MotionTailState::Ready ? "ready" : "preparing");
    if (retries > 0 && (revision != proc.getRevision() || sceneSerial != proc.getSceneSerial() || loadSerial != proc.getLoadSerial() || loadState != proc.getLoadState())) return snapshotAttempt(retries - 1);
    // Track exactly the serials sent. Even a continuously changing loader will force another snapshot.
    sentRevision = revision; sentScene = sceneSerial; sentLoad = loadSerial; lastState = loadState; sentHost = juce::JSON::toString(prop(payload, "host"), true);
    return envelope("snapshot", payload);
}
void EditorBridge::emitEvent(juce::var e) {
    if (!(emit && ready && visible)) return;
    const auto name = prop(e, "event").toString();
    if (name.startsWith("status.")) {
        const auto serialized = juce::JSON::toString(e, true); if (lastEvents[name] == serialized) return; lastEvents[name] = serialized;
    }
    emit("verb.message", envelope("event", e));
}
void EditorBridge::publishSnapshot() { if (emit && ready && visible) { emit("verb.message", snapshot()); emitEvent(history()); } }
juce::var EditorBridge::handle(const juce::var& message) {
    const auto key = prop(message, "sessionId").toString() + ":" + prop(message, "requestId").toString();
    const bool command = prop(message, "kind").toString() == "command" && prop(message, "requestId").isString();
    if (command) for (const auto& cached : serviceReplies) if (cached.first == key) return array({cached.second, snapshot()});
    const auto reply = dispatch(message);
    if (command && reply.isArray() && reply.size() && prop(reply[0], "kind").toString() == "ack") {
        serviceReplies.push_back({key, reply[0].clone()});
        while (serviceReplies.size() > 256) serviceReplies.pop_front();
    }
    return reply;
}
juce::var EditorBridge::dispatch(const juce::var& message) {
    jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
    checkAnalysisRoom();
    const auto id = prop(message, "requestId").toString();
    const auto result = [&](juce::var r) { return array({r}); };
    if (juce::JSON::toString(message, true).getNumBytesAsUTF8() > (1u << 20)) return result(error(id, "invalid", "Control payload exceeds 1 MiB"));
    if (!prop(message, "schemaVersion").isInt() || (int)prop(message, "schemaVersion") != 1) return result(error(id, "unsupported", "Unsupported schema major version"));
    const auto sid = prop(message, "sessionId").toString(); if (sid.isEmpty() || sid.length() > 128) return result(error(id, "invalid", "Invalid sessionId"));
    sessionId = sid; proc.getEditorSession().setSessionId(sid);
    if (prop(message, "kind").toString() == "hello") {
        const auto p = prop(message, "payload"); auto versions = prop(p, "supportedVersions");
        if (!versions.isArray() || !versions.getArray()->contains(juce::var(1)) || !(bool)prop(p, "ready")) return result(error(id, "unsupported", "Client does not support this contract"));
        int negotiatedMinor = 6;
        if (p.hasProperty("contractMinor")) {
            const auto cm = prop(p, "contractMinor");
            if (!(cm.isInt() || cm.isInt64()) || (int)cm < 0 || (juce::int64)cm > 7)
                return result(error(id, "invalid", "Invalid hello.contractMinor (expected integer 0..7)"));
            negotiatedMinor = (int)cm;
        }
        clientMinor = negotiatedMinor;
        proc.getEditorSession().setSceneStatesEnabled(clientMinor >= 6);
        ready = true; parameters.endAll();
        // The first scene is asynchronous. Never emit an invented/invalid empty document.
        if (!documentAvailable && proc.getLoadState() != 2) return juce::Array<juce::var>();
        lastDiagnostics.reset(); lastEvents.clear(); lastSlow = -1e20; pathsDirty = true; clutterDirty = true; lastClutterSignature = {};
        juce::Array<juce::var> replies{snapshot(), envelope("event", history())};
        // A hidden WebView unloads its JS context. Re-send the stored descriptor even if the
        // result completed before the replacement page installed listeners.
        if (analysisDescriptor.isObject()) {
            const auto resultId = prop(analysisDescriptor, "resultId");
            replies.add(envelope("event", obj({{"event", "analysis.result"}, {"jobId", resultId}, {"outcome", "done"}, {"result", analysisDescriptor}})));
            if (staleSent) replies.add(envelope("event", obj({{"event", "analysis.stale"}, {"resultId", resultId}, {"stale", true}})));
        } else replies.add(envelope("event", obj({{"event", "analysis.cleared"}})));
        replies.add(envelope("event", updateStatusToEventJson(updater().status(currentPluginVersion()))));
        lastUpdateGenSeen = updater().generation();
        return replies;
    }
    if (!ready) return result(error(id, "notReady", "Send hello before commands"));
    if (prop(message, "kind").toString() != "command" || id.isEmpty()) return result(error(id, "invalid", "Expected command with requestId"));
    const auto payload = prop(message, "payload"); const auto op = prop(payload, "op").toString();
    if (clientMinor < 7 && (op == "path.unlinkAll" ||
        ((op == "path.link" || op == "path.setFollow") && (prop(payload, "target") == juce::var(verbp::kListener) ||
                                                           payload.hasProperty("frame")))))
        return result(error(id, "unsupported", "Listener links and unlink-all require WebView contract 1.7.", false, "contract-minor-required"));
    const bool service = op == "output.resetClip" || op == "telemetry.subscribe" || op == "preferences.set" || op == "preset.list" || op == "catalogs.list" || op == "preset.load" || op == "preset.save" || op == "ir.export" || op == "source.loadDirectivityFile" || op == "analysis.start" || op == "analysis.cancel" || op == "rt60.start" || op == "rt60.cancel" || op == "reflections.query" || op == "editor.setFlags";
    if (service && prop(message, "baseRevision").toString() != decimal(proc.getRevision())) return array({error(id, "staleRevision", "Structural revision changed", true), snapshot()});
    if (op == "app.openExternal")
    {
        const auto urlVar = prop(payload, "url");
        if (!urlVar.isString())
            return result(error(id, "invalid", "External URL must be a string"));
        const auto url = urlVar.toString();
        if (!isAllowedExternalUrl(url))
            return result(error(id, "invalid", "External URL is not in the allow-list"));
        const bool launched = externalUrlLauncher ? externalUrlLauncher(url) : juce::URL(url).launchInDefaultBrowser();
        if (!launched)
            return result(error(id, "ioError", "Could not open external URL in the system browser"));
        return result(ack(id));
    }
    if (op == "app.checkUpdates")
    {
        if (payload.hasProperty("force") && !prop(payload, "force").isBool())
            return result(error(id, "invalid", "force must be a boolean"));
        const bool force = (bool)payload.getProperty("force", false);
        updater().requestCheck(currentPluginVersion(), force);
        const auto ev = updateStatusToEventJson(updater().status(currentPluginVersion()));
        lastUpdateGenSeen = updater().generation();
        if (visible)
            lastEvents["status.update"] = juce::JSON::toString(ev, true);
        return array({ack(id), envelope("event", ev)});
    }
    if(op=="output.resetClip"){const auto channel=prop(payload,"channel");if(!channel.isInt()||(int)channel<0||(int)channel>=verbp::kMaxReceivers)return result(error(id,"invalid","Invalid output meter channel"));proc.clearOutputClip((int)channel);return result(ack(id));}
    if (op == "telemetry.subscribe") {
        topics.clear(); if (const auto* a = prop(payload, "topics").getArray()) for (const auto& t : *a) topics.push_back(t.toString()); return result(ack(id));
    }
    if (op == "editor.setFlags") {
        const auto flags = prop(payload, "flags"); if (!flags.isObject()) return result(error(id, "invalid", "Expected flags object"));
        verbp::EcoMode parsedEco = verbp::EcoMode::Full;
        bool hasEco = false;
        for (const auto& f : flags.getDynamicObject()->getProperties()) {
            if (f.name.toString() == "ecoMode") {
                if (!verbp::parseEcoMode(f.value, parsedEco))
                    return result(error(id, "invalid", "Unknown or invalid editor flag"));
                hasEco = true;
            } else if (!f.value.isBool() || !(f.name.toString() == "navLocked" || f.name.toString() == "outlinerVisible" || f.name.toString() == "mixerCompact" || f.name.toString() == "inputMeters" || f.name.toString() == "keepRouting" || f.name.toString() == "keepProcessing")) {
                return result(error(id, "invalid", "Unknown or invalid editor flag"));
            }
        }
        const auto set = [&](const char* k, auto fn) { if (flags.hasProperty(k)) (proc.*fn)((bool)prop(flags, k)); };
        set("navLocked", &VerbProcessor::setNavigationLocked); set("outlinerVisible", &VerbProcessor::setOutlinerVisible); set("mixerCompact", &VerbProcessor::setMixerCompactEnabled); set("inputMeters", &VerbProcessor::setInputMetersEnabled); set("keepRouting", &VerbProcessor::setKeepRoutingEnabled); set("keepProcessing", &VerbProcessor::setKeepProcessingEnabled);
        if (hasEco) proc.setEcoMode(parsedEco);
        proc.bumpRevision(); return array({ack(id), snapshot()});
    }
    if (op == "preferences.set") {
        const auto patch = prop(payload, "patch");
        if (!patch.isObject() || juce::JSON::toString(patch).getNumBytesAsUTF8() > 16384) return result(error(id, "invalid", "Invalid preferences patch"));
        for (const auto& p : patch.getDynamicObject()->getProperties()) { if (p.name.toString() == "__proto__" || p.name.toString() == "constructor" || p.name.toString() == "prototype" || p.name.toString() == "editorFlags") return result(error(id, "invalid", "Use typed editor.setFlags for document flags")); }
        if (patch.hasProperty("sourcesLayout")) {
            const auto layout = prop(patch, "sourcesLayout");
            if (!layout.isString() || (layout.toString() != "rows" && layout.toString() != "strips"))
                return result(error(id, "invalid", "Invalid Sources layout preference"));
        }
        if (patch.hasProperty("updateCheckAuto") && !prop(patch, "updateCheckAuto").isBool())
            return result(error(id, "invalid", "updateCheckAuto must be a boolean"));
        if (patch.hasProperty("updateDismissedVersion")) {
            const auto dismissed = prop(patch, "updateDismissedVersion");
            if (!dismissed.isString() || dismissed.toString().length() > 32)
                return result(error(id, "invalid", "Invalid updateDismissedVersion preference"));
        }
        if (patch.hasProperty("irExportMode")) {
            const auto m = prop(patch, "irExportMode");
            if (!m.isString() || (m.toString() != "points" && m.toString() != "pointsByStem" && m.toString() != "stemMix"))
                return result(error(id, "invalid", "Invalid IR export mode preference"));
        }
        if (patch.hasProperty("irExportStem")) {
            const auto st = prop(patch, "irExportStem");
            if (!(st.isInt() || st.isInt64()) || (int)st < -1 || (int)st > 3)
                return result(error(id, "invalid", "Invalid IR export stem preference"));
        }
        if (!savePreferences(patch)) return result(error(id, "ioError", "Could not write preferences"));
        if (patch.hasProperty("updateCheckAuto") && (bool)prop(patch, "updateCheckAuto")) autoUpdateChecked = false;
        if (patch.hasProperty("ui") && uiSwitch) uiSwitch(prop(patch, "ui").toString() == "native");
        return array({ack(id), snapshot()});
    }
    if (op == "preset.list" || op == "catalogs.list") return array({ack(id), envelope("event", catalogs(id))});
    if (op == "source.loadDirectivityFile") {
        if (chooser) return result(error(id, "notReady", "A file chooser is already open"));
        const auto idxVar = prop(payload, "index");
        if (!idxVar.isInt() || (int)idxVar < 0 || (int)idxVar >= (int)proc.getSources().size()) return result(error(id, "invalid", "Invalid source index"));
        const int srcIndex = (int)idxVar;
        emitEvent(obj({{"event", "status.file"}, {"operation", op}, {"state", "choosing"}, {"message", "Choose a .verbdir directivity file"}}));
        chooser = std::make_unique<juce::FileChooser>("Load source directivity (.verbdir)", directivityInitialDir(true), "*.verbdir", true);
        const std::weak_ptr<int> weak = lifetime;
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this, weak, srcIndex, id, op](const juce::FileChooser& c) {
            if (weak.expired()) return;
            const auto file = c.getResult();
            if (file == juce::File()) {
                emitEvent(obj({{"event", "status.file"}, {"operation", op}, {"state", "cancelled"}, {"message", "File selection cancelled"}}));
            } else if (!file.existsAsFile() || file.getSize() <= 0 || file.getSize() > (int64_t)verb::kMaxVerbdirBytes) {
                if (emit) emit("verb.message", error(id, "invalid", "Directivity file must exist and be <= 64 KB"));
                emitEvent(obj({{"event", "status.file"}, {"operation", op}, {"state", "error"}, {"message", "Directivity file exceeds 64 KB or cannot be read"}}));
            } else {
                const auto text = file.loadFileAsString().toStdString();
                verb::DirectivityProfile parsed; std::string parseErr;
                if (!verb::parseVerbdir(text, parsed, parseErr)) {
                    if (emit) emit("verb.message", error(id, "invalid", "Invalid .verbdir file: " + juce::String(parseErr)));
                    emitEvent(obj({{"event", "status.file"}, {"operation", op}, {"state", "error"}, {"message", "Invalid .verbdir file"}}));
                } else {
                    const auto parent = file.getParentDirectory();
                    if (parent.isDirectory())
                        savePreferences(obj({{"lastDirectivityDir", parent.getFullPathName()}}));
                    const auto sources = proc.getSources();
                    const double curAmt = (srcIndex >= 0 && srcIndex < (int)sources.size()) ? sources[(size_t)srcIndex].instrumentAmount : 1.0;
                    const juce::String customName = parsed.name.empty() ? file.getFileNameWithoutExtension() : juce::String(parsed.name);
                    auto cmd = obj({{"schemaVersion", 1}, {"sessionId", sessionId}, {"kind", "command"}, {"requestId", id + "-apply"}, {"baseRevision", decimal(proc.getRevision())},
                        {"payload", obj({{"op", "source.setDirectivity"}, {"index", srcIndex}, {"instrument", "custom"}, {"amount", curAmt},
                            {"customData", juce::String(text)}, {"customName", customName.substring(0, 128)}, {"customPath", file.getFullPathName().substring(0, 512)}})}});
                    proc.getEditorSession().execute(cmd);
                    emitEvent(obj({{"event", "status.file"}, {"operation", op}, {"state", "done"}, {"message", "Loaded " + file.getFileName()}}));
                }
            }
            chooser.reset();
            publishSnapshot();
        });
        return array({ack(id), snapshot()});
    }
    if (op == "preset.save" || op == "preset.load" || op == "ir.export") {
        if (chooser) return result(error(id, "notReady", "A file chooser is already open"));
        if ((op == "preset.save" || op == "ir.export") && proc.isRoomLoadPending()) return result(error(id,"notReady","Wait for the room load"));
        if (op == "ir.export" && proc.getExportState() == 1) return result(error(id,"notReady","IR export is already running"));
        verbp::ExportIrOptions exportOpts;
        if (op == "ir.export") {
            if (payload.hasProperty("mode")) {
                const auto m = prop(payload, "mode");
                if (!m.isString()) return result(error(id, "invalid", "Invalid IR export mode"));
                const auto ms = m.toString();
                if (ms == "points") exportOpts.mode = verbp::ExportIrOptions::Mode::Points;
                else if (ms == "pointsByStem") exportOpts.mode = verbp::ExportIrOptions::Mode::PointsByStem;
                else if (ms == "stemMix") exportOpts.mode = verbp::ExportIrOptions::Mode::StemMix;
                else return result(error(id, "invalid", "Invalid IR export mode"));
            }
            if (payload.hasProperty("stem")) {
                const auto st = prop(payload, "stem");
                if (!(st.isInt() || st.isInt64()) || (int)st < -1 || (int)st > 3)
                    return result(error(id, "invalid", "Invalid IR export stem"));
                exportOpts.stem = (int)st;
            }
        }
        if (op == "preset.load" && prop(payload, "source").toString() == "builtin") {
            const auto rooms = verbp::builtinRooms(); const int index = (int)prop(payload, "id");
            if (index < 0 || index >= (int)rooms.size()) return result(error(id, "invalid", "Unknown built-in room"));
            const auto& r = rooms[(size_t)index]; if (!r.setup.empty()) proc.loadRoomWithSetup(r.text, r.name, r.setup, r.micPattern); else proc.loadSceneText(r.text, r.name, true);
        } else if (op == "preset.load" && prop(payload, "source").toString() == "user") {
            const auto wanted = prop(payload, "id").toString(); auto it = std::find_if(userRooms.begin(), userRooms.end(), [&](const juce::File& f) { return f.getFileName() == wanted; });
            if (it == userRooms.end()) return result(error(id, "invalid", "Unknown user preset")); loadFile(*it);
        } else fileCommand(payload, id, exportOpts);
        return array({ack(id), snapshot()});
    }
    if (op == "rt60.start") { if (proc.getTargetRT60State() == 1) return result(error(id, "notReady", "RT60 target worker is already running")); const double target = (double)prop(payload, "targetS"); if (!std::isfinite(target) || target <= 0 || target > 20) return result(error(id, "invalid", "Invalid RT60 target")); proc.startTargetRT60(target); return result(ack(id, "rt60")); }
    if (op == "rt60.cancel") { proc.cancelTargetRT60(); return result(ack(id)); }
    if (op == "analysis.start") { if (!proc.isWebSceneCurrent()) return result(error(id, "notReady", "Wait for current modeled geometry")); if (analysisRunning) return result(error(id, "notReady", "Analysis is running")); startAnalysis(payload); return result(ack(id, analysisId)); }
    if (op == "analysis.cancel") { analysisCancel = true; return result(ack(id)); }
    if (op == "reflections.query") {
        const auto source=prop(payload,"sourceIndex"), order=payload.getProperty("maxOrder",1), count=payload.getProperty("maxPaths",128);
        if (!source.isInt() || (int)source < 0 || (int)source >= (int)proc.getSources().size() || !order.isInt() || (int)order < 0 || (int)order > 1 || !count.isInt() || (int)count < 1 || (int)count > 256) return result(error(id,"invalid","Invalid reflection source/order/count"));
        pathsRequest = payload.clone(); pathsDirty = true; return array({ack(id), envelope("event", reflectionPaths(payload))}); }
    auto r = proc.getEditorSession().execute(message); juce::Array<juce::var> replies;
    if (r.ok || r.resync) clutterDirty = true;
    for (const auto& m : r.messages) replies.add(m);
    if (r.ok || r.resync) replies.add(snapshot()); // authoritative canonical state; includes list reindex/load/undo changes
    return replies;
}
void EditorBridge::suspend() { visible = false; visibleSinceMs = -1.0; proc.setWebMetersActive(false); parameters.endAll(); proc.getEditorSession().abortTransaction(); }
void EditorBridge::setPreferenceLocation(const juce::File& f) {
    preferenceLocation = f;
    if (f.existsAsFile()) {
        const auto p = juce::JSON::parse(f);
        if (p.isObject()) preferences = p;
    }
    if (f != juce::File())
        updater().setCacheFile(f.getSiblingFile("update-cache.json"), currentPluginVersion());
}
bool EditorBridge::savePreferences(const juce::var& patch) {
    auto next = preferences.clone();
    if (preferenceLocation.existsAsFile()) {
        auto saved = juce::JSON::parse(preferenceLocation);
        // Other open instances may have edited the same user preference file.
        if (saved.isObject()) next = std::move(saved);
    }
    auto* target = next.getDynamicObject();
    if (windowSizeChanged) {
        target->setProperty("windowWidth", prop(preferences, "windowWidth"));
        target->setProperty("windowHeight", prop(preferences, "windowHeight"));
    }
    for (const auto& entry : patch.getDynamicObject()->getProperties())
        target->setProperty(entry.name, entry.value.clone());
    if (preferenceLocation != juce::File()) {
        preferenceLocation.getParentDirectory().createDirectory();
        if (!preferenceLocation.replaceWithText(juce::JSON::toString(next))) return false;
    }
    preferences = std::move(next);
    windowSizeChanged = false;
    return true;
}
void EditorBridge::windowSize(int w, int h) {
    const auto width = std::clamp(w, 900, 2600), height = std::clamp(h, 600, 1800);
    if (preferredSize() == std::make_pair(width, height)) return;
    preferences.getDynamicObject()->setProperty("windowWidth", width);
    preferences.getDynamicObject()->setProperty("windowHeight", height);
    windowSizeChanged = true;
}
std::pair<int, int> EditorBridge::preferredSize() const { return {std::clamp((int)preferences.getProperty("windowWidth", 1280), 900, 2600), std::clamp((int)preferences.getProperty("windowHeight", 800), 600, 1800)}; }
juce::File EditorBridge::directivityInitialDir(bool createDefault) const {
    const auto saved = preferences.getProperty("lastDirectivityDir", juce::var()).toString().trim();
    if (saved.isNotEmpty()) {
        const juce::File dir(saved);
        if (dir.isDirectory()) return dir;
    }
    const auto def = profilesDir();
    if (createDefault) def.createDirectory();
    return def;
}

juce::var EditorBridge::catalogs(const juce::String& id) {
    juce::Array<juce::var> materials, rooms, users, directivityProfiles;
    for (const auto& m : verb::surfacePresets()) materials.add(materialJson(m));
    const auto builtins = verbp::builtinRooms(); for (size_t i = 0; i < builtins.size(); ++i) rooms.add(obj({{"id", (int)i}, {"name", juce::String(builtins[i].name)}}));
    for (const auto& dp : verb::builtinDirectivities()) {
        if (!dp) continue;
        directivityProfiles.add(obj({{"id", juce::String(dp->id)}, {"name", juce::String(dp->name)}, {"category", juce::String(dp->category)},
            {"license", juce::String(dp->license)}, {"attribution", juce::String(dp->attribution)}, {"isModel", dp->isModel},
            {"polarSlices", polarSlicesJson(*dp, 1.0)}}));
    }
    userRooms.clear();
    const auto dir = libraryDir();
    if (dir.isDirectory()) { for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "*.txt;*.verbroom")) { if (userRooms.size() >= 4096) break; userRooms.push_back(f); } }
    std::sort(userRooms.begin(), userRooms.end(), [](const juce::File& a, const juce::File& b) { return a.getFileName().compareIgnoreCase(b.getFileName()) < 0; });
    for (const auto& f : userRooms) users.add(obj({{"id", f.getFileName()}, {"name", f.getFileNameWithoutExtension()}, {"format", f.hasFileExtension("verbroom") ? "verbroom" : "txt"}}));
    return obj({{"event", "catalogs.list"}, {"requestId", id}, {"materials", materials}, {"builtinRooms", rooms}, {"userPresets", users}, {"directivityProfiles", directivityProfiles}});
}
bool EditorBridge::loadFile(const juce::File& f) {
    if (!f.existsAsFile() || f.getSize() > (16 << 20)) { if (emit) emit("verb.message", error({}, "ioError", "Preset does not exist or exceeds 16 MiB")); return false; }
    if (f.hasFileExtension("verbroom")) { juce::String why; if (!proc.loadRoomPresetText(f.loadFileAsString(), why)) { if (emit) emit("verb.message", error({}, "invalid", why)); return false; } }
    else if (f.hasFileExtension("txt")) {
        try { const auto text = f.loadFileAsString(); std::istringstream input(text.toStdString()); const auto parsed = verb::parseScene(input, f.getFileName().toStdString()); (void)parsed; proc.loadSceneText(text, f.getFileNameWithoutExtension(), true); }
        catch (const std::exception& e) { if (emit) emit("verb.message", error({}, "invalid", e.what())); return false; }
    } else { if (emit) emit("verb.message", error({}, "invalid", "Use .verbroom or .txt")); return false; }
    return true;
}
void EditorBridge::fileCommand(const juce::var& p, const juce::String& requestId, verbp::ExportIrOptions exportOpts) {
    if (chooser) { if (emit) emit("verb.message", error(requestId, "notReady", "A file chooser is already open")); return; }
    const auto op = prop(p, "op").toString(); const bool save = op == "preset.save", ir = op == "ir.export";
    emitEvent(obj({{"event","status.file"},{"operation",op},{"state","choosing"},{"message",save ? "Choose a room preset file to save" : ir ? "Choose an IR export folder" : "Choose a room preset to load"}}));
    libraryDir().createDirectory();
    const auto name = juce::File::createLegalFileName(p.getProperty("name", proc.getSceneName()).toString()).substring(0, 128);
    chooser = std::make_unique<juce::FileChooser>(save ? "Save full room preset (.verbroom)" : ir ? "Folder for impulse responses" : "Load room preset / geometry", save ? libraryDir().getChildFile(name + ".verbroom") : libraryDir(), ir ? "" : save ? "*.verbroom" : "*.verbroom;*.txt", true);
    const std::weak_ptr<int> weak = lifetime;
    const int flags = (save ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting : juce::FileBrowserComponent::openMode) | (ir ? juce::FileBrowserComponent::canSelectDirectories : juce::FileBrowserComponent::canSelectFiles);
    chooser->launchAsync(flags, [this, weak, op, requestId, exportOpts](const juce::FileChooser& c) {
        if (weak.expired()) return; const auto file = c.getResult();
        if (file == juce::File()) { emitEvent(obj({{"event","status.file"},{"operation",op},{"state","cancelled"},{"message","File selection cancelled"}})); }
        else if (op == "preset.save") {
            const auto target = file.withFileExtension("verbroom");
            const auto write = [this, weak, target, requestId, op] { if (weak.expired()) return; const bool ok = target.replaceWithText(proc.getRoomPresetText()); if (!ok && emit) emit("verb.message", error(requestId, "ioError", "Could not write full room preset")); emitEvent(obj({{"event","status.file"},{"operation",op},{"state",ok ? "done" : "error"},{"message",ok ? "Saved " + target.getFileName() : "Could not save room preset"}})); emitEvent(catalogs(requestId)); };
            // warnAboutOverwriting covers the selected file. An appended/changed extension has a
            // DIFFERENT target, so confirm that actual target too rather than bypassing the warning.
            if (target != file && target.existsAsFile()) juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::WarningIcon, "Replace room preset?", target.getFileName(), "Replace", "Cancel", nullptr,
                juce::ModalCallbackFunction::create([this, weak, write, op](int result) { if (weak.expired()) return; if (result == 1) write(); else emitEvent(obj({{"event","status.file"},{"operation",op},{"state","cancelled"},{"message","Save cancelled"}})); }));
            else write();
        }
        else if (op == "ir.export") { proc.startExportIR(file, exportOpts); emitEvent(obj({{"event","status.file"},{"operation",op},{"state","done"},{"message","IR export started"}})); }
        else { const bool ok = loadFile(file); emitEvent(obj({{"event","status.file"},{"operation",op},{"state",ok ? "loading" : "error"},{"message",ok ? "Loading " + file.getFileName() : "Could not load room preset"}})); }
        chooser.reset(); publishSnapshot(); emitEvent(catalogs(requestId));
    });
}
namespace {
// The engine uses -1 for "no measurable decay" (e.g. receiver outside the room). The v1 contract only allows >= 0, so the wire says 0 (= unknown) instead of failing validation.
template<class T> juce::var unknownAsZero(const T& v) { juce::Array<juce::var> a; for (auto x : v) a.add(juce::var(std::isfinite((double)x) && x > 0 ? (double)x : 0.)); return a; }
inline double wireRt60(double x) { return std::isfinite(x) && x > 0 ? x : 0.; }
template<class T> juce::var matrix(const T& v) { juce::Array<juce::var> a; for (const auto& row : v) a.add(numbers(row)); return a; }
}
void EditorBridge::tick(bool isVisible, double now) {
    jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
    if (!isVisible || !ready) { if (visible) suspend(); return; }
    if (!documentAvailable && proc.getLoadState() != 2) return;
    const bool resumed = !visible; visible = true;
    checkAnalysisRoom();
    if (resumed) { lastEvents.clear(); lastDiagnostics.reset(); lastMeterSent = -1e20; visibleSinceMs = now; }
    pollUpdateStatus(now);
    const auto wants = [&](const char* topic) { return std::find(topics.begin(), topics.end(), juce::String(topic)) != topics.end(); };
    proc.setWebMetersActive(wants("meters"));
    const bool paramChanged = parameters.changed();
    const bool sceneCurrent=proc.isWebSceneCurrent();
    if(sceneCurrent!=clutterSceneCurrentSeen){clutterSceneCurrentSeen=sceneCurrent;clutterDirty=true;}
    if (modelSeen != proc.getWebGeometrySerial()) { modelSeen = proc.getWebGeometrySerial(); pathsDirty = true; clutterDirty = true; }
    if (paramChanged || proc.apvts.getRawParameterValue("duck")->load()>0) { pathsDirty = true; if (emit) emit("verb.parameters", parameters.snapshot(tailCurrent)); }
    // A host channel-count / layout / sample-rate change alone (no scene edit) must reach the UI without reopening the window.
    if (resumed || sentRevision != proc.getRevision() || sentLoad != proc.getLoadSerial() || lastState != proc.getLoadState() || (documentAvailable && sentHost != hostSignature())) {
        if (!resumed && sentRevision != proc.getRevision()) {
            proc.getEditorSession().abortTransaction();
            emitEvent(obj({{"event", "resync.required"}, {"reason", "structuralChange"}, {"currentRevision", decimal(proc.getRevision())}}));
        }
        if (sentLoad != proc.getLoadSerial()) parameters.endAll();
        pathsDirty = true; clutterDirty = true; publishSnapshot();
    }
    if (wants("meters") && now - lastMeters >= 1000.0 / 30.0) {
        juce::Array<juce::var> outputs,rms,clips;const int count=std::min(verbp::kMaxReceivers,proc.hostOutputChannels());
        for(int ch=0;ch<count;++ch){outputs.add(proc.takeWebOutputPeak(ch));rms.add(lastAudioActivity>=0&&now-lastAudioActivity>250?0.f:proc.outputRms(ch));clips.add(proc.outputClipped(ch));}
        emitEvent(obj({{"event","meters.output"},{"seq",(int)(meterSeq++ & 0x7fffffff)},{"outputChannels",count},{"peaks",outputs},{"rms",rms},{"clips",clips},{"stemPeaks",stemMeterPeaks(proc, true)},{"stemChannelPeaks",stemMeterChannelPeaks(proc, true)}}));
        lastMeters = now; juce::Array<juce::var> peaks; const int n = proc.hostInputChannels(); for (int i = 0; i < n; ++i) peaks.add(proc.takeWebInputPeak(i));
        const bool audible = std::any_of(peaks.begin(), peaks.end(), [](const juce::var& p) { return (double)p > 1e-5; });
        if (audible || now - lastMeterSent >= 1000) { lastMeterSent = now; emitEvent(obj({{"event", "meters.input"}, {"seq", (int)(meterSeq++ & 0x7fffffff)}, {"hostInputChannels", n}, {"peaks", peaks}})); }
    }
    // Atomic/immutable processor publications; no engineLock on this timer.
    const bool previousTailCurrent = tailCurrent; tailCurrent = proc.isWebTailCurrent();
    const auto blocks=proc.webAudioBlockCount();
    if(lastAudioActivity<0 || blocks!=audioBlocksSeen){lastAudioActivity=now;audioBlocksSeen=blocks;}
    const bool audioActive=now-lastAudioActivity<750.;
    if(blocks!=cpuBlocksSeen){lastCpuBlockAt=now;cpuBlocksSeen=blocks;}
    const bool cpuActive=lastCpuBlockAt>=-1e10 && now-lastCpuBlockAt<750.;
    const auto cpuTel=proc.webCpuTelemetry();
    const int cpuBlockSize=cpuTel.blockSize>0?cpuTel.blockSize:256;
    const double cpuSr=cpuTel.sampleRate>0?cpuTel.sampleRate:48000.;
    const int cpuOverruns=(int)std::min<uint64_t>(cpuTel.overruns,0x7fffffff);
    const bool cpuMetaChanged=cachedCpu.isObject() && ((int)prop(cachedCpu,"overruns")!=cpuOverruns || (int)prop(cachedCpu,"blockSize")!=cpuBlockSize || std::abs((double)prop(cachedCpu,"sampleRate")-cpuSr)>0.5);
    if(!cachedCpu.isObject() || resumed || cpuActive!=lastCpuActive || cpuMetaChanged || (cpuActive && now-lastCpuSample>=400.)) {
        lastCpuActive=cpuActive; lastCpuSample=now;
        const double meanPct=cpuActive?std::round((double)cpuTel.meanRatio*100.0):0.0;
        const double worstPct=cpuActive?std::round((double)cpuTel.worstRatio*100.0):0.0;
        cachedCpu=obj({{"active",cpuActive},{"meanPercent",meanPct},{"worstPercent",worstPct},{"overruns",cpuOverruns},{"recentOverrun",cpuActive&&cpuTel.recentOverrun},{"blockSize",cpuBlockSize},{"sampleRate",cpuSr}});
    }
    // A stopped/suspended host cannot consume a ready convolver swap or send
    // requested decay to the engine. That is waiting for audio, not computing.
    const int loadState=proc.getLoadState();
    const auto motion = proc.webMotionTailState();
    const bool pending = motion == verb::Engine::MotionTailState::Off
        && (loadState==1 || (loadState==2 && (!proc.isWebSceneCurrent() || (audioActive&&!tailCurrent))));
    if (!pending) rebuildPendingSince = -1;
    else if (rebuildPendingSince < 0) rebuildPendingSince = now;
    if (emit && (resumed || previousTailCurrent != tailCurrent)) emit("verb.parameters", parameters.snapshot(tailCurrent));
    if (wants("status")) {
        auto statusPayload = obj({{"event", "status.load"}, {"state", proc.getLoadState()}, {"status", proc.getStatus()}, {"sceneSerial", decimal(proc.getSceneSerial())}, {"loadSerial", decimal(proc.getLoadSerial())}, {"tailCurrent", tailCurrent}, {"rebuilding", pending && now - rebuildPendingSince >= 150}, {"pathBakePercent",proc.pathBakePercent()}, {"pathBake",proc.pathBakeStatus()}, {"cpu", cachedCpu}});
        if (motion != verb::Engine::MotionTailState::Off)
            statusPayload.getDynamicObject()->setProperty("motionTail", motion == verb::Engine::MotionTailState::Ready ? "ready" : "preparing");
        if (proc.webAnyEndlessPathActive()) {
            const auto tr = proc.webTransportTelemetry();
            const bool trPlaying = audioActive && tr.playing;
            statusPayload.getDynamicObject()->setProperty("transport", obj({
                {"playing", trPlaying},
                {"samplePos", (juce::int64)(trPlaying ? tr.samplePos : 0)},
                {"timeSec", trPlaying && std::isfinite(tr.timeSec) ? tr.timeSec : 0.0},
                {"sampleRate", tr.sampleRate > 0.0 && std::isfinite(tr.sampleRate) ? tr.sampleRate : 48000.0}
            }));
        }
        if (audioActive && proc.webTransportTelemetry().playing) {
            const int sourceCount = static_cast<int>(proc.getSources().size());
            uint64_t rigMembers = 0;
            for (int source = 0; source < sourceCount; ++source) {
                const auto path = proc.getMovementPath(source);
                const int target = path.follow.target;
                if (path.enabled && target >= 0 && target < sourceCount && target != source)
                    rigMembers |= (uint64_t{1} << source) | (uint64_t{1} << target);
                else if (path.enabled && clientMinor >= 7 && target == verbp::kListener)
                    rigMembers |= uint64_t{1} << source;
            }
            if (rigMembers != 0) {
                juce::Array<juce::var> poses;
                for (int source = 0; source < sourceCount; ++source) {
                    if ((rigMembers & (uint64_t{1} << source)) == 0) continue;
                    const auto xyz = proc.livePosition(source);
                    poses.add(obj({{"source", source}, {"xyz", array({xyz[0], xyz[1], xyz[2]})}}));
                }
                statusPayload.getDynamicObject()->setProperty("rigPoses", poses);
            }
        }
        const int modCount = proc.webConfiguredModRouteCount();
        if (modCount > 0) {
            std::array<VerbProcessor::ModLiveSample, verbp::kMaxModRoutes> modSamples{};
            int liveCount = 0;
            const bool fresh = audioActive && proc.isCreativeMode() && proc.webModTelemetry(modSamples.data(), verbp::kMaxModRoutes, liveCount);
            juce::Array<juce::var> routeArr;
            const int nShow = std::min(modCount, verbp::kMaxModRoutes);
            for (int i = 0; i < nShow; ++i) {
                const auto& s = modSamples[(size_t)i];
                const bool act = fresh && s.active;
                auto ro = obj({
                    {"raw", act && std::isfinite(s.raw) ? (double)s.raw : 0.0},
                    {"value", act && std::isfinite(s.value) ? (double)s.value : 0.0},
                    {"active", act}
                });
                if (fresh && !s.audioTargetAvailable)
                    ro.getDynamicObject()->setProperty("audioTargetAvailable", false);
                // V04e: MIDI out indicator: send counter + last message [status, data1, data2] (only once something was sent).
                const uint32_t sent = proc.webMidiSendCount(i), last = proc.webMidiLastMessage(i);
                if (sent > 0 && (last >> 24) != 0)
                    ro.getDynamicObject()->setProperty("midi", obj({{"count", (juce::int64)sent},
                        {"last", array({(int)(last & 0xff), (int)((last >> 8) & 0xff), (int)((last >> 16) & 0xff)})}}));
                routeArr.add(ro);
            }
            statusPayload.getDynamicObject()->setProperty("modulation", obj({{"routes", routeArr}}));
        }
        // V04c: live zone occupancy (read-only telemetry; no parameter). Objects: 0..31 sources, 32 listener.
        {
            std::array<uint64_t, verbp::kMaxTriggerZones> masks{};
            int zCount = 0;
            if (audioActive && proc.webZoneTelemetry(masks, zCount) && zCount > 0) {
                const auto zl = proc.getTriggerZones();
                juce::Array<juce::var> occ;
                for (int i = 0; i < zCount && i < (int)zl.size(); ++i) {
                    juce::Array<juce::var> inside;
                    for (int o = 0; o <= verbp::kMaxSources; ++o) if (masks[(size_t)i] & ((uint64_t)1 << o)) inside.add(o);
                    occ.add(obj({{"id", zl[(size_t)i].id}, {"objects", inside}}));
                }
                statusPayload.getDynamicObject()->setProperty("zones", obj({{"occupancy", occ}}));
            }
        }
        if (clientMinor >= 6)
            statusPayload.getDynamicObject()->setProperty("sceneStates", sceneStatesStatusJson());
        emitEvent(statusPayload);
    }
    if (now - lastSlow >= 1000) {
        lastSlow = now;
        // Immutable scene-worker publications; neither meter nor curve polling takes engineLock.
        if (wants("status")) {
            emitEvent(obj({{"event", "status.export"}, {"state", proc.getExportState()}, {"message", proc.getExportMessage()}}));
            // Never acquire engineLock (held for the entire audio callback) from UI telemetry.
            // The loader already publishes this immutable diagnostic snapshot.
            std::array<double,3> estimate{{-1.,-1.,-1.}};
            if(const auto d=proc.getWebTailDiagnostics()){
                const auto& b=d->physicalRT60;estimate={{(b[0]+b[1])/2.,(b[2]+b[3]+b[4])/3.,(b[5]+b[6])/2.}};
            }
            const double achieved = proc.getTargetRT60Achieved(); emitEvent(obj({{"event", "status.rt60"}, {"state", proc.getTargetRT60State()}, {"achievedS", achieved >= 0 ? juce::var(achieved) : juce::var()}, {"estimate", obj({{"low", wireRt60(estimate[0])}, {"mid", wireRt60(estimate[1])}, {"high", wireRt60(estimate[2])}})}}));
        }
        if (wants("tail")) if (const auto d = proc.getWebTailDiagnostics(); d && d != lastDiagnostics) { lastDiagnostics = d; emitEvent(obj({{"event", "diagnostics.tail"}, {"tailRevision", decimal(++tailEventRevision)}, {"durationS", d->duration}, {"points", 256},
            {"rt60", unknownAsZero(d->rt60)}, {"physicalRT60", unknownAsZero(d->physicalRT60)}, {"reliableSeconds", numbers(d->reliableSeconds)}, {"active", numbers(d->active)}, {"multipliers", numbers(d->multipliers)},
            {"effectiveMultipliers", numbers(d->effectiveMultipliers)}, {"reshapeStatus", numbers(d->reshapeStatus)}, {"sourceEffectiveMultipliers", matrix(d->sourceEffectiveMultipliers)}, {"sourceReshapeStatus", matrix(d->sourceReshapeStatus)},
            {"decayDb", matrix(d->decayDb)}, {"physicalDecayDb", matrix(d->physicalDecayDb)}, {"raysUsed", d->raysUsed}, {"rayLimit", d->rayLimit}, {"baseRays", d->baseRays}, {"shared", d->shared}, {"adaptive", d->adaptive}, {"needsMoreRays", d->needsMoreRays}})); }
    }
    if (wants("analysis") && now - lastAnalysis >= 100) { lastAnalysis = now; pollAnalysis(); }
    if (analysisDescriptor.isObject() && !staleSent && (paramChanged || sentRevision != proc.getRevision() || analysisRevision != decimal(proc.getRevision()))) {
        if (analysisSignature(analysisSource) != resultSignature) { staleSent = true; emitEvent(obj({{"event", "analysis.stale"}, {"resultId", prop(analysisDescriptor, "resultId")}, {"stale", true}})); }
    }
    // Throttle, never debounce: APVTS already holds the live preview pose. This synchronous,
    // read-only message-thread query uses modeled geometry without an engine rebuild/engineLock.
    // Only a dirty bit is retained (latest pose wins); there are no queued ray jobs. At 30 Hz
    // polling a 60 ms minimum interval yields ~15 Hz, including one exact trailing result.
    if (pathsRequest.isObject() && pathsDirty && now - lastPaths >= 60) { pathsDirty = false; lastPaths = now; emitEvent(reflectionPaths(pathsRequest)); }
    // The engine's actual (seeded) clutter placement, from the same immutable modeled scene the audio engine uses.
    // Throttle placement independently of the acoustic rebuild (latest edit wins).
    if (clutterDirty && now - lastClutter >= 50) {
        clutterDirty = false; lastClutter = now; auto event = clutterObjects();
        const auto signature = juce::JSON::toString(obj({{"objects", prop(event, "objects")}, {"requested", prop(event, "requested")}, {"stale", prop(event, "stale")}, {"preview",prop(event,"preview")}}), true);
        if (signature != lastClutterSignature) { lastClutterSignature = signature; emitEvent(event); }
    }
}

juce::String EditorBridge::analysisSignature(int source) const {
    return decimal(proc.getRevision()) + ":" + juce::String(source) + ":" + juce::JSON::toString(prop(parameters.snapshot(tailCurrent), "values"), true);
}
void EditorBridge::checkAnalysisRoom() {
    const auto generation = proc.analysisRoomGeneration();
    if (generation == analysisRoomGeneration) return;
    analysisRoomGeneration = generation;
    analysisCancel = true;
    analysisId.clear(); // suppress a cancelled worker's late publication
    analysisDescriptor = juce::var(); analysisBinary.clear();
    for (auto& band : analysisBands) band.clear();
    resourceCache.clear(); resourceIds.clear();
    resultSignature.clear(); staleSent = false;
    { std::lock_guard<std::mutex> lock(analysisMutex); analysisPending.reset(); }
    emitEvent(obj({{"event", "analysis.cleared"}}));
}
void EditorBridge::startAnalysis(const juce::var& p) {
    if (analysisWorker.joinable()) analysisWorker.join();
    analysisSource = (int)prop(p, "source");
    auto scene = proc.getEnergyScene(analysisSource, true); const auto effective = prop(parameters.snapshot(tailCurrent), "effective");
    verb::EnergyMapOptions options;
    options.resolution = (int)prop(p, "resolution"); options.rays = (int)prop(p, "rays"); options.height = (double)prop(p, "heightM"); options.duration = (double)prop(p, "durationS"); options.components = 7; options.earlyDb = (double)prop(effective, "earlyDb"); options.tailDb = (double)prop(effective, "tailDb");
    analysisId = "energy-" + juce::String(++analysisCounter); analysisRevision = decimal(proc.getRevision()); analysisInputSignature = analysisSignature(analysisSource);
    analysisCancel = false; analysisProgress = 0; analysisRunning = true;
    { std::lock_guard<std::mutex> lock(analysisMutex); analysisPending.reset(); analysisError.clear(); }
    auto pool=proc.getAnalysisPool();
    analysisWorker = std::thread([this, scene = std::move(scene), options, pool] {
        verb::BakePool::lowerCurrentThread(true);
        std::shared_ptr<const verb::EnergyMap> result; juce::String why;
        try { result = std::make_shared<const verb::EnergyMap>(verb::analyzeEnergyMap(scene, options, [this] { return analysisCancel.load(); }, [this](double p) { analysisProgress = p; }, {pool,pool?pool->size():1})); }
        catch (const std::exception& e) { why = e.what(); }
        { std::lock_guard<std::mutex> lock(analysisMutex); analysisPending = std::move(result); analysisError = why; }
        analysisRunning = false;
    });
}
void EditorBridge::pollAnalysis() {
    if (analysisId.isEmpty()) return;
    if (analysisRunning) { emitEvent(obj({{"event", "analysis.progress"}, {"jobId", analysisId}, {"state", analysisCancel ? "cancelling" : "running"}, {"progress", analysisProgress.load()}})); return; }
    if (!analysisWorker.joinable()) return;
    analysisWorker.join(); std::shared_ptr<const verb::EnergyMap> result; juce::String why;
    { std::lock_guard<std::mutex> lock(analysisMutex); result = std::move(analysisPending); why = analysisError; }
    if (!result || analysisCancel) {
        emitEvent(obj({{"event", "analysis.result"}, {"jobId", analysisId}, {"outcome", analysisCancel ? "cancelled" : "error"}, {"message", why}})); return;
    }
    const auto& m = *result; const size_t n = m.cells.size(), mask = ((n + 31) / 32) * 4;
    analysisBinary.assign(mask + n * 84, std::byte{0}); for (auto& b : analysisBands) b.assign(mask + n * 4, std::byte{0});
    int valid = 0;
    for (size_t i = 0; i < n; ++i) {
        if (m.valid[i]) { ++valid; analysisBinary[i / 8] |= std::byte(1u << (i % 8)); for (auto& b : analysisBands) b[i / 8] |= std::byte(1u << (i % 8)); }
        const verb::BandEnergy* components[] = {&m.cells[i].direct, &m.cells[i].early, &m.cells[i].tail};
        for (int b = 0; b < 7; ++b) {
            float sum = 0;
            for (int c = 0; c < 3; ++c) {
                const float value = (float)(*components[c])[(size_t)b];
                std::memcpy(analysisBinary.data() + mask + (i * 21 + (size_t)c * 7 + b) * 4, &value, 4);
                if (m.options.components & (1 << c)) sum += value;
            }
            std::memcpy(analysisBands[(size_t)b].data() + mask + i * 4, &sum, 4);
        }
    }
    analysisDescriptor = obj({{"resultId", analysisId}, {"sceneRevision", analysisRevision}, {"nx", m.nx}, {"ny", m.ny}, {"x0", m.x0}, {"y0", m.y0}, {"dx", m.dx}, {"dy", m.dy}, {"heightM", m.options.height}, {"raysUsed", m.raysUsed}, {"validCells", valid},
        {"options", obj({{"source", analysisSource}, {"durationS", m.options.duration}, {"resolution", m.options.resolution}, {"rays", m.options.rays}, {"components", m.options.components}, {"earlyDb", m.options.earlyDb}, {"tailDb", m.options.tailDb}})},
        {"blob", obj({{"layoutVersion", 1}, {"fullUrl", "/analysis/" + analysisId + "/full.bin"}, {"bandUrlTemplate", "/analysis/" + analysisId + "/band/{band}.bin"}, {"maskByteLength", (int)mask}, {"fullByteLength", (int)analysisBinary.size()}})}});
    const auto prefix = "/analysis/" + analysisId;
    resourceCache[prefix + "/full.bin"] = analysisBinary;
    std::vector<std::byte> all(mask + n * 4, std::byte{0}); std::copy(analysisBinary.begin(), analysisBinary.begin() + mask, all.begin());
    for (size_t i = 0; i < n; ++i) { float mean = 0; for (const auto& b : analysisBands) { float value = 0; std::memcpy(&value, b.data() + mask + i * 4, 4); mean += value / 7.f; } std::memcpy(all.data() + mask + i * 4, &mean, 4); }
    resourceCache[prefix + "/band/all.bin"] = std::move(all);
    for (int b = 0; b < 7; ++b) resourceCache[prefix + "/band/" + juce::String(b) + ".bin"] = analysisBands[(size_t)b];
    resourceIds.push_back(analysisId);
    while (resourceIds.size() > 2) { const auto old = "/analysis/" + resourceIds.front() + "/"; for (auto it = resourceCache.begin(); it != resourceCache.end();) { if (it->first.startsWith(old)) it = resourceCache.erase(it); else ++it; } resourceIds.pop_front(); }
    resultSignature = analysisInputSignature; staleSent = false;
    emitEvent(obj({{"event", "analysis.result"}, {"jobId", analysisId}, {"outcome", "done"}, {"result", analysisDescriptor}}));
    if (analysisSignature(analysisSource) != resultSignature) { staleSent = true; emitEvent(obj({{"event", "analysis.stale"}, {"resultId", prop(analysisDescriptor, "resultId")}, {"stale", true}})); }
}
bool EditorBridge::resource(const juce::String& path, std::vector<std::byte>& bytes) const {
    const auto found = resourceCache.find(path);
    if (found == resourceCache.end()) return false;
    bytes = found->second; return true;
}

juce::var EditorBridge::reflectionPaths(const juce::var& request) {
    jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());
    const auto started = juce::Time::getMillisecondCounterHiRes();
    constexpr double budgetMs = 6.;
    bool truncated=false, timedOut=false;
    const auto stop=[&]{if(juce::Time::getMillisecondCounterHiRes()-started>=budgetMs)timedOut=true;return timedOut;};
    const int source=std::clamp((int)prop(request,"sourceIndex"),0,31);
    const int maxPaths=std::clamp((int)request.getProperty("maxPaths",128),1,256),maxOrder=std::clamp((int)request.getProperty("maxOrder",1),0,1);
    const auto scene=proc.getEnergyScene(source,true);
    juce::Array<juce::var> paths;
    const auto finitePoint=[](verb::Vec3 p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);};
    if(!scene.sources.empty()&&!scene.mats.empty()&&!stop()){
        const verb::Geo geo(scene);
        const double size=proc.webAppliedSize()*.01;
        const double top=scene.ceilMat<0?30.*size:scene.height,c=verb::speedOfSound(scene.tempC);
        verb::Vec3 receiver=verb::Vec3{proc.apvts.getRawParameterValue("lx")->load(),proc.apvts.getRawParameterValue("ly")->load(),std::clamp((double)proc.apvts.getRawParameterValue("lz")->load(),0.,top/size)}*size;
        const auto configs=proc.getSources();
        const auto lp=proc.getMovementPath(verbp::kListener);
        if(lp.enabled && lp.points.size()>=2){
            int driver=verbp::kListener;
            if(lp.group>=0)for(int d=0;d<(int)configs.size();++d){const auto sp=proc.getMovementPath(d);if(sp.enabled&&sp.points.size()>=2&&sp.group==lp.group){driver=d;break;}}
            verbp::CompiledPath clp;clp.build(lp);const auto q=clp.evaluate(proc.apvts.getRawParameterValue(VerbProcessor::pathParamId(driver))->load());receiver=verb::Vec3{q[0],q[1],std::clamp(q[2],0.,top/size)}*size;
        }
        const double earlyDb=proc.apvts.getRawParameterValue("mode")->load()>=.5f?proc.apvts.getRawParameterValue("early")->load():0.;
        std::vector<int> channels;
        for(const auto& pm:verbp::buildPoints(configs))if(pm.source==source)channels.push_back(pm.channel);
        std::vector<int> points;
        if(request.hasProperty("pointIndex"))points.push_back(std::clamp((int)prop(request,"pointIndex"),0,(int)scene.sources.size()-1));
        else for(int i=0;i<(int)scene.sources.size();++i)points.push_back(i);
        const auto add=[&](int pointIndex,const std::vector<verb::Vec3>& vertices,int order,int surf,const float* amp,bool transmitted,bool diffracted){
            if(stop())return;
            if(paths.size()>=maxPaths){truncated=true;return;}
            if(vertices.size()<2||!std::all_of(vertices.begin(),vertices.end(),finitePoint)){truncated=true;return;}
            double length=0;for(size_t i=1;i<vertices.size();++i)length+=verb::norm(vertices[i]-vertices[i-1]);
            if(!std::isfinite(length)||!std::isfinite(c)||c<=0){truncated=true;return;}
            if(length/c>=.75)return;
            const auto& src=scene.sources[(size_t)pointIndex];
            const auto direction=vertices[1]-src.pos;const double distance=verb::norm(direction);
            double sg[7];
            if (src.directivity != nullptr) {
                if (distance > 1e-9) verb::dirGainBands(src, direction * (1. / distance), sg);
                else for (int b = 0; b < 7; ++b) sg[b] = 1.;
            } else {
                const double directional=distance>1e-9?verb::dirGain(src,direction*(1./distance)):1.;
                for (int b = 0; b < 7; ++b) sg[b] = directional;
            }
            const double baseScale=1./std::max(.05,length)*(order?std::pow(10.,earlyDb/20.):1.);
            juce::Array<juce::var> energy;
            for(int band=0;band<7;++band){const double gain=sg[band]*baseScale;const double e=gain*gain*amp[band]*amp[band]*std::pow(10.,-verb::airAbsDbPerM(verb::kBandHz[band],scene.tempC,scene.humidity)*length/10.);if(!std::isfinite(e)||e<0){truncated=true;return;}energy.add(e);}
            juce::Array<juce::var> positions,surfaces;for(const auto& p:vertices)positions.add(array({p.x,p.y,p.z}));
            if(surf>=0){const char* kind=surf<geo.W?"wall":surf==geo.floorId()?"floor":"ceiling";int index=surf<geo.W?surf:0;
                if(geo.isPlate(surf)){const auto* pl=&geo.plate(surf);bool found=false;for(size_t i=0;i<scene.floorZones.size();++i)if(&scene.floorZones[i]==pl){kind="floorZone";index=(int)i;found=true;break;}if(!found)for(size_t i=0;i<scene.ceilZones.size();++i)if(&scene.ceilZones[i]==pl){kind="ceilingZone";index=(int)i;break;}}
                surfaces.add(obj({{"kind",kind},{"index",index}}));}
            paths.add(obj({{"sourceIndex",source},{"pointIndex",pointIndex},{"channelIndex",pointIndex<(int)channels.size()?channels[(size_t)pointIndex]:-1},{"receiverIndex",0},{"order",order},{"pointsM",positions},{"surfaces",surfaces},{"lengthM",length},{"delayS",length/c},{"bandEnergy",energy},{"occluded",false},{"transmitted",transmitted},{"diffracted",diffracted}}));
        };
        // Reserve the direct paths for ALL rendered points before any reflection
        // can consume the total cap. Sum and LFE follow buildPoints exactly.
        for(const int pi:points){if(stop())break;const auto& src=scene.sources[(size_t)pi];if(!finitePoint(src.pos)||!finitePoint(receiver)){truncated=true;continue;}
            float direct[7];std::fill_n(direct,7,1.f);
            const bool clear=verb::transmitLeg(geo,src.pos,receiver,-1,-1,direct),screened=direct[3]<.5f;
            if(clear){const bool transmission=std::any_of(direct,direct+7,[](float x){return x<.999999f;});if(scene.diffraction&&!stop())verb::litEdgeAttenuation(geo,src.pos,receiver,c,direct);add(pi,{src.pos,receiver},0,-1,direct,transmission,false);}
            if(scene.diffraction&&(!clear||screened)&&!stop()){
                verb::DiffPath dp;
                bool wall=boundedDiffractedPath(geo,src.pos,receiver,c,dp,clear,stop);
                verb::DiffPath plate;bool rim=verb::singleEdgePath(geo,src.pos,receiver,c,plate,-1,true);
                if(rim&&(!wall||plate.length<dp.length))dp=plate;
                if(wall||rim){
                    std::vector<verb::Vec3> vertices{src.pos,dp.first};
                    if(std::abs(dp.inner-verb::norm(dp.last-dp.first))>1e-6)truncated=true;
                    else{if(dp.inner>1e-6)vertices.push_back(dp.last);vertices.push_back(receiver);add(pi,vertices,0,-1,dp.amp,false,true);}
                }
            }
        }
        // Round-robin by surface keeps channel coverage balanced under the cap.
        if(maxOrder)for(int surf=0;surf<geo.nSurf()&&!stop();++surf)for(const int pi:points){
            if(stop()||paths.size()>=maxPaths){truncated=true;break;}
            if(surf==geo.ceilId()&&!geo.hasCeil)continue;
            const auto& src=scene.sources[(size_t)pi];const auto image=verb::mirror(geo,src.pos,surf);verb::Vec3 point;float amp[7];std::fill_n(amp,7,1.f);
            if(geo.separatedShell(src.pos,receiver,false))continue;
            if(!finitePoint(src.pos)||!finitePoint(image)||!finitePoint(receiver)) {truncated=true;continue;}
            if(!verb::crossSurfaceSoft(geo,receiver,image,surf,point,c,amp)||!finitePoint(point))continue;
            float softAmp[7];std::copy_n(amp,7,softAmp);
            if(stop())break;
            if(!verb::softReflectionLeg(geo,receiver,point,surf,-1,c,amp,1,src.pos)||!verb::softReflectionLeg(geo,point,src.pos,surf,-1,c,amp,2)||!verb::touchCross(geo,receiver,point,src.pos,amp))continue;
            const auto* material=geo.matAt(surf,point.x,point.y);if(!material)continue;
            bool transmission=false;for(int band=0;band<7;++band)transmission|=amp[band]<softAmp[band]*.999999f;
            verb::Vec3 hardPoint;const bool soft=!verb::crossSurface(geo,receiver,image,surf,hardPoint);
            for(int band=0;band<7;++band)amp[band]*=(float)std::sqrt(std::max(0.,verb::reflEnergy(*material,band)*(1-verb::scatterAt(*material,band))));
            add(pi,{src.pos,point,receiver},1,surf,amp,transmission,soft);
        }
    }
    return obj({{"event","diagnostics.paths"},{"revision",decimal(proc.getRevision())},{"sceneSerial",decimal(proc.getSceneSerial())},{"sourceIndex",source},{"pointCount",(int)scene.sources.size()},{"paths",paths},{"truncated",truncated||timedOut},{"stale",timedOut||proc.isRoomLoadPending()||!proc.isWebSceneCurrent()},{"budgetExceeded",timedOut},{"engineOrder",1},{"receiver","listener-centre"},{"queryTimeMs",juce::Time::getMillisecondCounterHiRes()-started}});
}

juce::var EditorBridge::clutterObjects() {
    // withClutter() appends its half-obstacles as the LAST walls, each with the material named "Clutter",
    // standing on the floor (z0 = 0) up to its own height. The modeled scene is immutable and shared with the engine.
    juce::Array<juce::var> objects; int requested = 0, seed = 0;
    auto modeled = proc.getWebModeledScene();
    bool early = false;
    if (modeled && proc.getLoadState() == 2 && !proc.isRoomLoadPending() && !proc.isWebSceneCurrent()) {
        auto raw = proc.getDisplayScene();
        verb::scaleRoomGeometry(raw,proc.webAppliedSize()*.01);
        // Engine::setScene retains its construction-time transducers. Reusing
        // those exact inputs also preserves minDist and RNG rejection order.
        raw.sources = modeled->sources; raw.receivers = modeled->receivers;
        modeled = std::make_shared<const verb::Scene>(verb::withClutter(verb::withRoughness(raw), 128));
        early = true;
    }
    if (modeled) {
        requested = modeled->clutter.count; seed = modeled->clutter.seed;
        const auto isClutter = [&](const verb::Wall& w) { return w.mat >= 0 && w.mat < (int)modeled->mats.size() && modeled->mats[(size_t)w.mat].name == "Clutter" && w.z0 == 0.; };
        size_t first = modeled->walls.size();
        while (first > 0 && (int)(modeled->walls.size() - first) < requested && isClutter(modeled->walls[first - 1])) --first;
        const double top = modeled->ceilMat < 0 ? 30. : modeled->height;
        for (size_t i = first; i < modeled->walls.size() && objects.size() < 1024; ++i) {
            const auto& w = modeled->walls[i];
            objects.add(obj({{"a", array({w.ax, w.ay})}, {"b", array({w.bx, w.by})}, {"z0", w.z0}, {"z1", std::min(w.z1, top)}}));
        }
    }
    return obj({{"event", "diagnostics.clutter"}, {"revision", decimal(proc.getRevision())}, {"sceneSerial", decimal(proc.getSceneSerial())}, {"requested", requested}, {"seed", seed}, {"objects", objects},
        {"stale", !early && (proc.isRoomLoadPending() || !proc.isWebSceneCurrent())}, {"source", "engine"}, {"preview", early}});
}

bool EditorBridge::isAllowedExternalUrl(const juce::String& url)
{
    if (!url.startsWith("https://") || url.length() > 512)
        return false;
    for (auto p = url.getCharPointer(); !p.isEmpty(); ++p)
    {
        const auto c = (unsigned int) *p;
        if (c <= 0x20u || c == 0x7fu || c == '\\' || c == '<' || c == '>' || c == '"' || c == '\'' || c == '`')
            return false;
    }
    const auto rest = url.substring(8);
    int sep = rest.length();
    for (const auto ch : { '/', '?', '#' })
    {
        const int idx = rest.indexOfChar(ch);
        if (idx >= 0 && idx < sep)
            sep = idx;
    }
    const auto host = rest.substring(0, sep);
    if (host.isEmpty())
        return false;
    for (const auto bad : { '@', ':', '[', ']', '%', ',', ';' })
        if (host.containsChar(bad))
            return false;
    const auto lower = host.toLowerCase();
    return lower == "ko-fi.com"
        || lower == "send.monobank.ua"
        || lower == "github.com"
        || lower == "bodzijun.github.io";
}

juce::String EditorBridge::currentPluginVersion()
{
    return juce::String(VERB_WEB_PLUGIN_VERSION);
}

UpdateCheckerEngine& EditorBridge::updater()
{
    return customUpdater != nullptr ? *customUpdater : sharedUpdater->engine;
}

const UpdateCheckerEngine& EditorBridge::updater() const
{
    return customUpdater != nullptr ? *customUpdater : sharedUpdater->engine;
}

void EditorBridge::setUpdateFetcher(UpdateFetcher fn)
{
    if (!customUpdater)
    {
        customUpdater = std::make_unique<UpdateCheckerEngine>();
        if (preferenceLocation != juce::File())
            customUpdater->setCacheFile(preferenceLocation.getSiblingFile("update-cache.json"), currentPluginVersion());
    }
    customUpdater->setFetcher(std::move(fn));
    autoUpdateChecked = false;
    lastUpdateGenSeen = 0;
}

void EditorBridge::setUpdateClock(UpdateClock fn)
{
    if (!customUpdater)
    {
        customUpdater = std::make_unique<UpdateCheckerEngine>();
        if (preferenceLocation != juce::File())
            customUpdater->setCacheFile(preferenceLocation.getSiblingFile("update-cache.json"), currentPluginVersion());
    }
    customUpdater->setClock(std::move(fn));
    autoUpdateChecked = false;
    lastUpdateGenSeen = 0;
}

void EditorBridge::setUpdateManifestUrl(const juce::String& url)
{
    if (!customUpdater)
    {
        customUpdater = std::make_unique<UpdateCheckerEngine>();
        if (preferenceLocation != juce::File())
            customUpdater->setCacheFile(preferenceLocation.getSiblingFile("update-cache.json"), currentPluginVersion());
    }
    customUpdater->setManifestUrl(url);
}

bool EditorBridge::isUpdateCheckInFlight() const
{
    return updater().isInFlight();
}

void EditorBridge::pollUpdateStatus(double nowMs)
{
    const bool autoEnabled = (bool)preferences.getProperty("updateCheckAuto", true);
    const bool allowAuto = autoEnabled && (preferenceLocation != juce::File() || customUpdater != nullptr);
    const double delayMs = customUpdater != nullptr ? 0.0 : 1500.0;
    if (!autoUpdateChecked && allowAuto && visibleSinceMs >= 0.0 && (nowMs - visibleSinceMs) >= delayMs)
    {
        autoUpdateChecked = true;
        updater().requestCheck(currentPluginVersion(), false);
    }
    const uint64_t gen = updater().generation();
    if (gen != lastUpdateGenSeen)
    {
        lastUpdateGenSeen = gen;
        emitEvent(updateStatusToEventJson(updater().status(currentPluginVersion())));
    }
}
} // namespace verbweb
