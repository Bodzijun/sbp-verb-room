// R070-C3b: Headless C++ contract 1.6 verification against real VerbProcessor, EditorSession and EditorBridge.
// Covers: capability scene.states (Preview), 6 sceneStates.* commands, 1-step Undo/Redo, C0 reasonCodes without
// scene corruption, audition host gesture + DAW state / .verbroom persistence, Keep I/O round-trip, pre-1.6 client
// gating, APVTS 283-descriptor isolation, and live/custom status.load.sceneStates schema validation.
#include <juce_audio_processors/juce_audio_processors.h>

#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include "../EditorBridge.h"
#include "../EditorSession.h"
#include "../PluginProcessor.h"
#include "../SceneCommands.h"
#include "../SceneStatesStatus.h"
#include "../WebContractDefaults.h"
#include "../../src/scene.hpp"

namespace {

int gPass = 0, gFail = 0;

void check(bool ok, const std::string& label) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", label.c_str());
    if (ok) ++gPass; else ++gFail;
}

bool approx(double a, double b, double tol = 1e-4) { return std::fabs(a - b) <= tol; }

bool waitReady(VerbProcessor& p, double seconds = 30.0) {
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    while ((juce::Time::getMillisecondCounterHiRes() - t0) < seconds * 1000.0) {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
        if (p.getLoadState() == 2) return true;
        if (p.getLoadState() == 3) return false;
    }
    return p.getLoadState() == 2;
}

juce::var J(const std::string& s) {
    juce::var v;
    const auto r = juce::JSON::parse(juce::String::fromUTF8(s.c_str()), v);
    jassert(r.wasOk());
    return v;
}

juce::var prop(const juce::var& v, const char* k) { return v.getProperty(k, {}); }

// Minimal Draft 2020-12 JSON Schema subset validator matching web-ui/schema/*.schema.json.
struct Schemas {
    std::map<std::string, juce::var> files;
    bool load(const juce::File& dir) {
        for (auto& f : dir.findChildFiles(juce::File::findFiles, false, "*.schema.json")) {
            juce::var v;
            if (juce::JSON::parse(f.loadFileAsString(), v).failed()) return false;
            files[f.getFileName().toStdString()] = v;
        }
        return !files.empty();
    }
    juce::var resolve(const std::string& ref, const std::string& curFile, std::string& fileOut) const {
        std::string file = curFile, ptr;
        const auto hash = ref.find('#');
        const std::string url = hash == std::string::npos ? ref : ref.substr(0, hash);
        if (hash != std::string::npos) ptr = ref.substr(hash + 1);
        if (!url.empty()) file = url.substr(url.find_last_of('/') + 1);
        fileOut = file;
        auto it = files.find(file);
        if (it == files.end()) return {};
        juce::var cur = it->second;
        std::stringstream ss(ptr);
        std::string seg;
        while (std::getline(ss, seg, '/')) {
            if (seg.empty()) continue;
            cur = cur.getProperty(juce::String(seg), {});
        }
        return cur;
    }
    static bool isObj(const juce::var& v) { return v.getDynamicObject() != nullptr; }
    static bool typeOk(const juce::String& t, const juce::var& v) {
        if (t == "object") return isObj(v);
        if (t == "array") return v.isArray();
        if (t == "string") return v.isString();
        if (t == "boolean") return v.isBool();
        if (t == "null") return v.isVoid();
        if (t == "number") return v.isInt() || v.isInt64() || v.isDouble();
        if (t == "integer") return v.isInt() || v.isInt64() || (v.isDouble() && std::floor((double)v) == (double)v);
        return true;
    }
    bool validate(const juce::var& sch, const juce::var& v, const std::string& file, std::string& err, const std::string& path = "$") const {
        if (sch.isBool()) { if (!(bool)sch) err = path + ": schema false"; return (bool)sch; }
        auto* o = sch.getDynamicObject();
        if (!o) return true;
        auto fail = [&](const std::string& m) { if (err.empty()) err = path + ": " + m; return false; };
        if (o->hasProperty("$ref")) {
            std::string f;
            const juce::var t = resolve(o->getProperty("$ref").toString().toStdString(), file, f);
            if (t.isVoid()) return fail("unresolved $ref " + o->getProperty("$ref").toString().toStdString());
            if (!validate(t, v, f, err, path)) return false;
        }
        if (o->hasProperty("type")) {
            const juce::var t = o->getProperty("type");
            bool any = false;
            if (t.isArray()) { for (auto& e : *t.getArray()) any |= typeOk(e.toString(), v); } else any = typeOk(t.toString(), v);
            if (!any) return fail("wrong type, expected " + juce::JSON::toString(t, true).toStdString());
        }
        if (o->hasProperty("const") && !(o->getProperty("const") == v)) return fail("const mismatch");
        if (o->hasProperty("enum")) {
            bool any = false;
            for (auto& e : *o->getProperty("enum").getArray()) any |= (e == v);
            if (!any) return fail("not in enum");
        }
        const bool num = v.isInt() || v.isInt64() || v.isDouble();
        if (num) {
            const double d = (double)v;
            if (o->hasProperty("minimum") && d < (double)o->getProperty("minimum")) return fail("below minimum");
            if (o->hasProperty("maximum") && d > (double)o->getProperty("maximum")) return fail("above maximum");
            if (o->hasProperty("exclusiveMinimum") && d <= (double)o->getProperty("exclusiveMinimum")) return fail("not above exclusiveMinimum");
        }
        if (v.isString()) {
            const int len = v.toString().length();
            if (o->hasProperty("minLength") && len < (int)o->getProperty("minLength")) return fail("string too short");
            if (o->hasProperty("maxLength") && len > (int)o->getProperty("maxLength")) return fail("string too long");
            if (o->hasProperty("pattern") && !std::regex_search(v.toString().toStdString(), std::regex(o->getProperty("pattern").toString().toStdString()))) return fail("pattern mismatch");
        }
        if (v.isArray()) {
            const int n = v.getArray()->size();
            if (o->hasProperty("minItems") && n < (int)o->getProperty("minItems")) return fail("too few items");
            if (o->hasProperty("maxItems") && n > (int)o->getProperty("maxItems")) return fail("too many items");
            if (o->hasProperty("items"))
                for (int i = 0; i < n; ++i) if (!validate(o->getProperty("items"), (*v.getArray())[i], file, err, path + "[" + std::to_string(i) + "]")) return false;
        }
        if (isObj(v)) {
            auto* io = v.getDynamicObject();
            if (o->hasProperty("required"))
                for (auto& r : *o->getProperty("required").getArray()) if (!io->hasProperty(juce::Identifier(r.toString()))) return fail("missing required " + r.toString().toStdString());
            const juce::var props = o->getProperty("properties");
            const juce::var pprops = o->getProperty("patternProperties");
            for (auto& nv : io->getProperties()) {
                const std::string keyName = nv.name.toString().toStdString();
                bool matched = false;
                if (isObj(props) && props.getDynamicObject()->hasProperty(nv.name)) {
                    matched = true;
                    if (!validate(props.getProperty(nv.name.toString(), juce::var()), nv.value, file, err, path + "/" + keyName)) return false;
                }
                if (isObj(pprops)) {
                    for (auto& pnv : pprops.getDynamicObject()->getProperties()) {
                        if (std::regex_search(keyName, std::regex(pnv.name.toString().toStdString()))) {
                            matched = true;
                            if (!validate(pnv.value, nv.value, file, err, path + "/" + keyName)) return false;
                        }
                    }
                }
                if (!matched && o->hasProperty("additionalProperties")) {
                    const juce::var ap = o->getProperty("additionalProperties");
                    if (ap.isBool() && !(bool)ap) return fail("unexpected property " + keyName);
                    if (isObj(ap) && !validate(ap, nv.value, file, err, path + "/" + keyName)) return false;
                }
            }
        }
        if (o->hasProperty("allOf"))
            for (auto& s : *o->getProperty("allOf").getArray()) if (!validate(s, v, file, err, path)) return false;
        if (o->hasProperty("anyOf")) {
            bool any = false;
            for (auto& s : *o->getProperty("anyOf").getArray()) { std::string e2; any |= validate(s, v, file, e2, path); }
            if (!any) return fail("matches no anyOf branch");
        }
        if (o->hasProperty("oneOf")) {
            int n = 0;
            for (auto& s : *o->getProperty("oneOf").getArray()) { std::string e2; n += validate(s, v, file, e2, path) ? 1 : 0; }
            if (n != 1) return fail("matches " + std::to_string(n) + " oneOf branches");
        }
        if (o->hasProperty("if")) {
            std::string e2;
            if (validate(o->getProperty("if"), v, file, e2, path)) { if (o->hasProperty("then") && !validate(o->getProperty("then"), v, file, err, path)) return false; }
            else if (o->hasProperty("else") && !validate(o->getProperty("else"), v, file, err, path)) return false;
        }
        return true;
    }
    bool validateEnvelope(const juce::var& env, std::string& err) const {
        auto it = files.find("envelope.schema.json");
        if (it == files.end()) { err = "envelope.schema.json not loaded"; return false; }
        return validate(it->second, env, "envelope.schema.json", err, "envelope");
    }
};

