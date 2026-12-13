#pragma once
// R070-C3a tests:
// 1. Host parameter layout & named constants (0..282 APVTS, 283..298 Mod Out, 299..302 st1..st4, 303 total processor;
//    WebParameterBindings stays at 283 APVTS descriptors without mo1..mo16 or st1..st4).
// 2. State persistence: DAW state and .verbroom format 2 round-trip for st1..st4, omitted when all 0,
//    legacy states/presets without SceneStateValues reset st1..st4 to 0, Keep I/O imports st1 as room parameter.
// 3. Modulation target `sceneState` (stateAxis = 1, delta -1..+1, clamp after sum, Creative-only with smooth return
//    in Physical while host parameter continues acting, slew minMs, modTargetIsRoomGlobal / Keep I/O, unknown-target skip).
// 4. Undo KeyType::SceneStates (diffModels / EditorSession::applyEdit / undo / redo, material-by-value survival across
//    compactMaterials, geometryEpoch bump; st1..st4 edits are NOT Undo events and do NOT bump geometryEpoch).
// 5. Zero audio impact (bit-identical impulse with st1!=0 + active sceneState route) and 0 audio-thread allocations.

#include "EditorSession.h"
#include "HostParamLayout.h"
#include "WebParameterBindings.h"

namespace r070c3atest {

inline std::string makeDoorRoomText() {
    return
        "sr 48000\n"
        "length 1.0\n"
        "height 3.0\n"
        "order 1\n"
        "material Plaster 0.12 0.15 0.20 0.25 0.30 0.35 0.40 0.10 0.50\n"
        "material Wood 0.18 0.14 0.10 0.08 0.06 0.06 0.06 0.15 0.45\n"
        "material Open 0.00 0.00 0.00 0.00 0.00 0.00 0.00 0.00 0.00\n"
        "transmit Open 0 0 0 0 0 0 0\n"
        "floor Plaster\n"
        "ceiling Plaster\n"
        "wall 0 0 6 0 Plaster\n"
        "wall 6 0 6 5 Plaster\n"
        "wall 6 5 0 5 Wood\n"
        "wall 0 5 0 0 Plaster\n"
        "listener 2 2 1.5 90\n"
        "source S1 4 3 1.5 -90\n"
        "receiver L 2 2 1.5 55 0.5\n"
        "receiver R 2 2 1.5 -55 0.5\n"
        "#@verbroom-editor-v1 wall 2 \"DoorLeaf\" \"Door\" 0 0\n";
}

inline verbp::ModulationRoute makeConstStateRoute(double deltaVal, int axis = 1, double attackMs = 0.0, double releaseMs = 0.0) {
    verbp::ModulationRoute r;
    r.enabled = true;
    r.object = 0;
    r.driver = verbp::ModDriver::X;
    r.targetObject = -1;
    r.target = verbp::ModTarget::SceneState;
    r.stateAxis = axis;
    r.attackMs = attackMs;
    r.releaseMs = releaseMs;
    r.curve.inputMin = 0.0;
    r.curve.inputMax = 10.0;
    r.curve.outputMin = deltaVal;
    r.curve.outputMax = deltaVal;
    r.curve.clamp = true;
    r.curve.nodeCount = 2;
    r.curve.nodes[0] = {0.0, 0.0, false};
    r.curve.nodes[1] = {1.0, 1.0, false};
    return r;
}

inline void pumpSilent(VerbProcessor& p, int blocks, int blockSize = 256) {
    juce::AudioBuffer<float> buf(std::max(2, p.getTotalNumOutputChannels()), blockSize);
    juce::MidiBuffer midi;
    for (int i = 0; i < blocks; ++i) {
        buf.clear();
        p.processBlock(buf, midi);
    }
}

inline int run() {
    const int before = fails;
    std::printf("=== R070-C3a: Scene State 1-4 parameters, sceneState modulation, Undo KeyType ===\n");

    // ------------------------------------------------------------------ 1. Parameter layout, constants & WebParameterBindings
    {
        auto pPtr = std::make_unique<VerbProcessor>();
        auto& p = *pPtr;
        p.setTailSettings({4000, false});
        p.setPlayConfigDetails(2, 2, 48000, 256);
        p.prepareToPlay(48000, 256);
        check(waitReady(p, 90), "C3a.1 processor ready");

        const auto& params = p.getParameters();
        check(params.size() == verbp::kProcessorParamCount
              && verbp::kApvtsParamCount == 283
              && verbp::kModOutParamCount == 16
              && verbp::kSceneStateParamCount == 4
              && verbp::kProcessorParamCount == 303
              && verbp::kVst3BypassParamIndex == 303
              && verbp::kVst3HostParamCount == 304,
              "C3a.1 named parameter constants and processor count (283 + 16 + 4 = 303, VST3 = 304)");

        bool apvtsOk = true;
        for (int i = 0; i < verbp::kApvtsParamCount; ++i) {
            const auto* wid = dynamic_cast<const juce::AudioProcessorParameterWithID*>(params[i]);
            if (!wid || wid->getParameterIndex() != i || p.apvts.getParameter(wid->paramID) != wid) {
                apvtsOk = false;
                break;
            }
        }
        check(apvtsOk
              && p.apvts.getParameter("s1x")->getParameterIndex() == 0
              && p.apvts.getParameter("makeup")->getParameterIndex() == verbp::kParamIndexMakeup
              && p.apvts.getParameter("s1path")->getParameterIndex() == verbp::kParamIndexFirstPath
              && p.apvts.getParameter("lpath")->getParameterIndex() == verbp::kParamIndexLastPath,
              "C3a.1 all 283 APVTS parameters preserve exact IDs and indices 0..282");

        bool moOk = true;
        for (int s = 0; s < verbp::kModOutParamCount; ++s) {
            const int idx = verbp::kModOutParamFirstIndex + s;
            auto* prm = p.modOutParameter(s);
            const auto id = VerbProcessor::modOutParamId(s);
            if (!prm || prm != params[idx] || prm->getParameterIndex() != idx
                || p.getParameterID(idx) != id || prm->getName(64) != "Mod Out " + juce::String(s + 1)
                || p.apvts.getParameter(id) != nullptr) {
                moOk = false;
                break;
            }
        }
        check(moOk, "C3a.1 Mod Out 1..16 preserved at indices 283..298, outside APVTS");

        bool stOk = true;
        for (int s = 0; s < verbp::kSceneStateParamCount; ++s) {
            const int idx = verbp::kSceneStateParamFirstIndex + s;
            auto* prm = p.sceneStateParameter(s);
            const auto id = VerbProcessor::sceneStateParamId(s);
            if (!prm || prm != params[idx] || prm->getParameterIndex() != idx
                || p.getParameterID(idx) != id
                || prm->getName(64) != "Scene State " + juce::String(s + 1)
                || !prm->isAutomatable()
                || prm->getCategory() != juce::AudioProcessorParameter::genericParameter
                || std::abs(prm->getDefaultValue()) > 1e-6f
                || std::abs(prm->getValue()) > 1e-6f
                || p.apvts.getParameter(id) != nullptr
                || p.apvts.getRawParameterValue(id) != nullptr) {
                stOk = false;
                break;
            }
        }
        check(stOk, "C3a.1 Scene State 1..4 (st1..st4) at indices 299..302, automatable, linear 0..1, default 0, outside APVTS");

        // Linear write/clamp/text round-trip on st1
        auto* st1 = p.sceneStateParameter(0);
        st1->setValue(0.625f);
        const bool midOk = std::abs(st1->getValue() - 0.625f) < 1e-6f
            && st1->getText(0.625f, 32) == "0.625"
            && std::abs(st1->getValueForText("0.625") - 0.625f) < 1e-6f;
        st1->setValue(1.75f);
        const bool hiOk = std::abs(st1->getValue() - 1.0f) < 1e-6f;
        st1->setValue(-0.5f);
        const bool loOk = std::abs(st1->getValue() - 0.0f) < 1e-6f;
        st1->setValue(std::numeric_limits<float>::quiet_NaN());
        const bool nanOk = std::abs(st1->getValue() - 0.0f) < 1e-6f;
        check(midOk && hiOk && loOk && nanOk, "C3a.1 st1 setValue/getText/getValueForText clamps [0,1] and NaN");

        // WebParameterBindings stays strictly on the 283 APVTS descriptors
        verbweb::WebParameterBindings bindings(p);
        const auto desc = bindings.descriptors();
        const auto snap = bindings.snapshot(true);
        auto* valsObj = snap.getProperty("values", {}).getDynamicObject();
        check((int)desc.getProperty("count", 0) == verbp::kApvtsParamCount
              && valsObj != nullptr
              && !valsObj->hasProperty("mo1")
              && !valsObj->hasProperty("st1")
              && !valsObj->hasProperty("st4"),
              "C3a.1 WebParameterBindings keeps exactly 283 APVTS descriptors and excludes mo1..16 & st1..4");
    }

    // ------------------------------------------------------------------ 2. State persistence (DAW state, .verbroom 2, legacy, Keep I/O)
    {
        auto pPtr = std::make_unique<VerbProcessor>();
        auto& p = *pPtr;
        p.setTailSettings({4000, false});
        p.setPlayConfigDetails(2, 2, 48000, 256);
        p.prepareToPlay(48000, 256);
        check(waitReady(p, 90), "C3a.2 processor ready");

        // Default state omits <SceneStateValues>
        {
            juce::MemoryBlock defState;
            p.getStateInformation(defState);
            auto xml = juce::AudioProcessor::getXmlFromBinary(defState.getData(), (int)defState.getSize());
            check(xml != nullptr && xml->getChildByName("SceneStateValues") == nullptr,
                  "C3a.2 default state (all st=0) omits <SceneStateValues> for byte-identical legacy XML");
        }

        // Set non-zero st1..st4 and round-trip via DAW state AND .verbroom format 2
        const float vals[4] = {0.375f, 0.5f, 0.125f, 1.0f};
        for (int i = 0; i < 4; ++i) p.sceneStateParameter(i)->setValueNotifyingHost(vals[i]);
        juce::MemoryBlock savedState;
        p.getStateInformation(savedState);
        auto savedXml = juce::AudioProcessor::getXmlFromBinary(savedState.getData(), (int)savedState.getSize());
        check(savedXml != nullptr && savedXml->getChildByName("SceneStateValues") != nullptr,
              "C3a.2 non-zero st1..st4 writes <SceneStateValues> child in VerbState");
        const juce::String savedPreset = p.getRoomPresetText();
        check(savedPreset.contains("formatVersion=\"2\"") && savedPreset.contains("SceneStateValues"),
              "C3a.2 .verbroom format 2 includes <SceneStateValues>");

        // Restore into a fresh processor and re-reload to verify persistence across reloads
        auto qPtr = std::make_unique<VerbProcessor>();
        auto& q = *qPtr;
        q.setTailSettings({4000, false});
        q.setPlayConfigDetails(2, 2, 48000, 256);
        q.prepareToPlay(48000, 256);
        check(waitReady(q, 90), "C3a.2 secondary processor ready");

        q.setStateInformation(savedState.getData(), (int)savedState.getSize());
        check(waitReady(q, 90), "C3a.2 DAW state restored");
        bool dawOk = true;
        for (int i = 0; i < 4; ++i) dawOk &= std::abs(q.sceneStateValue(i) - vals[i]) < 1e-6f;
        check(dawOk, "C3a.2 DAW state round-trip restores exact st1..st4 values");

        // Re-save and reload again
        juce::MemoryBlock savedState2;
        q.getStateInformation(savedState2);
        for (int i = 0; i < 4; ++i) q.sceneStateParameter(i)->setValueNotifyingHost(0.0f);
        q.setStateInformation(savedState2.getData(), (int)savedState2.getSize());
        check(waitReady(q, 90), "C3a.2 second DAW reload ready");
        bool dawOk2 = true;
        for (int i = 0; i < 4; ++i) dawOk2 &= std::abs(q.sceneStateValue(i) - vals[i]) < 1e-6f;
        check(dawOk2, "C3a.2 st1..st4 persist across consecutive reloads");

        // Old DAW state without <SceneStateValues> resets st1..st4 back to 0
        {
            juce::MemoryBlock legacyState;
            auto stripped = std::make_unique<juce::XmlElement>(*savedXml);
            while (auto* ssv = stripped->getChildByName("SceneStateValues"))
                stripped->removeChildElement(ssv, true);
            juce::AudioProcessor::copyXmlToBinary(*stripped, legacyState);
            q.setStateInformation(legacyState.getData(), (int)legacyState.getSize());
            check(waitReady(q, 90), "C3a.2 legacy state without SceneStateValues loads");
            bool allZero = true;
            for (int i = 0; i < 4; ++i) allZero &= std::abs(q.sceneStateValue(i)) < 1e-6f;
            check(allZero, "C3a.2 legacy state without SceneStateValues resets st1..st4 to 0");
        }

        // Historical 0.4.0 fixture loads cleanly with st1..st4 = 0
        {
            q.sceneStateParameter(0)->setValueNotifyingHost(0.9f);
            juce::MemoryBlock hist;
            check(juce::File("plugin/fixtures/source-stems/0.4.0-three-sources.state").loadFileAsData(hist),
                  "C3a.2 0.4.0 historical fixture readable");
            q.setStateInformation(hist.getData(), (int)hist.getSize());
            check(waitReady(q, 90) && std::abs(q.sceneStateValue(0)) < 1e-6f,
                  "C3a.2 historical 0.4.0 state resets st1..st4 to 0");
        }

        // .verbroom format 2 reload + Keep I/O semantics (st1 is a room parameter, taken from preset!)
        {
            juce::String err;
            verbp::SourceCfg customSrc;
            customSrc.name = "LocalKeepIOSource";
            customSrc.format = 0;
            customSrc.channels = 1;
            customSrc.firstIn = 1;
            q.setSources({customSrc});
            check(waitReady(q, 90), "C3a.2 local custom source set");
            q.sceneStateParameter(0)->setValueNotifyingHost(0.15f);
            q.setKeepRoutingEnabled(true);
            check(q.loadRoomPresetText(savedPreset, err) && waitReady(q, 90),
                  "C3a.2 .verbroom format 2 loads with Keep I/O ON");
            bool keepIoOk = q.getSources().size() == 1 && q.getSources()[0].name == "LocalKeepIOSource"
                         && q.getSources()[0].firstIn == 1;
            for (int i = 0; i < 4; ++i) keepIoOk &= std::abs(q.sceneStateValue(i) - vals[i]) < 1e-6f;
            check(keepIoOk, "C3a.2 Keep I/O preserves local source routing while importing st1..st4 from preset");

            // Old .verbroom without SceneStateValues + Keep I/O ON resets st1..st4 to 0
            auto oldPresetXml = juce::parseXML(savedPreset);
            if (oldPresetXml)
                if (auto* vs = oldPresetXml->getChildByName("VerbState"))
                    while (auto* ssv = vs->getChildByName("SceneStateValues"))
                        vs->removeChildElement(ssv, true);
            check(oldPresetXml && q.loadRoomPresetText(oldPresetXml->toString(), err) && waitReady(q, 90),
                  "C3a.2 old .verbroom without SceneStateValues loads with Keep I/O ON");
            bool resetOk = true;
            for (int i = 0; i < 4; ++i) resetOk &= std::abs(q.sceneStateValue(i)) < 1e-6f;
            check(resetOk, "C3a.2 old .verbroom without SceneStateValues resets st1..st4 to 0 under Keep I/O");
            q.setKeepRoutingEnabled(false);
        }

        // Zeroing st1..st4 again removes <SceneStateValues> from subsequent state save
        for (int i = 0; i < 4; ++i) p.sceneStateParameter(i)->setValueNotifyingHost(0.0f);
        juce::MemoryBlock backToZero;
        p.getStateInformation(backToZero);
        auto zXml = juce::AudioProcessor::getXmlFromBinary(backToZero.getData(), (int)backToZero.getSize());
        check(zXml != nullptr && zXml->getChildByName("SceneStateValues") == nullptr,
              "C3a.2 resetting st1..st4 to 0 removes <SceneStateValues> on save");
    }

    // ------------------------------------------------------------------ 3. Modulation target `sceneState`, slew, Keep I/O, legacy skip
    {
        // Unit validation / classification checks
        verbp::ModTarget parsed{};
        check(std::string(verbp::modTargetName(verbp::ModTarget::SceneState)) == "sceneState"
              && verbp::parseModTarget("sceneState", parsed) && parsed == verbp::ModTarget::SceneState
              && verbp::modTargetIsAddressed(verbp::ModTarget::SceneState)
              && verbp::modTargetIsGlobal(verbp::ModTarget::SceneState)
              && verbp::modTargetIsRoomGlobal(verbp::ModTarget::SceneState)
              && verbp::modTargetMin(verbp::ModTarget::SceneState) == -1.0
              && verbp::modTargetMax(verbp::ModTarget::SceneState) == 1.0,
              "C3a.3 ModTarget::SceneState metadata, classification (global/addressed/roomGlobal) and range [-1, +1]");

        auto validR = makeConstStateRoute(0.4, 1);
        check(verbp::validModRoute(validR), "C3a.3 valid sceneState route (stateAxis=1, targetObject=-1)");
        auto listenerR = validR; listenerR.object = verbp::kModListenerObject;
        check(verbp::validModRoute(listenerR), "C3a.3 Listener can drive global sceneState target");
        auto badAxis0 = validR; badAxis0.stateAxis = 0;
        auto badAxis2 = validR; badAxis2.stateAxis = 2;
        auto badTgtObj = validR; badTgtObj.targetObject = 0;
        auto badOther = validR; badOther.target = verbp::ModTarget::EarlyLevel; // still has stateAxis=1!
        check(!verbp::validModRoute(badAxis0) && !verbp::validModRoute(badAxis2)
              && !verbp::validModRoute(badTgtObj) && !verbp::validModRoute(badOther),
              "C3a.3 validModRoute rejects stateAxis=0, stateAxis=2, targetObject!= -1, and stray stateAxis");

        auto san = badAxis2; san.curve.outputMin = -5.0; san.curve.outputMax = 5.0; san.targetObject = 2;
        verbp::sanitizeModRoute(san);
        check(san.stateAxis == 1 && san.targetObject == -1
              && san.curve.outputMin == -1.0 && san.curve.outputMax == 1.0,
              "C3a.3 sanitizeModRoute clamps stateAxis to 1, targetObject to -1, outputRange to [-1, +1]");
        auto sanOther = badOther;
        verbp::sanitizeModRoute(sanOther);
        check(sanOther.stateAxis == 0, "C3a.3 sanitizeModRoute clears stray stateAxis on non-sceneState target");

        // Processor runtime: Creative delta, clamp after sum, Physical fallback, slew minMs
        auto pPtr = std::make_unique<VerbProcessor>();
        auto& p = *pPtr;
        p.setTailSettings({4000, false});
        p.setPlayConfigDetails(2, 2, 48000, 256);
        p.prepareToPlay(48000, 256);
        check(waitReady(p, 90), "C3a.3 runtime processor ready");
        check(std::abs(p.sceneStateSlewMs(0) - verb::kStateMinMsDefault) < 1e-6,
              "C3a.3 default slew minMs is 50 ms");

        // Slew check: minMs = 50 ms, step st1 0 -> 1
        p.sceneStateParameter(0)->setValueNotifyingHost(0.0f);
        pumpSilent(p, 2, 256);
        check(std::abs(p.effectiveSceneState(0) - 0.0) < 1e-6, "C3a.3 initial effectiveSceneState == 0");

        p.sceneStateParameter(0)->setValueNotifyingHost(1.0f);
        pumpSilent(p, 1, 256); // 256 / 48000 = 5.333 ms => ~0.1067 of 50 ms
        const double after1 = p.effectiveSceneState(0);
        pumpSilent(p, 1, 256); // ~10.667 ms => ~0.2133
        const double after2 = p.effectiveSceneState(0);
        pumpSilent(p, 12, 256); // total ~74.7 ms > 50 ms => exact 1.0
        const double settled = p.effectiveSceneState(0);
        check(after1 > 0.05 && after1 < 0.20 && after2 > after1 + 0.05 && std::abs(settled - 1.0) < 1e-6,
              "C3a.3 slew minMs=50 ms ramps linearly without instant step and settles to exact 1.0");

        // Instant slew (minMs = 0)
        p.setSceneStateSlewMs(0, 0.0);
        p.sceneStateParameter(0)->setValueNotifyingHost(0.6f);
        pumpSilent(p, 1, 256);
        check(std::abs(p.effectiveSceneState(0) - 0.6) < 1e-6, "C3a.3 slew minMs=0 reaches target in 1 block");

        // Creative mode: two routes sum BEFORE clamp!
        setP(p, "mode", 1.0); // Creative
        check(p.setModulationRoutes({makeConstStateRoute(0.5, 1), makeConstStateRoute(-0.3, 1)}),
              "C3a.3 set two sceneState routes (+0.5 and -0.3)");
        pumpSilent(p, 40, 256); // ~213 ms (Creative blend settled)
        check(std::abs(p.effectiveSceneState(0) - 0.8) < 1e-4,
              "C3a.3 Creative mode sums deltas BEFORE clamping (0.6 + 0.5 - 0.3 = 0.8, not 0.7)");

        // Upper clamp after sum: 0.6 + 0.5 + 0.4 -> 1.0
        check(p.setModulationRoutes({makeConstStateRoute(0.5, 1), makeConstStateRoute(0.4, 1)}),
              "C3a.3 set two positive sceneState routes (+0.5 and +0.4)");
        pumpSilent(p, 10, 256);
        check(std::abs(p.effectiveSceneState(0) - 1.0) < 1e-5, "C3a.3 Creative sum clamps upper bound to 1.0");

        // Lower clamp after sum: 0.6 + (-0.9) -> 0.0
        check(p.setModulationRoutes({makeConstStateRoute(-0.9, 1)}), "C3a.3 set negative sceneState route (-0.9)");
        pumpSilent(p, 10, 256);
        check(std::abs(p.effectiveSceneState(0) - 0.0) < 1e-5, "C3a.3 Creative sum clamps lower bound to 0.0");

        // Extrapolated curve (clamp=false) clamps per-route to [-1, +1] like PortalLevel
        {
            auto ext = makeConstStateRoute(0.0, 1);
            ext.curve.inputMin = 0.0; ext.curve.inputMax = 1.0;
            ext.curve.outputMin = 0.0; ext.curve.outputMax = 1.0;
            ext.curve.clamp = false; // s1x is ~3.0 -> raw extrapolated ~3.0, must clamp per-route to +1.0
            setP(p, "s1x", 3.0);
            p.sceneStateParameter(0)->setValueNotifyingHost(0.2f);
            check(p.setModulationRoutes({ext, makeConstStateRoute(-0.5, 1)}),
                  "C3a.3 extrapolated sceneState route + -0.5 route");
            pumpSilent(p, 10, 256);
            // If ext clamped per-route to +1.0: 0.2 + 1.0 - 0.5 = 0.7 (without clamp: 0.2 + 3.0 - 0.5 = 2.7 -> 1.0)
            check(std::abs(p.effectiveSceneState(0) - 0.7) < 1e-4,
                  "C3a.3 per-route extrapolated delta clamps to [-1, +1] like PortalLevel (0.2 + 1.0 - 0.5 = 0.7)");
        }

        // Physical mode: route delta returns to 0 while host parameter st1 keeps acting!
        p.sceneStateParameter(0)->setValueNotifyingHost(0.45f);
        check(p.setModulationRoutes({makeConstStateRoute(0.35, 1)}), "C3a.3 set +0.35 sceneState route");
        pumpSilent(p, 10, 256);
        check(std::abs(p.effectiveSceneState(0) - 0.80) < 1e-4, "C3a.3 Creative baseline 0.45 + 0.35 = 0.80");

        setP(p, "mode", 0.0); // switch to Physical
        pumpSilent(p, 80, 256); // ~426 ms -> creativeBlend settled to 0
        check(std::abs(p.effectiveSceneState(0) - 0.45) < 1e-4,
              "C3a.3 switching Creative -> Physical returns route delta to 0 while keeping host st1 = 0.45");
        p.sceneStateParameter(0)->setValueNotifyingHost(0.25f);
        pumpSilent(p, 4, 256);
        check(std::abs(p.effectiveSceneState(0) - 0.25) < 1e-5,
              "C3a.3 host parameter st1 continues acting in Physical mode (0.25)");

        // Keep I/O merge for sceneState route (room-global) + XML round-trip + unknown target skip
        {
            setP(p, "mode", 1.0);
            verbp::ModulationRoute presetGain;
            presetGain.object = 0; presetGain.driver = verbp::ModDriver::X;
            presetGain.targetObject = 0; presetGain.target = verbp::ModTarget::SourceGain;
            presetGain.curve.outputMin = -3.0; presetGain.curve.outputMax = -3.0;
            const auto presetStateRoute = makeConstStateRoute(0.42, 1);
            check(p.setModulationRoutes({presetGain, presetStateRoute}), "C3a.3 preset has SourceGain + sceneState routes");
            const juce::String presetWithStateRoute = p.getRoomPresetText();

            // Verify XML contains target="sceneState" stateAxis="1"
            check(presetWithStateRoute.contains("target=\"sceneState\"") && presetWithStateRoute.contains("stateAxis=\"1\""),
                  "C3a.3 .verbroom serializes sceneState route with stateAxis=1");

            // Local processor has its own SourceGain + its own sceneState route; Keep I/O ON imports preset's sceneState and keeps local SourceGain
            auto qPtr = std::make_unique<VerbProcessor>();
            auto& q = *qPtr;
            q.setTailSettings({4000, false});
            q.setPlayConfigDetails(2, 2, 48000, 256);
            q.prepareToPlay(48000, 256);
            check(waitReady(q, 90), "C3a.3 Keep I/O receiver ready");
            verbp::ModulationRoute localGain = presetGain;
            localGain.curve.outputMin = -9.0; localGain.curve.outputMax = -9.0;
            const auto localStateRoute = makeConstStateRoute(-0.25, 1);
            check(q.setModulationRoutes({localGain, localStateRoute}), "C3a.3 local routes configured");
            q.setKeepRoutingEnabled(true);
            juce::String err;
            check(q.loadRoomPresetText(presetWithStateRoute, err) && waitReady(q, 90),
                  "C3a.3 preset with sceneState route loads under Keep I/O ON");
            const auto merged = q.getModulationRoutes();
            bool hasLocalGain = false, hasPresetState = false, hasPresetGain = false, hasLocalState = false;
            for (const auto& r : merged) {
                if (r.target == verbp::ModTarget::SourceGain && std::abs(r.curve.outputMin - (-9.0)) < 1e-4) hasLocalGain = true;
                if (r.target == verbp::ModTarget::SourceGain && std::abs(r.curve.outputMin - (-3.0)) < 1e-4) hasPresetGain = true;
                if (r.target == verbp::ModTarget::SceneState && std::abs(r.curve.outputMin - 0.42) < 1e-4 && r.stateAxis == 1) hasPresetState = true;
                if (r.target == verbp::ModTarget::SceneState && std::abs(r.curve.outputMin - (-0.25)) < 1e-4) hasLocalState = true;
            }
            check(merged.size() == 2 && hasLocalGain && hasPresetState && !hasPresetGain && !hasLocalState,
                  "C3a.3 Keep I/O imports preset sceneState route (room-global) and preserves local SourceGain");

            // Emulate older parser skipping an unknown target alongside a valid route
            juce::MemoryBlock mb;
            p.getStateInformation(mb);
            auto xml = juce::AudioProcessor::getXmlFromBinary(mb.getData(), (int)mb.getSize());
            if (xml) {
                if (auto* mod = xml->getChildByName("Modulation")) {
                    for (auto* rt : mod->getChildIterator()) {
                        if (rt->getStringAttribute("target") == "sceneState")
                            rt->setAttribute("target", "futureUnknownTarget");
                    }
                }
            }
            juce::MemoryBlock futureMb;
            if (xml) juce::AudioProcessor::copyXmlToBinary(*xml, futureMb);
            q.setKeepRoutingEnabled(false);
            q.setStateInformation(futureMb.getData(), (int)futureMb.getSize());
            check(waitReady(q, 90) && q.getModulationRoutes().size() == 1
                  && q.getModulationRoutes()[0].target == verbp::ModTarget::SourceGain,
                  "C3a.3 unknown modulation target is skipped cleanly while preserving sibling routes");
        }
    }

    // ------------------------------------------------------------------ 4. Undo KeyType::SceneStates (one step Undo/Redo; st1..st4 NOT Undo)
    {
        auto pPtr = std::make_unique<VerbProcessor>();
        auto& p = *pPtr;
        p.setTailSettings({4000, false});
        p.setPlayConfigDetails(2, 2, 48000, 256);
        p.prepareToPlay(48000, 256);
        check(waitReady(p, 90), "C3a.4 processor ready");
        p.loadSceneText(makeDoorRoomText(), "C3aDoorRoom", true);
        check(waitReady(p, 90), "C3a.4 door room loaded");

        auto& session = p.getEditorSession();
        session.setRedoEnabled(true);
        const auto depth0 = session.undoDepth();
        const auto rev0 = p.getRevision();

        // Step 1: create state axis "Door" (2 keys: Closed @ 0, Open @ 1)
        const auto r1 = session.applyEdit("Add scene state axis", [](verbp::Model& m) -> verbp::Fail {
            auto a = verb::setStateAxis(m.scene, 1, "Door", verb::StateInterp::Linear, 50.0);
            if (!a.ok) return {"invalid", a.message, "stateAxes"};
            auto k0 = verb::addStateKey(m.scene, 1, 0.0, "Closed");
            if (!k0.ok) return {"invalid", k0.message, "stateAxes"};
            int keyIdx = -1;
            auto k = verb::addStateKey(m.scene, 1, 1.0, "Open", &keyIdx);
            if (!k.ok) return {"invalid", k.message, "stateAxes"};
            return {};
        });
        check(r1.ok && r1.status == "accepted"
              && std::find(r1.changed.begin(), r1.changed.end(), "document.scene.stateAxes") != r1.changed.end()
              && session.undoDepth() == depth0 + 1
              && p.getRevision() > rev0
              && p.getDisplayScene().stateAxes.size() == 1
              && p.getDisplayScene().stateAxes[0].keys.size() == 2,
              "C3a.4 adding state axis + key is 1 undoable step with path document.scene.stateAxes");

        // Step 2: add 3rd key ("Half" @ 0.5) and both group & material overrides
        const auto rev1 = p.getRevision();
        const auto r2 = session.applyEdit("Add state overrides", [](verbp::Model& m) -> verbp::Fail {
            int halfIdx = -1;
            auto k = verb::addStateKey(m.scene, 1, 0.5, "Half", &halfIdx);
            if (!k.ok) return {"invalid", k.message, "stateAxes"};
            // Find Open and Wood material indices (or add Open if compactMaterials dropped it after load)
            auto findMat = [&](const std::string& nm) {
                for (size_t i = 0; i < m.scene.mats.size(); ++i)
                    if (m.scene.mats[i].name == nm) return (int)i;
                return -1;
            };
            int openIdx = findMat("Open");
            if (openIdx < 0) {
                verb::Material openM;
                openM.name = "Open";
                openM.alpha.fill(0.0);
                openM.tau.fill(1.0);
                openM.scatter = 0.0;
                openM.scatterHf = 0.0;
                m.scene.mats.push_back(openM);
                openIdx = (int)m.scene.mats.size() - 1;
            }
            const int woodIdx = findMat("Wood");
            if (woodIdx < 0) return {"invalid", "Wood material missing", ""};

            verb::StateOverride ovGroup;
            ovGroup.targetKind = verb::StateOverrideTarget::Group;
            ovGroup.targetGroup = "Door";
            ovGroup.mat = openIdx;
            auto s1 = verb::setStateOverride(m.scene, 1, 1, ovGroup);
            if (!s1.ok) return {"invalid", s1.message, "stateAxes"};

            verb::StateOverride ovMat;
            ovMat.targetKind = verb::StateOverrideTarget::Material;
            ovMat.targetMat = woodIdx;
            ovMat.mat = openIdx;
            auto s2 = verb::setStateOverride(m.scene, 1, halfIdx, ovMat);
            if (!s2.ok) return {"invalid", s2.message, "stateAxes"};
            return {};
        });
        check(r2.ok && r2.status == "accepted"
              && session.undoDepth() == depth0 + 2
              && p.getRevision() > rev1
              && p.getDisplayScene().stateAxes.size() == 1
              && p.getDisplayScene().stateAxes[0].keys.size() == 3
              && verb::sceneHasStateOverrides(p.getDisplayScene()),
              "C3a.4 adding key + group & material overrides is 1 undoable step");

        // Changing st1..st4 MUST NOT create an Undo event, model diff, or revision bump!
        const auto beforeParamModel = verbp::readModel(p);
        const auto depthBeforeSt = session.undoDepth();
        const auto revBeforeSt = p.getRevision();
        p.sceneStateParameter(0)->setValueNotifyingHost(0.85f);
        p.sceneStateParameter(1)->setValueNotifyingHost(0.40f);
        const auto afterParamModel = verbp::readModel(p);
        const auto diffAfterSt = verbp::diffModels(beforeParamModel, afterParamModel);
        check(diffAfterSt.empty() && session.undoDepth() == depthBeforeSt && p.getRevision() == revBeforeSt,
              "C3a.4 changing st1..st4 creates no diffModels change, no Undo step, and no structural revision bump");

        // Undo step 2 -> reverts overrides & 3rd key in one step, leaving st1 untouched
        const auto u1 = session.undo();
        check(u1.ok
              && p.getDisplayScene().stateAxes.size() == 1
              && p.getDisplayScene().stateAxes[0].keys.size() == 2
              && !verb::sceneHasStateOverrides(p.getDisplayScene())
              && std::abs(p.sceneStateValue(0) - 0.85f) < 1e-6f,
              "C3a.4 Undo 1 reverts key + overrides in one step without altering st1");

        // Undo step 1 -> removes axis completely (and compactMaterials drops unused Open)
        const auto u2 = session.undo();
        check(u2.ok && p.getDisplayScene().stateAxes.empty(),
              "C3a.4 Undo 2 removes state axis completely");

        // Redo 1 -> restores 2-key axis
        const auto rd1 = session.redo();
        check(rd1.ok
              && p.getDisplayScene().stateAxes.size() == 1
              && p.getDisplayScene().stateAxes[0].keys.size() == 2,
              "C3a.4 Redo 1 restores 2-key state axis");

        // Redo 2 -> restores 3rd key + BOTH overrides (re-creating Open material by value!)
        const auto rd2 = session.redo();
        const auto scAfterRedo = p.getDisplayScene();
        bool redoOvsOk = rd2.ok && scAfterRedo.stateAxes.size() == 1 && scAfterRedo.stateAxes[0].keys.size() == 3;
        if (redoOvsOk) {
            const auto* kHalf = verb::findStateKey(scAfterRedo.stateAxes[0], 2);
            const auto* kOpen = verb::findStateKey(scAfterRedo.stateAxes[0], 1);
            redoOvsOk &= (kHalf != nullptr && kHalf->overrides.size() == 1
                          && kHalf->overrides[0].targetKind == verb::StateOverrideTarget::Material
                          && kHalf->overrides[0].targetMat >= 0
                          && scAfterRedo.mats[(size_t)kHalf->overrides[0].targetMat].name == "Wood"
                          && kHalf->overrides[0].mat >= 0
                          && scAfterRedo.mats[(size_t)kHalf->overrides[0].mat].name == "Open"
                          && std::abs(scAfterRedo.mats[(size_t)kHalf->overrides[0].mat].tau[3] - 1.0) < 1e-6);
            redoOvsOk &= (kOpen != nullptr && kOpen->overrides.size() == 1
                          && kOpen->overrides[0].targetKind == verb::StateOverrideTarget::Group
                          && kOpen->overrides[0].targetGroup == "Door"
                          && kOpen->overrides[0].mat >= 0
                          && scAfterRedo.mats[(size_t)kOpen->overrides[0].mat].name == "Open");
        }
        check(redoOvsOk, "C3a.4 Redo 2 restores key + group & material overrides by value across compactMaterials");
    }

    // ------------------------------------------------------------------ 5. Zero audio impact & zero audio-thread allocations
    {
        auto renderImp = [](bool withStateAndMod, int& allocsOut) {
            auto pPtr = std::make_unique<VerbProcessor>();
            auto& p = *pPtr;
            p.setTailSettings({4000, false});
            p.setPlayConfigDetails(2, 2, 48000, 256);
            p.prepareToPlay(48000, 256);
            waitReady(p, 90);
            setP(p, "mode", 1.0); // Creative
            if (withStateAndMod) {
                p.setSceneStateSlewMs(0, 50.0);
                p.sceneStateParameter(0)->setValueNotifyingHost(0.75f);
                p.setModulationRoutes({makeConstStateRoute(0.20, 1, 10.0, 20.0)});
            }
            juce::AudioBuffer<float> buf(2, 256);
            juce::MidiBuffer midi;
            for (int i = 0; i < 16; ++i) { buf.clear(); p.processBlock(buf, midi); }
            std::vector<float> out;
            out.reserve(32 * 256 * 2);
            stage2AudioAllocations = 0;
            for (int b = 0; b < 32; ++b) {
                if (withStateAndMod && b == 8) p.sceneStateParameter(0)->setValueNotifyingHost(0.15f);
                buf.clear();
                if (b == 0) buf.setSample(0, 0, 0.5f);
                stage2Process(p, buf, midi);
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < 256; ++i)
                        out.push_back(buf.getSample(c, i));
            }
            allocsOut = stage2AudioAllocations;
            return out;
        };
        int allocA = -1, allocB = -1;
        const auto impBase = renderImp(false, allocA);
        const auto impMod = renderImp(true, allocB);
        const bool bitIdentical = impBase.size() == impMod.size()
            && std::memcmp(impBase.data(), impMod.data(), impBase.size() * sizeof(float)) == 0;
        check(bitIdentical, "C3a.5 non-zero st1 + active sceneState modulation produces bit-identical audio (no engine hookup yet)");
        check(allocA == 0 && allocB == 0, "C3a.5 zero audio-thread allocations during st1 automation & sceneState modulation");
    }

    std::printf("R070-C3a suite: %s\n", fails == before ? "PASS" : "FAIL");
    return fails == before ? 0 : 1;
}

}  // namespace r070c3atest