struct GestureSpy final : juce::AudioProcessorParameter::Listener {
    int begins = 0, ends = 0, changes = 0;
    float lastValue = -1.f;
    void reset() { begins = ends = changes = 0; lastValue = -1.f; }
    void parameterValueChanged(int, float v) override { ++changes; lastValue = v; }
    void parameterGestureChanged(int, bool starting) override { if (starting) ++begins; else ++ends; }
};

std::string makeBaseRoomText(int extraMaterials = 0) {
    std::ostringstream o;
    o << "sr 48000\nlength 1.0\nheight 3.0\norder 1\nrays 2000\nseed 11\n"
      << "material Plaster 0.04 0.05 0.06 0.07 0.08 0.09 0.10 0.1 0.2\n"
      << "material Carpet 0.05 0.10 0.25 0.45 0.65 0.70 0.70 0.2 0.6\n"
      << "material Wooden_door 0.14 0.10 0.06 0.08 0.10 0.10 0.10 0.1 0.3\n";
    for (int i = 0; i < extraMaterials; ++i)
        o << "material ExtraMat_" << i << " 0.2 0.2 0.2 0.2 0.2 0.2 0.2 0.1 0.3\n";
    o << "floor Carpet\nceiling Plaster\n"
      << "wall 0 0 6 0 Plaster\nwall 6 0 6 5 Plaster\nwall 6 5 0 5 Wooden_door\nwall 0 5 0 0 Plaster\n"
      << "listener 3 2.5 1.5 0\nsource S1 1.5 2.5 1.5 0 0 0 0\n"
      << "receiver L 2.91 2.5 1.5 55 0.5\nreceiver R 3.09 2.5 1.5 -55 0.5\n"
      << "#@verbroom-editor-v1 wall 2 \"Studio Door\" \"Studio_Door\" 0 0\n";
    return o.str();
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    juce::ScopedJuceInitialiser_GUI init;

    Schemas schemas;
    const bool loaded = schemas.load(juce::File("web-ui/schema"));
    check(loaded, "0: loaded web-ui/schema/*.schema.json");
    if (!loaded) return 1;

    auto proc = std::make_unique<VerbProcessor>();
    proc->setTailSettings({8000, false});
    proc->setPlayConfigDetails(2, 2, 48000.0, 256);
    proc->prepareToPlay(48000.0, 256);
    proc->loadSceneText(makeBaseRoomText(), "C3bDoorRoom", true);
    check(waitReady(*proc, 30.0), "0b: initial room ready");

    std::vector<juce::var> emitted;
    verbweb::EditorBridge bridge(*proc, [&](const juce::String& channel, const juce::var& msg) {
        if (channel == "verb.message") emitted.push_back(msg);
    });

    int reqSeq = 0;
    auto makeHello = [&](int minor = -1, const char* sid = "c3b-session") {
        auto* p = new juce::DynamicObject();
        p->setProperty("supportedVersions", juce::Array<juce::var>{1});
        p->setProperty("client", "r070-c3b-test");
        p->setProperty("ready", true);
        if (minor >= 0) p->setProperty("contractMinor", minor);
        auto* e = new juce::DynamicObject();
        e->setProperty("schemaVersion", 1);
        e->setProperty("sessionId", sid);
        e->setProperty("kind", "hello");
        e->setProperty("payload", juce::var(p));
        return juce::var(e);
    };
    auto sendCmd = [&](const std::string& payloadJson, const char* sid = "c3b-session", bool withBaseRev = true) {
        auto* e = new juce::DynamicObject();
        e->setProperty("schemaVersion", 1);
        e->setProperty("sessionId", sid);
        e->setProperty("kind", "command");
        e->setProperty("requestId", juce::String("req-") + juce::String(++reqSeq));
        if (withBaseRev) e->setProperty("baseRevision", juce::String(std::to_string(proc->getRevision())));
        e->setProperty("payload", J(payloadJson));
        juce::var env(e);
        return bridge.handle(env);
    };
    auto validateAll = [&](const juce::var& replies, const std::string& ctx) -> bool {
        if (!replies.isArray()) { check(false, ctx + ": reply not array"); return false; }
        for (const auto& m : *replies.getArray()) {
            std::string err;
            if (!schemas.validateEnvelope(m, err)) {
                check(false, ctx + ": schema violation: " + err);
                return false;
            }
        }
        return true;
    };

    // 1. Contract 1.6 hello, capabilities, 283 APVTS descriptors and Scene States status.
    std::printf("\n=== 1. Capabilities 1.6, APVTS isolation & state status ===\n");
    {
        const auto replies = bridge.handle(makeHello(6));
        check(validateAll(replies, "1a: hello 1.6 replies"), "1a: hello 1.6 replies schema-valid");
        const auto snap = replies[0];
        const auto pl = prop(snap, "payload");
        const auto caps = prop(pl, "capabilities");
        const auto feat = prop(prop(caps, "features"), "scene.states");
        const auto lim = prop(feat, "limits");
        check((int)prop(caps, "contractMinor") == 6 && prop(caps, "pluginVersion").toString() == "0.7.5",
              "1b: contractMinor == 6 and pluginVersion is 0.7.5");
        check((bool)prop(feat, "available") && prop(feat, "status").toString() == "preview"
              && (int)prop(lim, "axes") == 1 && (int)prop(lim, "keys") == 3
              && (int)prop(lim, "overrides") == 32 && (int)prop(lim, "stateMemoryMB") == 256,
              "1c: capabilities.features['scene.states'] reports Preview and exact 0.7 limits");

        const auto descs = prop(prop(prop(pl, "parameters"), "descriptors"), "parameters");
        const auto vals = prop(prop(pl, "parameters"), "values");
        bool noStInApvts = descs.isArray() && descs.getArray()->size() == 283;
        if (descs.isArray()) {
            for (const auto& d : *descs.getArray()) {
                const auto id = prop(d, "id").toString();
                if (id == "st1" || id == "st2" || id == "st3" || id == "st4") noStInApvts = false;
            }
        }
        for (const char* id : {"st1", "st2", "st3", "st4"})
            if (vals.hasProperty(id)) noStInApvts = false;
        check(noStInApvts, "1d: APVTS descriptors stay 283 and exclude st1..st4 from descriptors/values");

        const auto stVal = prop(pl, "sceneState");
        check(stVal.isObject() && prop(stVal, "values").isArray() && prop(stVal, "values").getArray()->size() == 4
              && prop(stVal, "effective").isArray() && prop(stVal, "effective").getArray()->size() == 4,
              "1e: snapshot carries separate top-level sceneState {values[4], effective[4]}");
        const auto ls = prop(prop(pl, "load"), "sceneStates");
        check(ls.isObject() && prop(ls, "phase").toString() == "ready"
              && prop(ls, "keys").isArray() && prop(ls, "keys").getArray()->isEmpty()
              && approx((double)prop(ls, "extraMemoryMB"), 0.0)
              && ls.hasProperty("x") && approx((double)prop(ls, "x"), 0.0)
              && ls.hasProperty("selectedKey") && prop(ls, "selectedKey").isVoid(),
              "1f: load.sceneStates reports ready, no keys, zero bank memory, x=0 and selectedKey=null without an axis");
        check(!prop(prop(prop(pl, "document"), "scene"), "stateAxes").isArray(),
              "1g: document.scene omits stateAxes when empty");
    }

    // 2. Structural commands = 1 Undo step + Redo + slew sync + state-only preset material retention
    std::printf("\n=== 2. sceneStates.* structural commands, 1-step Undo/Redo & slew sync ===\n");
    {
        auto& sess = proc->getEditorSession();
        const int d0 = sess.undoDepth();

        // 2a. setAxis
        auto rAxis = sendCmd(R"({"op":"sceneStates.setAxis","name":"Studio Door","interp":"smooth","minMs":85})");
        check(validateAll(rAxis, "2a setAxis") && prop(rAxis[0], "kind").toString() == "ack"
              && sess.undoDepth() == d0 + 1
              && proc->getDisplayScene().stateAxes.size() == 1
              && proc->getDisplayScene().stateAxes[0].keys.size() == 2
              && approx(proc->sceneStateSlewMs(0), 85.0, 0.01),
              "2a: sceneStates.setAxis creates axis 1 + 2 keys in 1 Undo step and syncs sceneStateSlewMs=85");

        // The edited document reaches the bridge before the loader publishes its new bank.
        const auto snapAfterAxis = prop(rAxis[rAxis.size() - 1], "payload");
        const auto pending = prop(prop(snapAfterAxis, "load"), "sceneStates");
        const auto pendingKeys = prop(pending, "keys");
        const auto phase = prop(pending, "phase").toString();
        check((phase == "preparing" || phase == "ready")
              && pendingKeys.isArray() && pendingKeys.size() == 2,
              "2b: status follows the newly created axis while its bank is prepared");

        // Undo / Redo setAxis
        check(sess.undo().ok && proc->getDisplayScene().stateAxes.empty() && approx(proc->sceneStateSlewMs(0), 50.0, 0.01),
              "2c: Undo setAxis removes axis and restores default slew 50 ms");
        check(sess.redo().ok && proc->getDisplayScene().stateAxes.size() == 1 && approx(proc->sceneStateSlewMs(0), 85.0, 0.01),
              "2d: Redo setAxis restores axis and slew 85 ms");

        // 2e. setOverride (group override using built-in preset name "Heavy_curtain" + material override by index)
        auto rOv1 = sendCmd(R"({"op":"sceneStates.setOverride","key":1,"target":{"group":"Studio_Door"},"material":"Heavy_curtain"})");
        check(validateAll(rOv1, "2e setOverride group") && prop(rOv1[0], "kind").toString() == "ack"
              && sess.undoDepth() == d0 + 2
              && proc->getDisplayScene().stateAxes[0].keys[1].overrides.size() == 1,
              "2e: sceneStates.setOverride (group -> preset name) succeeds in 1 Undo step and retains state-only material");

        auto rOv2 = sendCmd(R"({"op":"sceneStates.setOverride","key":1,"target":{"material":0},"material":1})");
        check(validateAll(rOv2, "2f setOverride mat") && prop(rOv2[0], "kind").toString() == "ack"
              && sess.undoDepth() == d0 + 3
              && proc->getDisplayScene().stateAxes[0].keys[1].overrides.size() == 2,
              "2f: sceneStates.setOverride (material index -> index) succeeds in 1 Undo step");

        // 2g. audition x=1.0 via host gesture, then addKey from:"current" copies key 1 overrides
        auto* st1 = proc->sceneStateParameter(0);
        GestureSpy spy;
        st1->addListener(&spy);
        const int depthBeforeAud = sess.undoDepth();
        const uint64_t sceneSerialBeforeAud = proc->getSceneSerial();
        auto rAud = sendCmd(R"({"op":"sceneStates.audition","x":1.0})", "c3b-session", false);
        st1->removeListener(&spy);
        check(validateAll(rAud, "2g audition") && prop(rAud[0], "kind").toString() == "ack"
              && spy.begins == 1 && spy.ends == 1 && spy.changes == 1
              && approx(proc->sceneStateValue(0), 1.0, 1e-4)
              && sess.undoDepth() == depthBeforeAud
              && proc->getSceneSerial() == sceneSerialBeforeAud,
              "2g: sceneStates.audition writes st1 via 1 host gesture without Undo step or geometry rebuild");

        auto rAdd = sendCmd(R"({"op":"sceneStates.addKey","pos":0.5,"name":"Half","from":"current"})");
        check(validateAll(rAdd, "2h addKey") && prop(rAdd[0], "kind").toString() == "ack"
              && (int)prop(prop(prop(rAdd[0], "payload"), "details"), "key") == 2
              && sess.undoDepth() == d0 + 4
              && proc->getDisplayScene().stateAxes[0].keys.size() == 3
              && proc->getDisplayScene().stateAxes[0].keys[1].index == 2
              && proc->getDisplayScene().stateAxes[0].keys[1].overrides.size() == 2,
              "2h: sceneStates.addKey from:current copies active key overrides and returns details.key=2 in 1 Undo step");

        // 2i. Clear 1 override with null on key 2
        auto rClr = sendCmd(R"({"op":"sceneStates.setOverride","key":2,"target":{"material":0},"material":null})");
        check(validateAll(rClr, "2i clearOverride") && prop(rClr[0], "kind").toString() == "ack"
              && sess.undoDepth() == d0 + 5
              && proc->getDisplayScene().stateAxes[0].keys[1].overrides.size() == 1,
              "2i: sceneStates.setOverride material:null removes override in 1 Undo step");

        // 2j. removeKey 2 = 1 Undo step + Redo
        auto rRmK = sendCmd(R"({"op":"sceneStates.removeKey","key":2})");
        check(validateAll(rRmK, "2j removeKey") && prop(rRmK[0], "kind").toString() == "ack"
              && sess.undoDepth() == d0 + 6
              && proc->getDisplayScene().stateAxes[0].keys.size() == 2,
              "2j: sceneStates.removeKey removes key 2 in 1 Undo step");
        check(sess.undo().ok && proc->getDisplayScene().stateAxes[0].keys.size() == 3,
              "2k: Undo removeKey restores key 2");
        check(sess.redo().ok && proc->getDisplayScene().stateAxes[0].keys.size() == 2,
              "2l: Redo removeKey removes key 2 again");

        // 2m. removeAxis = 1 Undo step + Undo restores full axis & overrides + Redo removes
        auto rRmAx = sendCmd(R"({"op":"sceneStates.removeAxis"})");
        check(validateAll(rRmAx, "2m removeAxis") && prop(rRmAx[0], "kind").toString() == "ack"
              && sess.undoDepth() == d0 + 7
              && proc->getDisplayScene().stateAxes.empty(),
              "2m: sceneStates.removeAxis clears all state axes in 1 Undo step");
        check(sess.undo().ok && proc->getDisplayScene().stateAxes.size() == 1
              && proc->getDisplayScene().stateAxes[0].keys[1].overrides.size() == 2,
              "2n: Undo removeAxis restores axis, keys, overrides and state-only materials by value");
        check(sess.redo().ok && proc->getDisplayScene().stateAxes.empty(),
              "2o: Redo removeAxis clears state axes again");
        check(sess.undo().ok && proc->getDisplayScene().stateAxes.size() == 1,
              "2p: Undo again leaves valid axis for error checks");
    }

    // 3. Validation errors with exact C0 reasonCodes without mutating scene/revision/history
    std::printf("\n=== 3. Validation errors with C0 reasonCodes (zero scene corruption) ===\n");
    {
        auto& sess = proc->getEditorSession();
        auto expectErr = [&](const std::string& json, const char* expCode, const char* expReason, const std::string& label) {
            const uint64_t revBefore = proc->getRevision();
            const int depthBefore = sess.undoDepth();
            const auto axesBefore = proc->getDisplayScene().stateAxes;
            const auto rep = sendCmd(json);
            const bool schemaOk = validateAll(rep, label);
            const auto pl = prop(rep[0], "payload");
            const bool ok = schemaOk
                && prop(rep[0], "kind").toString() == "error"
                && prop(pl, "code").toString() == expCode
                && prop(pl, "reasonCode").toString() == expReason
                && proc->getRevision() == revBefore
                && sess.undoDepth() == depthBefore
                && proc->getDisplayScene().stateAxes == axesBefore;
            check(ok, label);
        };

        expectErr(R"({"op":"sceneStates.setAxis","minMs":2500})", "invalid", "state-minms-out-of-range", "3a: minMs > 2000 -> state-minms-out-of-range");
        expectErr(R"({"op":"sceneStates.setAxis","interp":"cubic"})", "invalid", "state-invalid-interp", "3b: invalid interp -> state-invalid-interp");
        expectErr(R"({"op":"sceneStates.setAxis","name":"   "})", "invalid", "state-invalid-name", "3c: blank name -> state-invalid-name");
        expectErr(R"({"op":"sceneStates.removeKey","key":0})", "invalid", "state-base-key-immutable", "3d: removeKey 0 -> state-base-key-immutable");
        expectErr(R"({"op":"sceneStates.removeKey","key":1})", "invalid", "state-too-few-keys", "3e: removeKey leaving <2 keys -> state-too-few-keys");
        expectErr(R"({"op":"sceneStates.removeKey","key":2})", "invalid", "state-key-not-found", "3f: removeKey missing -> state-key-not-found");
        expectErr(R"({"op":"sceneStates.addKey","pos":1.0,"name":"Dup"})", "invalid", "state-key-pos-duplicate", "3g: duplicate pos -> state-key-pos-duplicate");
        expectErr(R"({"op":"sceneStates.addKey","pos":1.5,"name":"Hi"})", "invalid", "state-key-pos-out-of-range", "3h: pos > 1 -> state-key-pos-out-of-range");
        expectErr(R"({"op":"sceneStates.setOverride","key":0,"target":{"group":"Studio_Door"},"material":1})", "invalid", "state-base-key-override", "3i: override on key 0 -> state-base-key-override");
        expectErr(R"({"op":"sceneStates.setOverride","key":1,"target":{"group":"MissingGroup"},"material":1})", "invalid", "state-unknown-group", "3j: unknown group -> state-unknown-group");
        expectErr(R"({"op":"sceneStates.setOverride","key":1,"target":{"group":"Studio_Door"},"material":"NoSuchMat"})", "invalid", "state-unknown-material", "3k: unknown material -> state-unknown-material");

        // Fill 3rd key, then test 4th key -> budgetExceeded + state-key-limit
        check(prop(sendCmd(R"({"op":"sceneStates.addKey","pos":0.4,"name":"Mid","from":"base"})")[0], "kind").toString() == "ack",
              "3l: add 3rd key succeeds");
        expectErr(R"({"op":"sceneStates.addKey","pos":0.7,"name":"Fourth","from":"base"})", "budgetExceeded", "state-key-limit",
                  "3m: 4th key -> budgetExceeded + state-key-limit");

        // 32 vs 33 overrides limit on a room with 33 extra materials
        {
            auto limProc = std::make_unique<VerbProcessor>();
            limProc->setPlayConfigDetails(2, 2, 48000.0, 256);
            limProc->prepareToPlay(48000.0, 256);
            limProc->loadSceneText(makeBaseRoomText(33), "LimitRoom", true);
            check(waitReady(*limProc, 30.0), "3n: limit test room ready");
            verbweb::EditorBridge limBridge(*limProc);
            limBridge.handle(makeHello(6, "lim"));
            auto sendLim = [&](const std::string& p) {
                auto* e = new juce::DynamicObject();
                e->setProperty("schemaVersion", 1);
                e->setProperty("sessionId", "lim");
                e->setProperty("kind", "command");
                e->setProperty("requestId", juce::String("l-") + juce::String(++reqSeq));
                e->setProperty("baseRevision", juce::String(std::to_string(limProc->getRevision())));
                e->setProperty("payload", J(p));
                return limBridge.handle(juce::var(e));
            };
            check(prop(sendLim(R"({"op":"sceneStates.setAxis","name":"Many"})")[0], "kind").toString() == "ack", "3o: limit axis created");
            // Create 33 extra materials directly inside state-preserved scene via preset/material list?
            // Note: editScene runs compactMaterials(), so assign 33 walls or add 33 materials directly on scene before test:
            bool seeded = limProc->editScene([](verb::Scene& sc) {
                for (int i = 0; i < 33; ++i) {
                    verb::Material m = sc.mats[0];
                    m.name = "M_" + std::to_string(i);
                    sc.mats.push_back(m);
                    sc.walls.push_back(verb::Wall{0.1 + 0.05 * i, 0.1, 0.1 + 0.05 * i, 0.2, (int)sc.mats.size() - 1});
                }
            });
            check(seeded && limProc->getDisplayScene().mats.size() >= 36, "3p: seeded 33 distinct active materials");
            bool all32 = true;
            for (int i = 0; i < 32; ++i) {
                auto rep = sendLim(std::string(R"({"op":"sceneStates.setOverride","key":1,"target":{"material":)")
                                   + std::to_string(3 + i) + R"(},"material":0})");
                if (prop(rep[0], "kind").toString() != "ack") { all32 = false; break; }
            }
            check(all32 && limProc->getDisplayScene().stateAxes[0].keys[1].overrides.size() == 32,
                  "3q: 32 distinct overrides accepted on key 1");
            auto r33 = sendLim(R"({"op":"sceneStates.setOverride","key":1,"target":{"material":35},"material":0})");
            const auto pl33 = prop(r33[0], "payload");
            check(validateAll(r33, "3r override limit") && prop(r33[0], "kind").toString() == "error"
                  && prop(pl33, "code").toString() == "budgetExceeded"
                  && prop(pl33, "reasonCode").toString() == "state-override-limit"
                  && limProc->getDisplayScene().stateAxes[0].keys[1].overrides.size() == 32,
                  "3r: 33rd override rejected with budgetExceeded + state-override-limit without mutating scene");
        }
    }

    // 4. DAW state + .verbroom round-trip & Keep I/O (including audition st1 and sceneState modulation route)
    std::printf("\n=== 4. DAW state, .verbroom round-trip & Keep I/O ===\n");
    {
        // Set audition st1 = 0.65 and add both a local sourceGain route and a room-global sceneState route
        check(prop(sendCmd(R"({"op":"sceneStates.audition","x":0.65})", "c3b-session", false)[0], "kind").toString() == "ack",
              "4a: audition sets st1 = 0.65");
        auto rMod = sendCmd(R"({"op":"modulation.setRoutes","routes":[{"enabled":true,"object":0,"driver":"x","curve":{"inputRange":[0,6],"outputRange":[0,-12],"invert":false,"clamp":true,"nodes":[{"x":0,"y":0},{"x":1,"y":1}]},"targetObject":-1,"target":"sourceGain","attackMs":10,"releaseMs":50},{"enabled":true,"object":0,"driver":"x","curve":{"inputRange":[0,6],"outputRange":[0,1],"invert":false,"clamp":true,"nodes":[{"x":0,"y":0},{"x":1,"y":1}]},"targetObject":-1,"target":"sceneState","stateAxis":1,"attackMs":10,"releaseMs":50}]})");
        check(validateAll(rMod, "4b mod routes") && prop(rMod[0], "kind").toString() == "ack"
              && proc->getModulationRoutes().size() == 2,
              "4b: added local sourceGain and room-global sceneState modulation routes");
        check(waitReady(*proc, 30.0), "4c: processor settled before save");

        juce::MemoryBlock dawState;
        proc->getStateInformation(dawState);
        const juce::String verbroom = proc->getRoomPresetText();
        check(verbroom.isNotEmpty() && verbroom.contains("stateAxis 1") && verbroom.contains("SceneStateValues"),
              "4d: .verbroom contains stateAxis and SceneStateValues");

        // Mutate state away, then restore from DAW state
        check(prop(sendCmd(R"({"op":"sceneStates.removeAxis"})")[0], "kind").toString() == "ack", "4e: clear axis before DAW restore");
        check(prop(sendCmd(R"({"op":"sceneStates.audition","x":0.1})", "c3b-session", false)[0], "kind").toString() == "ack", "4f: move st1 to 0.1");
        proc->setStateInformation(dawState.getData(), (int)dawState.getSize());
        check(waitReady(*proc, 30.0)
              && proc->getDisplayScene().stateAxes.size() == 1
              && proc->getDisplayScene().stateAxes[0].keys.size() == 3
              && approx(proc->sceneStateValue(0), 0.65, 1e-3)
              && proc->getModulationRoutes().size() == 2
              && proc->getModulationRoutes()[1].target == verbp::ModTarget::SceneState,
              "4g: DAW state round-trip restores stateAxes, auditioned st1=0.65 and sceneState modulation route");

        // .verbroom reload with Keep I/O OFF
        check(prop(sendCmd(R"({"op":"sceneStates.removeAxis"})")[0], "kind").toString() == "ack", "4h: clear axis before .verbroom load");
        check(prop(sendCmd(R"({"op":"sceneStates.audition","x":0.0})", "c3b-session", false)[0], "kind").toString() == "ack", "4i: reset st1 to 0.0");
        proc->setKeepRoutingEnabled(false);
        juce::String err;
        check(proc->loadRoomPresetText(verbroom, err) && waitReady(*proc, 30.0)
              && proc->getDisplayScene().stateAxes.size() == 1
              && proc->getDisplayScene().stateAxes[0].keys.size() == 3
              && approx(proc->sceneStateValue(0), 0.65, 1e-3),
              "4j: .verbroom reload (Keep I/O OFF) restores stateAxes and st1=0.65");

        // .verbroom reload with Keep I/O ON: local has 2 sources + local sourceHighPass + local sceneState (different curve)
        check(prop(sendCmd(R"({"op":"source.add"})")[0], "kind").toString() == "ack" && proc->getSources().size() == 2,
              "4k: added 2nd local source for Keep I/O test");
        auto rLocalMod = sendCmd(R"({"op":"modulation.setRoutes","routes":[{"enabled":true,"object":0,"driver":"y","curve":{"inputRange":[0,5],"outputRange":[20,400],"invert":false,"clamp":true,"nodes":[{"x":0,"y":0},{"x":1,"y":1}]},"targetObject":-1,"target":"sourceHighPass","attackMs":10,"releaseMs":50},{"enabled":true,"object":1,"driver":"y","curve":{"inputRange":[0,5],"outputRange":[-0.5,0.5],"invert":false,"clamp":true,"nodes":[{"x":0,"y":0},{"x":1,"y":1}]},"targetObject":-1,"target":"sceneState","stateAxis":1,"attackMs":10,"releaseMs":50}]})");
        check(prop(rLocalMod[0], "kind").toString() == "ack", "4l: configured local routes before Keep I/O load");
        check(prop(sendCmd(R"({"op":"sceneStates.removeAxis"})")[0], "kind").toString() == "ack", "4m: cleared local axis before Keep I/O load");
        proc->setKeepRoutingEnabled(true);
        err.clear();
        check(proc->loadRoomPresetText(verbroom, err) && waitReady(*proc, 30.0), "4n: .verbroom reload with Keep I/O ON succeeded");
        const auto keptRoutes = proc->getModulationRoutes();
        check(proc->getSources().size() == 2
              && proc->getDisplayScene().stateAxes.size() == 1
              && keptRoutes.size() == 2
              && keptRoutes[0].target == verbp::ModTarget::SourceHighPass
              && keptRoutes[1].target == verbp::ModTarget::SceneState
              && keptRoutes[1].object == 0
              && keptRoutes[1].driver == verbp::ModDriver::X,
              "4o: Keep I/O preserves local 2 sources & sourceHighPass, loads room stateAxes & room-global sceneState route");
        proc->setKeepRoutingEnabled(false);
    }

    // 5. Pre-1.6 client compatibility (hello with contractMinor: 5)
    std::printf("\n=== 5. Pre-1.6 client (contractMinor: 5) gating ===\n");
    {
        const auto h5 = bridge.handle(makeHello(5, "legacy-15"));
        check(validateAll(h5, "5a hello 1.5"), "5a: hello contractMinor=5 replies schema-valid");
        const auto pl5 = prop(h5[0], "payload");
        const auto caps5 = prop(pl5, "capabilities");
        check((int)prop(caps5, "contractMinor") == 5
              && !prop(caps5, "features").hasProperty("scene.states")
              && !prop(prop(prop(pl5, "document"), "scene"), "stateAxes").isArray()
              && !pl5.hasProperty("sceneState")
              && !prop(pl5, "load").hasProperty("sceneStates"),
              "5b: pre-1.6 snapshot clamps contractMinor=5 and omits scene.states, stateAxes, sceneState, load.sceneStates");

        emitted.clear();
        sendCmd(R"({"op":"telemetry.subscribe","topics":["status"]})", "legacy-15");
        bridge.tick(true, 10000.0);
        bool sawStatusNoStates = false;
        for (const auto& m : emitted) {
            const auto p = prop(m, "payload");
            if (prop(p, "event").toString() == "status.load") {
                std::string serr;
                check(schemas.validateEnvelope(m, serr), "5c: pre-1.6 status.load schema-valid " + serr);
                sawStatusNoStates = !p.hasProperty("sceneStates");
            }
        }
        check(sawStatusNoStates, "5d: pre-1.6 status.load omits sceneStates");

        const auto axesBefore = proc->getDisplayScene().stateAxes;
        const auto eAxis = sendCmd(R"({"op":"sceneStates.setAxis","name":"Blocked"})", "legacy-15");
        const auto eAud = sendCmd(R"({"op":"sceneStates.audition","x":0.2})", "legacy-15", false);
        const auto eMod = sendCmd(R"({"op":"modulation.addRoute","route":{"object":0,"driver":"x","curve":{"inputRange":[0,6],"outputRange":[0,1],"nodes":[{"x":0,"y":0},{"x":1,"y":1}]},"targetObject":-1,"target":"sceneState","stateAxis":1}})", "legacy-15");
        check(validateAll(eAxis, "5e") && validateAll(eAud, "5f") && validateAll(eMod, "5g")
              && prop(prop(eAxis[0], "payload"), "code").toString() == "unsupported"
              && prop(prop(eAxis[0], "payload"), "reasonCode").toString() == "contract-minor-required"
              && prop(prop(eAud[0], "payload"), "code").toString() == "unsupported"
              && prop(prop(eAud[0], "payload"), "reasonCode").toString() == "contract-minor-required"
              && prop(prop(eMod[0], "payload"), "code").toString() == "unsupported"
              && prop(prop(eMod[0], "payload"), "reasonCode").toString() == "contract-minor-required"
              && proc->getDisplayScene().stateAxes == axesBefore,
              "5e: pre-1.6 client rejected on sceneStates.setAxis, audition and sceneState modulation with contract-minor-required");

        // Reconnect as 1.6 client
        const auto h6 = bridge.handle(makeHello(6, "modern-16"));
        check(validateAll(h6, "5h hello 1.6 reconnect")
              && (int)prop(prop(prop(h6[0], "payload"), "capabilities"), "contractMinor") == 6
              && (bool)prop(prop(prop(prop(h6[0], "payload"), "capabilities"), "features"), "scene.states").getProperty("available", false),
              "5f: reconnecting with contractMinor=6 restores scene.states capability");
    }

    // 6. Custom provider telemetry across all four phases.
    std::printf("\n=== 6. status.load.sceneStates custom provider (all 4 phases) ===\n");
    {
        sendCmd(R"({"op":"telemetry.subscribe","topics":["status"]})", "modern-16");
        int phaseIdx = 0;
        const verbp::SceneStatesPhase phases[] = {
            verbp::SceneStatesPhase::Preparing,
            verbp::SceneStatesPhase::Ready,
            verbp::SceneStatesPhase::Stale,
            verbp::SceneStatesPhase::Unavailable
        };
        bridge.setSceneStatesStatusProvider([&]() {
            verbp::SceneStatesStatus st;
            st.phase = phases[phaseIdx];
            st.motionTailFixed = true;
            st.bakePaused = (st.phase == verbp::SceneStatesPhase::Preparing);
            st.extraMemoryMB = 42.5;
            st.values = {0.65f, 0.f, 0.f, 0.f};
            st.effective = {0.80f, 0.f, 0.f, 0.f};
            if (st.phase == verbp::SceneStatesPhase::Unavailable) st.reasonCode = "state-memory-budget";
            if (st.phase == verbp::SceneStatesPhase::Ready) st.selectedKey = 1;
            st.keys.push_back({0, verbp::SceneStateKeyState::Ready, ""});
            st.keys.push_back({1, st.phase == verbp::SceneStatesPhase::Unavailable ? verbp::SceneStateKeyState::Error
                                : st.phase == verbp::SceneStatesPhase::Preparing ? verbp::SceneStateKeyState::Preparing
                                : st.phase == verbp::SceneStatesPhase::Stale ? verbp::SceneStateKeyState::Stale
                                : verbp::SceneStateKeyState::Ready,
                               st.phase == verbp::SceneStatesPhase::Unavailable ? "Memory budget 256 MB exceeded" : ""});
            return st;
        });

        bool allPhasesOk = true;
        for (phaseIdx = 0; phaseIdx < 4; ++phaseIdx) {
            emitted.clear();
            const auto snap = bridge.snapshot();
            std::string serr;
            if (!schemas.validateEnvelope(snap, serr)) { allPhasesOk = false; std::printf("  snap err: %s\n", serr.c_str()); }
            bridge.tick(true, 20000.0 + phaseIdx * 100.0);
            bool sawLoad = false;
            for (const auto& m : emitted) {
                const auto p = prop(m, "payload");
                if (prop(p, "event").toString() == "status.load") {
                    if (!schemas.validateEnvelope(m, serr)) { allPhasesOk = false; std::printf("  load err: %s\n", serr.c_str()); }
                    const auto ss = prop(p, "sceneStates");
                    if (prop(ss, "phase").toString() == verbp::sceneStatesPhaseName(phases[phaseIdx])
                        && (bool)prop(ss, "motionTailFixed")
                        && approx((double)prop(ss, "extraMemoryMB"), 42.5, 1e-3)
                        && approx((double)prop(ss, "x"), 0.80)
                        && (bool)prop(ss, "bakePaused") == (phaseIdx == 0)
                        && prop(ss, "reasonCode").toString() == (phaseIdx == 3 ? "state-memory-budget" : "")
                        && ss.hasProperty("selectedKey")
                        && (phaseIdx == 1 ? ((int)prop(ss, "selectedKey") == 1) : prop(ss, "selectedKey").isVoid()))
                        sawLoad = true;
                }
            }
            if (!sawLoad) allPhasesOk = false;
        }
        bridge.setSceneStatesStatusProvider({});
        check(allPhasesOk, "6a: all 4 status.load.sceneStates phases (preparing/ready/stale/unavailable) emit and validate cleanly");
    }

    // 7. The default provider reads the processor's actual bank, including sparse authored IDs.
    {
        const auto stateRoom = makeBaseRoomText() + R"(
#@verbroom-editor-v2 stateAxis 1 "Door" interp linear minMs 0
#@verbroom-editor-v2 stateKey 1 0 "Closed" pos 0
#@verbroom-editor-v2 stateKey 1 7 "Open" pos 1
#@verbroom-editor-v2 stateSet 1 7 group "Studio_Door" Plaster
)";
        proc->loadSceneText(stateRoom, "C1 live bank", true);
        check(waitReady(*proc), "7a: room with authored key ID 7 loads");
        proc->sceneStateParameter(0)->setValue(.82f);
        const auto waitForBank = [&](const auto& predicate) {
            juce::AudioBuffer<float> audio(2, 256);
            juce::MidiBuffer midi;
            const auto deadline = juce::Time::getMillisecondCounterHiRes() + 30000.;
            while (juce::Time::getMillisecondCounterHiRes() < deadline) {
                audio.clear();
                proc->processBlock(audio, midi);
                if (predicate(proc->sceneStateTailStatus())) return true;
                juce::MessageManager::getInstance()->runDispatchLoopUntil(4);
            }
            return false;
        };
        check(waitForBank([](const auto& s) {
            return s.phase == verb::StateTailPhase::Ready && s.keyCount == 2 && s.selectedKey == 7;
        }), "7b: the live bank selects authored key 7 at x=.82");

        const auto liveStatus = [&](double now) {
            emitted.clear();
            bridge.tick(true, now);
            for (const auto& envelope : emitted) {
                const auto payload = prop(envelope, "payload");
                if (prop(payload, "event").toString() != "status.load") continue;
                std::string error;
                if (!schemas.validateEnvelope(envelope, error)) {
                    std::printf("  live status schema error: %s\n", error.c_str());
                    return juce::var{};
                }
                return prop(payload, "sceneStates");
            }
            return juce::var{};
        };
        const auto snapshot = bridge.snapshot();
        std::string error;
        check(schemas.validateEnvelope(snapshot, error), "7c: snapshot validates with authored key ID 7");
        const auto playing = liveStatus(25000.);
        const auto keys = prop(playing, "keys");
        check(prop(playing, "phase").toString() == "ready" && approx((double)prop(playing, "x"), .82)
              && prop(playing, "x") == prop(playing, "effective")[0]
              && (double)prop(playing, "extraMemoryMB") > 0. && (bool)prop(playing, "bakePaused")
              && !(bool)prop(playing, "motionTailFixed") && keys.isArray() && keys.size() == 2
              && (int)prop(keys[1], "index") == 7 && prop(keys[1], "state").toString() == "ready"
              && playing.hasProperty("selectedKey") && (int)prop(playing, "selectedKey") == 7,
              "7d: live status.load carries x, selectedKey=7, ready keys, bank memory and Bake pause");

        proc->setMotionTailEnabled(true);
        check(waitForBank([](const auto& s) {
            return !s.tailFixedInMotion && s.phase == verb::StateTailPhase::Ready && s.selectedKey == 7
                && s.keys[0].ready && s.keys[1].ready;
        }), "7e: Motion publishes both key photos and keeps the authored selection");
        const auto moving = liveStatus(25100.);
        const auto movingKeys = prop(moving, "keys");
        check(!(bool)prop(moving, "motionTailFixed") && (bool)prop(moving, "bakePaused")
              && prop(moving, "reasonCode").toString().isEmpty()
              && movingKeys.isArray() && movingKeys.size() == 2
              && prop(movingKeys[0], "state").toString() == "ready"
              && prop(movingKeys[1], "state").toString() == "ready"
              && moving.hasProperty("selectedKey") && (int)prop(moving, "selectedKey") == 7,
              "7f: live status.load reports both Motion key photos using the existing schema");
    }

    // 8. R070-C3c: sceneStates.setKey (rename/reposition, base key 0 readonly, validation, Undo/Redo, .verbroom round-trip, selectedKey=null)
    std::printf("\n=== 8. R070-C3c sceneStates.setKey & selectedKey ===\n");
    {
        proc->setMotionTailEnabled(false);
        proc->loadSceneText(makeBaseRoomText(), "C3cSetKeyRoom", true);
        check(waitReady(*proc, 30.0), "8a: clean room loaded for C3c setKey tests");
        const auto h6 = bridge.handle(makeHello(6, "c3c-session"));
        check(validateAll(h6, "8a hello")
              && prop(prop(prop(h6[0], "payload"), "load"), "sceneStates").hasProperty("selectedKey")
              && prop(prop(prop(prop(h6[0], "payload"), "load"), "sceneStates"), "selectedKey").isVoid(),
              "8b: snapshot without states reports selectedKey=null");

        auto& sess = proc->getEditorSession();
        check(prop(sendCmd(R"({"op":"sceneStates.setAxis","name":"Door","interp":"linear","minMs":50})", "c3c-session")[0], "kind").toString() == "ack",
              "8c: created axis 1");
        check(prop(sendCmd(R"({"op":"sceneStates.setOverride","key":1,"target":{"group":"Studio_Door"},"material":"Heavy_curtain"})", "c3c-session")[0], "kind").toString() == "ack",
              "8d: added override on key 1");
        check(prop(sendCmd(R"({"op":"sceneStates.addKey","pos":0.5,"name":"Half","from":"base"})", "c3c-session")[0], "kind").toString() == "ack",
              "8e: added key 2 at 0.5");
        check(prop(sendCmd(R"({"op":"sceneStates.setOverride","key":2,"target":{"material":0},"material":1})", "c3c-session")[0], "kind").toString() == "ack",
              "8f: added override on key 2");

        const auto expectSetKeyErr = [&](const std::string& json, const char* expCode, const char* expReason, const std::string& label) {
            const auto axesBefore = proc->getDisplayScene().stateAxes;
            const auto revBefore = proc->getRevision();
            const int depthBefore = sess.undoDepth();
            const auto r = sendCmd(json, "c3c-session");
            const bool valid = validateAll(r, label);
            const auto pl = prop(r[0], "payload");
            const bool ok = valid
                && prop(r[0], "kind").toString() == "error"
                && prop(pl, "code").toString() == expCode
                && (expReason[0] == '\0' || prop(pl, "reasonCode").toString() == expReason)
                && proc->getDisplayScene().stateAxes == axesBefore
                && proc->getRevision() == revBefore
                && sess.undoDepth() == depthBefore;
            check(ok, label);
        };

        // Rejections (no scene/revision/undo mutation)
        expectSetKeyErr(R"({"op":"sceneStates.setKey","key":0,"name":"RenamedBase"})", "invalid", "state-base-key-readonly",
                        "8g: setKey key 0 rename -> state-base-key-readonly");
        expectSetKeyErr(R"({"op":"sceneStates.setKey","key":0,"pos":0.2})", "invalid", "state-base-key-readonly",
                        "8h: setKey key 0 move -> state-base-key-readonly");
        expectSetKeyErr(R"({"op":"sceneStates.setKey","key":1,"pos":0.5})", "invalid", "state-key-pos-duplicate",
                        "8i: setKey duplicate pos -> state-key-pos-duplicate");
        expectSetKeyErr(R"({"op":"sceneStates.setKey","key":1,"pos":0.0000001})", "invalid", "state-key-pos-duplicate",
                        "8j: setKey within eps of key 0 -> state-key-pos-duplicate");
        expectSetKeyErr(R"({"op":"sceneStates.setKey","key":1,"pos":0.0})", "invalid", "state-key-pos-out-of-range",
                        "8k: setKey pos=0 -> state-key-pos-out-of-range");
        expectSetKeyErr(R"({"op":"sceneStates.setKey","key":1,"pos":1.2})", "invalid", "state-key-pos-out-of-range",
                        "8l: setKey pos>1 -> state-key-pos-out-of-range");
        expectSetKeyErr(R"({"op":"sceneStates.setKey","key":1,"name":"   "})", "invalid", "state-invalid-name",
                        "8m: setKey empty/blank name -> state-invalid-name");
        expectSetKeyErr(R"({"op":"sceneStates.setKey","key":1})", "invalid", "",
                        "8n: setKey with neither name nor pos rejected");
        expectSetKeyErr(R"({"op":"sceneStates.setKey","key":99,"name":"Missing"})", "invalid", "state-key-not-found",
                        "8o: setKey unknown key -> state-key-not-found");
        expectSetKeyErr(R"({"op":"sceneStates.setKey","axis":2,"key":1,"name":"BadAxis"})", "budgetExceeded", "state-axis-limit",
                        "8p: setKey axis=2 -> state-axis-limit");

        // Success: rename + reposition key 1 from 1.0 -> 0.25 (re-sorts ahead of key 2 @ 0.5, preserves overrides, 1 Undo step)
        const int depthBeforeEdit = sess.undoDepth();
        const auto rEdit = sendCmd(R"({"op":"sceneStates.setKey","axis":1,"key":1,"name":"Open Door","pos":0.25})", "c3c-session");
        const auto sceneAfter = proc->getDisplayScene();
        const auto& keysAfter = sceneAfter.stateAxes[0].keys;
        check(validateAll(rEdit, "8q setKey")
              && prop(rEdit[0], "kind").toString() == "ack"
              && sess.undoDepth() == depthBeforeEdit + 1
              && sess.undoLabel() == "Edit scene state key"
              && keysAfter.size() == 3
              && keysAfter[0].index == 0 && approx(keysAfter[0].pos, 0.0)
              && keysAfter[1].index == 1 && keysAfter[1].name == "Open Door" && approx(keysAfter[1].pos, 0.25)
              && keysAfter[1].overrides.size() == 1 && keysAfter[1].overrides[0].targetGroup == "Studio_Door"
              && keysAfter[2].index == 2 && keysAfter[2].name == "Half" && approx(keysAfter[2].pos, 0.5)
              && keysAfter[2].overrides.size() == 1,
              "8q: setKey renames, repositions, re-sorts keys, preserves overrides in 1 Undo step ('Edit scene state key')");

        // Undo / Redo in 1 step
        check(sess.undo().ok
              && proc->getDisplayScene().stateAxes[0].keys[1].index == 2
              && proc->getDisplayScene().stateAxes[0].keys[2].index == 1
              && proc->getDisplayScene().stateAxes[0].keys[2].name == "State 2"
              && approx(proc->getDisplayScene().stateAxes[0].keys[2].pos, 1.0)
              && proc->getDisplayScene().stateAxes[0].keys[2].overrides.size() == 1,
              "8r: Undo setKey restores previous name, pos, order and overrides in 1 step");
        check(sess.redo().ok
              && proc->getDisplayScene().stateAxes[0].keys[1].index == 1
              && proc->getDisplayScene().stateAxes[0].keys[1].name == "Open Door"
              && approx(proc->getDisplayScene().stateAxes[0].keys[1].pos, 0.25)
              && proc->getDisplayScene().stateAxes[0].keys[1].overrides.size() == 1,
              "8s: Redo setKey re-applies name, pos, order and overrides in 1 step");

        // .verbroom save & reload round-trip preserves setKey edits
        const juce::String verbroom = proc->getRoomPresetText();
        proc->loadSceneText(makeBaseRoomText(), "BlankBeforeReload", true);
        check(waitReady(*proc, 30.0), "8t: reset to blank room before .verbroom reload");
        juce::String err;
        check(proc->loadRoomPresetText(verbroom, err) && waitReady(*proc, 30.0), "8u: .verbroom reload succeeded (" + err.toStdString() + ")");
        const auto reloadedScene = proc->getDisplayScene();
        const auto& reloadedAxes = reloadedScene.stateAxes;
        check(reloadedAxes.size() == 1
              && reloadedAxes[0].keys.size() == 3
              && reloadedAxes[0].keys[1].index == 1
              && reloadedAxes[0].keys[1].name == "Open Door"
              && approx(reloadedAxes[0].keys[1].pos, 0.25)
              && reloadedAxes[0].keys[1].overrides.size() == 1
              && reloadedAxes[0].keys[1].overrides[0].targetGroup == "Studio_Door"
              && reloadedAxes[0].keys[2].index == 2
              && approx(reloadedAxes[0].keys[2].pos, 0.5),
              "8v: .verbroom round-trip preserves setKey name, pos, sorted order and overrides");

        // Pre-1.6 client rejected on setKey without mutating scene
        const auto h5 = bridge.handle(makeHello(5, "legacy-c3c"));
        const auto eOld = sendCmd(R"({"op":"sceneStates.setKey","key":1,"name":"Blocked"})", "legacy-c3c");
        check(validateAll(h5, "8w hello 1.5") && validateAll(eOld, "8w err")
              && prop(eOld[0], "kind").toString() == "error"
              && prop(prop(eOld[0], "payload"), "code").toString() == "unsupported"
              && prop(prop(eOld[0], "payload"), "reasonCode").toString() == "contract-minor-required"
              && proc->getDisplayScene().stateAxes[0].keys[1].name == "Open Door",
              "8w: pre-1.6 client rejected on sceneStates.setKey with contract-minor-required");
    }

    // 9. R070-C5b: sparse key IDs > 2 (e.g. 7 and 42) accepted by schema and executed for setOverride & removeKey
    std::printf("\n=== 9. R070-C5b sparse key IDs > 2 for removeKey & setOverride ===\n");
    {
        const auto sparseRoom = makeBaseRoomText() + R"(
#@verbroom-editor-v2 stateAxis 1 "SparseDoor" interp linear minMs 50
#@verbroom-editor-v2 stateKey 1 0 "Closed" pos 0
#@verbroom-editor-v2 stateKey 1 7 "Mid" pos 0.5
#@verbroom-editor-v2 stateKey 1 42 "Open" pos 1
#@verbroom-editor-v2 stateSet 1 42 group "Studio_Door" Plaster
)";
        proc->loadSceneText(sparseRoom, "C5bSparseKeys", true);
        check(waitReady(*proc, 30.0), "9a: room with authored sparse keys 0, 7, 42 loads");
        const auto h6 = bridge.handle(makeHello(6, "c5b-sparse"));
        check(validateAll(h6, "9a hello 1.6"), "9b: hello 1.6 snapshot with sparse keys 7 and 42 validates");

        auto sendValidated = [&](const std::string& payloadJson, const std::string& label) {
            auto* e = new juce::DynamicObject();
            e->setProperty("schemaVersion", 1);
            e->setProperty("sessionId", "c5b-sparse");
            e->setProperty("kind", "command");
            e->setProperty("requestId", juce::String("c5b-") + juce::String(++reqSeq));
            e->setProperty("baseRevision", juce::String(std::to_string(proc->getRevision())));
            e->setProperty("payload", J(payloadJson));
            juce::var env(e);
            std::string reqErr;
            const bool reqValid = schemas.validateEnvelope(env, reqErr);
            check(reqValid, label + " request envelope schema-valid" + (reqValid ? "" : (": " + reqErr)));
            return bridge.handle(env);
        };

        auto& sess = proc->getEditorSession();
        const int depth0 = sess.undoDepth();

        // 9c. setOverride on key 7 (group -> Open)
        const auto rOv7 = sendValidated(
            R"({"op":"sceneStates.setOverride","key":7,"target":{"group":"Studio_Door"},"material":"Open"})",
            "9c setOverride key=7");
        const auto sceneAfterOv7 = proc->getDisplayScene();
        const auto& keysAfterOv7 = sceneAfterOv7.stateAxes[0].keys;
        auto it7 = std::find_if(keysAfterOv7.begin(), keysAfterOv7.end(), [](const verb::StateKey& k) { return k.index == 7; });
        check(validateAll(rOv7, "9c reply") && prop(rOv7[0], "kind").toString() == "ack"
              && sess.undoDepth() == depth0 + 1
              && it7 != keysAfterOv7.end() && it7->overrides.size() == 1
              && it7->overrides[0].targetGroup == "Studio_Door"
              && sceneAfterOv7.mats[(size_t)it7->overrides[0].mat].name == "Open",
              "9c: sceneStates.setOverride with key=7 applies Open override in 1 Undo step");

        // 9d. setOverride on key 42 (> 16, testing removal of old C++ ceiling 16 as well)
        const auto rOv42 = sendValidated(
            R"({"op":"sceneStates.setOverride","key":42,"target":{"group":"Studio_Door"},"material":"Heavy_curtain"})",
            "9d setOverride key=42");
        const auto sceneAfterOv42 = proc->getDisplayScene();
        const auto& keysAfterOv42 = sceneAfterOv42.stateAxes[0].keys;
        auto it42 = std::find_if(keysAfterOv42.begin(), keysAfterOv42.end(), [](const verb::StateKey& k) { return k.index == 42; });
        check(validateAll(rOv42, "9d reply") && prop(rOv42[0], "kind").toString() == "ack"
              && it42 != keysAfterOv42.end() && it42->overrides.size() == 1
              && sceneAfterOv42.mats[(size_t)it42->overrides[0].mat].name == "Heavy_curtain",
              "9d: sceneStates.setOverride with key=42 (>16) updates override cleanly");

        // 9e. clear override on key 7 (material: null)
        const auto rClr7 = sendValidated(
            R"({"op":"sceneStates.setOverride","key":7,"target":{"group":"Studio_Door"},"material":null})",
            "9e clearOverride key=7");
        const auto sceneAfterClr7 = proc->getDisplayScene();
        const auto& keysAfterClr7 = sceneAfterClr7.stateAxes[0].keys;
        auto it7Clr = std::find_if(keysAfterClr7.begin(), keysAfterClr7.end(), [](const verb::StateKey& k) { return k.index == 7; });
        check(validateAll(rClr7, "9e reply") && prop(rClr7[0], "kind").toString() == "ack"
              && it7Clr != keysAfterClr7.end() && it7Clr->overrides.empty(),
              "9e: sceneStates.setOverride material:null on key=7 clears override");

        // 9f. removeKey on key 7 (leaves keys 0 and 42) + Undo/Redo
        const auto rRm7 = sendValidated(R"({"op":"sceneStates.removeKey","key":7})", "9f removeKey key=7");
        const auto sceneAfterRm7 = proc->getDisplayScene();
        const auto& keysAfterRm7 = sceneAfterRm7.stateAxes[0].keys;
        check(validateAll(rRm7, "9f reply") && prop(rRm7[0], "kind").toString() == "ack"
              && keysAfterRm7.size() == 2
              && keysAfterRm7[0].index == 0 && keysAfterRm7[1].index == 42,
              "9f: sceneStates.removeKey with key=7 removes key 7 and leaves keys 0 and 42");
        check(sess.undo().ok && proc->getDisplayScene().stateAxes[0].keys.size() == 3,
              "9g: Undo removeKey key=7 restores key 7");
        check(sess.redo().ok && proc->getDisplayScene().stateAxes[0].keys.size() == 2,
              "9h: Redo removeKey key=7 removes key 7 again");
    }

    std::printf("\nr070_c3b_contract: %d PASS, %d FAIL\n", gPass, gFail);
    return gFail ? 1 : 0;
}
