#pragma once

#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace wave2test {

inline juce::var cmdObj(std::initializer_list<std::pair<const char*, juce::var>> props) {
    auto* o = new juce::DynamicObject();
    for (const auto& kv : props) o->setProperty(kv.first, kv.second);
    return juce::var(o);
}

inline verbp::CommandResult execSession(VerbProcessor& p, const juce::var& payload, int& seq) {
    return p.getEditorSession().execute(cmdObj({
        {"schemaVersion", 1},
        {"sessionId", "wave2-052-test"},
        {"kind", "command"},
        {"requestId", juce::String("w2-") + juce::String(++seq)},
        {"baseRevision", juce::String(std::to_string(p.getRevision()))},
        {"payload", payload}
    }));
}

inline std::array<double, 6> measureImpulse6ch(VerbProcessor& p, int totalBlocks = 64) {
    const int nOut = std::max(1, p.getTotalNumOutputChannels());
    const int nBuf = std::max(std::max(1, p.getTotalNumInputChannels()), nOut);
    juce::AudioBuffer<float> buf(nBuf, 512);
    juce::MidiBuffer midi;
    for (int i = 0; i < 20; ++i) {
        buf.clear();
        p.processBlock(buf, midi);
    }
    std::array<double, 6> energy{};
    const int collect = std::min(nOut, 6);
    for (int b = 0; b < totalBlocks; ++b) {
        buf.clear();
        if (b == 0) buf.setSample(0, 0, 1.0f);
        p.processBlock(buf, midi);
        for (int c = 0; c < collect; ++c) {
            for (int i = 0; i < 512; ++i) {
                const float v = buf.getSample(c, i);
                if (!std::isfinite(v)) {
                    energy[(size_t)c] = -1.0;
                    return energy;
                }
                energy[(size_t)c] += (double)v * (double)v;
            }
        }
    }
    return energy;
}

inline float measureFirstSampleC(VerbProcessor& p, int chOut) {
    juce::AudioBuffer<float> buf(6, 512);
    juce::MidiBuffer midi;
    for (int i = 0; i < 20; ++i) {
        buf.clear();
        p.processBlock(buf, midi);
    }
    buf.clear();
    buf.setSample(0, 0, 1.0f);
    p.processBlock(buf, midi);
    return buf.getSample(chOut, 0);
}

// Silence through the processor so a previous impulse tail (and any echo feedback) has died away before the next measurement.
inline void flushSilence(VerbProcessor& p, int blocks = 400) {
    juce::AudioBuffer<float> buf(std::max(std::max(1, p.getTotalNumInputChannels()), std::max(1, p.getTotalNumOutputChannels())), 512);
    juce::MidiBuffer midi;
    for (int i = 0; i < blocks; ++i) {
        buf.clear();
        p.processBlock(buf, midi);
    }
}

inline bool waitExport(VerbProcessor& p, double timeoutSec = 90.0) {
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    while ((juce::Time::getMillisecondCounterHiRes() - t0) < timeoutSec * 1000.0) {
        juce::MessageManager::getInstance()->runDispatchLoopUntil(20);
        if (p.getExportState() != 1) return true;
    }
    return false;
}

inline bool readWavBuffer(const juce::File& file, juce::AudioBuffer<float>& out, int& srOut) {
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::FileInputStream> stream(file.createInputStream());
    if (!stream) return false;
    std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(stream.get(), false));
    if (!reader) return false;
    stream.release();
    srOut = (int)reader->sampleRate;
    out.setSize((int)reader->numChannels, (int)reader->lengthInSamples);
    return reader->read(&out, 0, (int)reader->lengthInSamples, 0, true, true);
}

inline void testDeccaTreeAndSpacedAB() {
    std::printf("W2 A: Decca Tree (LRC) & Spaced AB ...\n");
    auto pPtr = std::make_unique<VerbProcessor>();
    auto& p = *pPtr;
    p.setTailSettings({4000, false});
    p.setPlayConfigDetails(6, 6, 48000, 512);
    p.prepareToPlay(48000, 512);
    check(waitReady(p, 90), "W2 A1: 6-ch processor ready");
    check(p.getParameters().size() == verbp::kProcessorParamCount,
          "W2 A2: processor parameter count matches kProcessorParamCount (303)");

    // Legacy default OutputCfg XML must omit the 4 new attributes.
    {
        juce::MemoryBlock state;
        p.getStateInformation(state);
        auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), (int)state.getSize());
        auto* outXml = xml ? xml->getChildByName("Output") : nullptr;
        check(outXml != nullptr
              && !outXml->hasAttribute("deccaSpacingM")
              && !outXml->hasAttribute("deccaCenterForwardM")
              && !outXml->hasAttribute("deccaCenterTrimDb")
              && !outXml->hasAttribute("abSpacingM"),
              "W2 A3: default Output XML omits the 4 new Decca/AB attributes");
    }

    verbp::SourceCfg monoSrc;
    monoSrc.name = "Mono";
    monoSrc.format = 0;
    monoSrc.channels = 1;
    monoSrc.firstIn = 0;
    monoSrc.sum = false;
    p.setSources({monoSrc});
    setP(p, "s1x", 4.0);
    setP(p, "s1y", 4.8);
    setP(p, "s1z", 1.5);
    setP(p, "lx", 4.0);
    setP(p, "ly", 1.5);
    setP(p, "lz", 1.5);
    setP(p, "spatialDry", 0.0);
    setP(p, "mix", 100.0);

    auto cfg = p.getOutputCfg();
    cfg.layout = (int)verb::Layout::DeccaTree;
    cfg.deccaSpacingM = 2.0;
    cfg.deccaCenterForwardM = 1.5;
    cfg.deccaCenterTrimDb = 0.0;
    cfg.dryFoldDown = true;
    p.setOutputCfg(cfg);
    check(waitReady(p, 90)
          && p.numOutputChannels() == 3
          && p.effectiveLayout() == (int)verb::Layout::DeccaTree,
          "W2 A4: DeccaTree renders 3 active channels");

    const auto eZero = measureImpulse6ch(p);
    cfg.deccaCenterTrimDb = -6.0;
    p.setOutputCfg(cfg);
    check(waitReady(p, 90), "W2 A5: DeccaTree rebuilt with deccaCenterTrimDb = -6 dB");
    const auto eTrim = measureImpulse6ch(p);

    const bool finiteOk = eZero[0] > 1e-10 && eZero[1] > 1e-10 && eZero[2] > 1e-10
                       && eTrim[0] > 1e-10 && eTrim[1] > 1e-10 && eTrim[2] > 1e-10;
    const double deltaLDb = finiteOk ? 10.0 * std::log10(eTrim[0] / eZero[0]) : 999.0;
    const double deltaRDb = finiteOk ? 10.0 * std::log10(eTrim[1] / eZero[1]) : 999.0;
    const double deltaCDb = finiteOk ? 10.0 * std::log10(eTrim[2] / eZero[2]) : 999.0;
    const bool tailSilent = eZero[3] == 0.0 && eZero[4] == 0.0 && eZero[5] == 0.0
                         && eTrim[3] == 0.0 && eTrim[4] == 0.0 && eTrim[5] == 0.0;
    std::printf("  Decca wet deltas (dB): L=%.4f R=%.4f C=%.4f\n", deltaLDb, deltaRDb, deltaCDb);
    check(finiteOk
          && std::abs(deltaCDb - (-6.0)) <= 0.1
          && std::abs(deltaLDb) <= 0.05
          && std::abs(deltaRDb) <= 0.05
          && tailSilent,
          "W2 A6: DeccaTree -6 dB Center trim attenuates wet C by -6 dB while L/R stay flat and ch 4..6 silent");

    // Dry Fold down C-channel trim check (mix = 0%, dryFoldDown = true)
    setP(p, "mix", 0.0);
    const float dryTrim = measureFirstSampleC(p, 2);
    cfg.deccaCenterTrimDb = 0.0;
    p.setOutputCfg(cfg);
    check(waitReady(p, 90), "W2 A7: DeccaTree rebuilt with deccaCenterTrimDb = 0 dB for Dry Fold down");
    const float dryZero = measureFirstSampleC(p, 2);
    const double dryDeltaDb = (dryZero > 1e-6f && dryTrim > 1e-6f)
        ? 20.0 * std::log10((double)dryTrim / (double)dryZero) : 999.0;
    const float expectedDryGain = std::pow(10.f, -6.0f / 20.0f);
    std::printf("  Decca Dry Fold down C: zero=%.6f trim=%.6f delta=%.4f dB\n", dryZero, dryTrim, dryDeltaDb);
    check(std::abs(dryZero - 1.0f) < 1e-4f
          && std::abs(dryTrim - expectedDryGain) < 1e-4f
          && std::abs(dryDeltaDb - (-6.0)) <= 0.1,
          "W2 A8: Dry Fold down scales Decca C channel by deccaCenterTrimDb");

    // State & .verbroom round-trip (Keep I/O off & on)
    cfg.deccaSpacingM = 2.6;
    cfg.deccaCenterForwardM = 1.8;
    cfg.deccaCenterTrimDb = -6.0;
    p.setOutputCfg(cfg);
    check(waitReady(p, 90), "W2 A9: non-default DeccaTree config ready");

    juce::MemoryBlock nonDefState;
    p.getStateInformation(nonDefState);
    const juce::String preset = p.getRoomPresetText();
    {
        auto qPtr = std::make_unique<VerbProcessor>();
        auto& q = *qPtr;
        q.setTailSettings({4000, false});
        q.setPlayConfigDetails(6, 6, 48000, 512);
        q.prepareToPlay(48000, 512);
        check(waitReady(q, 90), "W2 A10a: state receiver processor ready");
        q.setStateInformation(nonDefState.getData(), (int)nonDefState.getSize());
        check(waitReady(q, 90), "W2 A10b: non-default state loaded");
        const auto qo = q.getOutputCfg();
        check(qo.layout == (int)verb::Layout::DeccaTree
              && std::abs(qo.deccaSpacingM - 2.6) < 1e-6
              && std::abs(qo.deccaCenterForwardM - 1.8) < 1e-6
              && std::abs(qo.deccaCenterTrimDb - (-6.0)) < 1e-6,
              "W2 A10c: DeccaTree fields round-trip via getStateInformation/setStateInformation");

        // .verbroom with Keep I/O off
        auto rPtr = std::make_unique<VerbProcessor>();
        auto& r = *rPtr;
        r.setTailSettings({4000, false});
        r.setPlayConfigDetails(6, 6, 48000, 512);
        r.prepareToPlay(48000, 512);
        check(waitReady(r, 90), "W2 A11a: .verbroom receiver ready");
        juce::String err;
        check(r.loadRoomPresetText(preset, err) && waitReady(r, 90), "W2 A11b: .verbroom Keep I/O off loads");
        const auto ro = r.getOutputCfg();
        check(ro.layout == (int)verb::Layout::DeccaTree
              && std::abs(ro.deccaSpacingM - 2.6) < 1e-6
              && std::abs(ro.deccaCenterForwardM - 1.8) < 1e-6
              && std::abs(ro.deccaCenterTrimDb - (-6.0)) < 1e-6,
              "W2 A11c: DeccaTree fields round-trip via .verbroom (Keep I/O off)");

        // .verbroom with Keep I/O on preserves local OutputCfg
        verbp::OutputCfg keepLocal;
        keepLocal.layout = (int)verb::Layout::SpacedAB;
        keepLocal.abSpacingM = 2.4;
        r.setOutputCfg(keepLocal);
        check(waitReady(r, 90), "W2 A12a: local SpacedAB ready before Keep I/O on import");
        r.setKeepRoutingEnabled(true);
        check(r.loadRoomPresetText(preset, err) && waitReady(r, 90), "W2 A12b: .verbroom Keep I/O on loads");
        const auto kept = r.getOutputCfg();
        check(kept.layout == (int)verb::Layout::SpacedAB
              && std::abs(kept.abSpacingM - 2.4) < 1e-6,
              "W2 A12c: .verbroom Keep I/O on preserves local OutputCfg");
        r.releaseResources();
        q.releaseResources();
    }

    // computeFitAutomationRange checks near x=0.5, y=0.5 corner so receiver extent drives rawXMin/rawYMin
    setP(p, "lx", 0.5);
    setP(p, "ly", 0.5);
    cfg.layout = (int)verb::Layout::StereoORTF;
    cfg.radius = 0.1;
    p.setOutputCfg(cfg);
    check(waitReady(p, 90), "W2 A13a: StereoORTF baseline ready for automation range check");
    const auto arOrtf = p.computeFitAutomationRange();

    cfg.layout = (int)verb::Layout::DeccaTree;
    cfg.deccaSpacingM = 3.2;
    cfg.deccaCenterForwardM = 2.4;
    p.setOutputCfg(cfg);
    check(waitReady(p, 90), "W2 A13b: wide DeccaTree ready for automation range check");
    const auto arDecca = p.computeFitAutomationRange();
    check(arDecca.xMin <= 0.5 - 2.4 - 0.5 && arDecca.xMin < arOrtf.xMin
          && arDecca.yMin <= 0.5 - 2.4 - 0.5 && arDecca.yMin < arOrtf.yMin,
          "W2 A13c: computeFitAutomationRange expands by DeccaTree extent max(0.5*spacing, centerFwd)");

    // SpacedAB renders 2 active ch (ch 3..6 silent) and expands range by 0.5 * abSpacingM
    cfg.layout = (int)verb::Layout::SpacedAB;
    cfg.abSpacingM = 2.4;
    p.setOutputCfg(cfg);
    check(waitReady(p, 90)
          && p.numOutputChannels() == 2
          && p.effectiveLayout() == (int)verb::Layout::SpacedAB,
          "W2 A14a: SpacedAB renders 2 active channels");
    setP(p, "mix", 100.0);
    setP(p, "s1x", 4.0); setP(p, "s1y", 4.8);
    setP(p, "lx", 0.5); setP(p, "ly", 0.5);
    const auto eAb = measureImpulse6ch(p);
    check(eAb[0] > 1e-10 && eAb[1] > 1e-10
          && eAb[2] == 0.0 && eAb[3] == 0.0 && eAb[4] == 0.0 && eAb[5] == 0.0,
          "W2 A14b: SpacedAB outputs audio on ch 1..2 and silence on ch 3..6");
    const auto arAb = p.computeFitAutomationRange();
    check(arAb.xMin <= 0.5 - 1.2 - 0.5 && arAb.xMin < arOrtf.xMin,
          "W2 A14c: computeFitAutomationRange expands by SpacedAB extent 0.5 * abSpacingM");

    p.releaseResources();
}

inline void testABCompare() {
    std::printf("W2 B: Session-only A/B Compare via EditorSession ...\n");
    auto pPtr = std::make_unique<VerbProcessor>();
    auto& p = *pPtr;
    p.setTailSettings({4000, false});
    p.setPlayConfigDetails(2, 6, 48000, 512);
    p.prepareToPlay(48000, 512);
    check(waitReady(p, 90), "W2 B1: processor ready");

    const auto c0 = p.getEditorSession().comparisonState();
    check(c0.active == 'A' && !c0.hasA && !c0.hasB,
          "W2 B2: initial comparison state is A, hasA=false, hasB=false");

    int seq = 0;
    const auto rActB1 = execSession(p, cmdObj({{"op", "comparison.activate"}, {"slot", "B"}}), seq);
    const auto c1 = p.getEditorSession().comparisonState();
    check(rActB1.ok && c1.active == 'B' && c1.hasA && c1.hasB,
          "W2 B3: first activate(B) captures A & B and switches active to B");

    const auto rooms = verbp::builtinRooms();
    check(rooms.size() >= 19 && rooms[18].name == "Forest (dense canopy)",
          "W2 B4a: builtinRooms[18] is Forest (dense canopy)");
    if (rooms.size() >= 19) {
        p.loadSceneText(juce::String(rooms[18].text), juce::String(rooms[18].name), true);
        check(waitReady(p, 90), "W2 B4b: Forest (dense canopy) loaded in slot B");
    }
    const auto rOutB = execSession(p, cmdObj({{"op", "output.set"}, {"layout", (int)verb::Layout::DeccaTree}, {"deccaSpacingM", 2.5}}), seq);
    check(rOutB.ok && waitReady(p, 90), "W2 B4c: DeccaTree output set in slot B");
    const auto c2 = p.getEditorSession().comparisonState();
    check(c2.active == 'B' && c2.hasA && c2.hasB,
          "W2 B4d: loading a room in slot B preserves A/B comparison slots");

    // Flip local display / Keep I/O flags before switching A <-> B
    p.setKeepRoutingEnabled(true);
    p.setMixerCompactEnabled(false);

    const auto rActA1 = execSession(p, cmdObj({{"op", "comparison.activate"}, {"slot", "A"}}), seq);
    check(rActA1.ok && waitReady(p, 90), "W2 B5a: activate(A) succeeds and finishes loading");
    check(p.getSceneName() == "Built-in demo room"
          && p.getOutputCfg().layout == (int)verb::Layout::StereoORTF
          && p.getEditorSession().comparisonState().active == 'A'
          && p.keepRoutingEnabled() && !p.mixerCompactEnabled(),
          "W2 B5b: activate(A) restores original room and StereoORTF while preserving local flags");

    const auto rActB2 = execSession(p, cmdObj({{"op", "comparison.activate"}, {"slot", "B"}}), seq);
    check(rActB2.ok && waitReady(p, 90), "W2 B6a: activate(B) succeeds and finishes loading");
    check(p.getSceneName() == "Forest (dense canopy)"
          && p.getOutputCfg().layout == (int)verb::Layout::DeccaTree
          && std::abs(p.getOutputCfg().deccaSpacingM - 2.5) < 1e-6
          && p.getEditorSession().comparisonState().active == 'B'
          && p.keepRoutingEnabled() && !p.mixerCompactEnabled(),
          "W2 B6b: activate(B) restores Forest (dense canopy) & DeccaTree while preserving local flags");

    // capture("A") while on B keeps active == 'B' and copies B -> A
    const auto rCapA = execSession(p, cmdObj({{"op", "comparison.capture"}, {"slot", "A"}}), seq);
    check(rCapA.ok && p.getEditorSession().comparisonState().active == 'B',
          "W2 B7a: capture(A) while active=B leaves active on B");
    const auto rActA2 = execSession(p, cmdObj({{"op", "comparison.activate"}, {"slot", "A"}}), seq);
    check(rActA2.ok && waitReady(p, 90)
          && p.getSceneName() == "Forest (dense canopy)"
          && p.getOutputCfg().layout == (int)verb::Layout::DeccaTree
          && p.getEditorSession().comparisonState().active == 'A',
          "W2 B7b: activate(A) after capture(A) has B's copied scene & DeccaTree");

    // External setStateInformation resets comparison state (session-only, never persisted)
    juce::MemoryBlock state;
    p.getStateInformation(state);
    p.setStateInformation(state.getData(), (int)state.getSize());
    check(waitReady(p, 90), "W2 B8a: external setStateInformation ready");
    const auto cReset = p.getEditorSession().comparisonState();
    check(cReset.active == 'A' && !cReset.hasA && !cReset.hasB,
          "W2 B8b: external setStateInformation resets A/B slots and active=A");

    p.releaseResources();
}

inline void testPerStemIrExport() {
    std::printf("W2 C: Per-Stem IR Export (Points, PointsByStem, StemMix, filtered) ...\n");
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("verb-w2-052-irexport");
    root.deleteRecursively();
    root.createDirectory();

    auto pPtr = std::make_unique<VerbProcessor>();
    auto& p = *pPtr;
    p.setTailSettings({4000, false});
    p.setPlayConfigDetails(6, 2, 48000, 512);
    p.prepareToPlay(48000, 512);
    check(waitReady(p, 90), "W2 C1: stereo export processor ready");

    std::vector<verbp::SourceCfg> cfgs(3);
    cfgs[0].name = "Src1"; cfgs[0].format = 0; cfgs[0].channels = 1; cfgs[0].firstIn = 0; cfgs[0].stem = 0;
    cfgs[1].name = "Src2"; cfgs[1].format = 0; cfgs[1].channels = 1; cfgs[1].firstIn = 1; cfgs[1].stem = 1;
    cfgs[2].name = "Src3"; cfgs[2].format = 0; cfgs[2].channels = 1; cfgs[2].firstIn = 2; cfgs[2].stem = 1;
    p.setSources(cfgs);
    setP(p, "s1x", 2.5); setP(p, "s1y", 4.5); setP(p, "s1z", 1.5);
    setP(p, "s2x", 4.0); setP(p, "s2y", 4.8); setP(p, "s2z", 1.5);
    setP(p, "s3x", 5.5); setP(p, "s3y", 4.2); setP(p, "s3z", 1.5);
    setP(p, "lx",  4.0); setP(p, "ly",  2.0); setP(p, "lz",  1.5);
    setP(p, "spatialDry", 0.0);
    setP(p, "mix", 50.0);
    check(waitReady(p, 90), "W2 C2: 3-source 2-stem export setup ready");

    // Pump blocks so ramps & live tail are settled
    {
        juce::AudioBuffer<float> warm(6, 512);
        juce::MidiBuffer midi;
        for (int i = 0; i < 16; ++i) {
            warm.clear();
            p.processBlock(warm, midi);
        }
    }

    const juce::String base = juce::File::createLegalFileName(juce::File(p.getSceneName()).getFileNameWithoutExtension());

    // 1. Mode::Points (default)
    const auto dirPoints = root.getChildFile("points");
    p.startExportIR(dirPoints, {verbp::ExportIrOptions::Mode::Points, -1});
    check(waitExport(p) && p.getExportState() == 2, "W2 C3a: Points export completes cleanly");
    const auto pointWavs = dirPoints.findChildFiles(juce::File::findFiles, false, "*.wav");
    const auto pointsTxt = dirPoints.getChildFile(base + "_room.txt");
    check(pointWavs.size() == 3
          && pointsTxt.existsAsFile()
          && !pointsTxt.loadFileAsString().contains("# Stem Out"),
          "W2 C3b: Points writes 3 WAVs and plain _room.txt without # Stem Out comments");

    juce::AudioBuffer<float> bufSrc2, bufSrc3;
    int srSrc2 = 0, srSrc3 = 0;
    const bool readSrcOk = readWavBuffer(dirPoints.getChildFile(base + "_Src2.wav"), bufSrc2, srSrc2)
                        && readWavBuffer(dirPoints.getChildFile(base + "_Src3.wav"), bufSrc3, srSrc3);
    check(readSrcOk && bufSrc2.getNumChannels() == 2 && bufSrc3.getNumChannels() == 2
          && bufSrc2.getNumSamples() == bufSrc3.getNumSamples() && bufSrc2.getNumSamples() > 4800,
          "W2 C3c: Src2 and Src3 stereo WAVs loaded cleanly");

    // 2. Mode::PointsByStem
    const auto dirByStem = root.getChildFile("by_stem");
    p.startExportIR(dirByStem, {verbp::ExportIrOptions::Mode::PointsByStem, -1});
    check(waitExport(p) && p.getExportState() == 2, "W2 C4a: PointsByStem export completes cleanly");
    const auto out1Dir = dirByStem.getChildFile("Out1");
    const auto out2Dir = dirByStem.getChildFile("Out2");
    const auto byStemTxt = dirByStem.getChildFile(base + "_room.txt").loadFileAsString();
    check(out1Dir.isDirectory() && out1Dir.findChildFiles(juce::File::findFiles, false, "*.wav").size() == 1
          && out2Dir.isDirectory() && out2Dir.findChildFiles(juce::File::findFiles, false, "*.wav").size() == 2
          && !dirByStem.getChildFile("Out3").exists()
          && !dirByStem.getChildFile("Out4").exists()
          && byStemTxt.contains("# Stem Out 1:")
          && byStemTxt.contains("# Stem Out 2:")
          && !byStemTxt.contains("# Stem Out 3:"),
          "W2 C4b: PointsByStem creates Out1/ (1 WAV), Out2/ (2 WAVs), skips Out3/Out4, writes stem comments");

    // 3. Mode::StemMix (all stems -> _Out1.wav + _Out2.wav + linear superposition check)
    const auto dirMix = root.getChildFile("stem_mix");
    p.startExportIR(dirMix, {verbp::ExportIrOptions::Mode::StemMix, -1});
    check(waitExport(p) && p.getExportState() == 2, "W2 C5a: StemMix export completes cleanly");
    const auto mixWavs = dirMix.findChildFiles(juce::File::findFiles, false, "*.wav");
    const auto out1Wav = dirMix.getChildFile(base + "_Out1.wav");
    const auto out2Wav = dirMix.getChildFile(base + "_Out2.wav");
    check(mixWavs.size() == 2
          && out1Wav.existsAsFile() && out2Wav.existsAsFile()
          && !dirMix.getChildFile(base + "_Out3.wav").exists()
          && !dirMix.getChildFile(base + "_Out4.wav").exists(),
          "W2 C5b: StemMix writes _Out1.wav and _Out2.wav only");

    juce::AudioBuffer<float> bufOut2;
    int srOut2 = 0;
    double maxDiff = 1.0;
    float mixPeak = 0.0f;
    if (readSrcOk && readWavBuffer(out2Wav, bufOut2, srOut2)
        && bufOut2.getNumChannels() == 2
        && bufOut2.getNumSamples() == bufSrc2.getNumSamples()) {
        maxDiff = 0.0;
        for (int c = 0; c < 2; ++c) {
            for (int i = 0; i < bufOut2.getNumSamples(); ++i) {
                const float vMix = bufOut2.getSample(c, i);
                const float vSum = bufSrc2.getSample(c, i) + bufSrc3.getSample(c, i);
                mixPeak = std::max(mixPeak, std::abs(vMix));
                maxDiff = std::max(maxDiff, (double)std::abs(vMix - vSum));
            }
        }
    }
    std::printf("  StemMix Out2 linearity: peak=%.6f maxAbsDiff=%.3e\n", mixPeak, maxDiff);
    check(mixPeak > 1e-4f && maxDiff < 1e-4,
          "W2 C5c: Out2_mix matches Src2_point + Src3_point linearly (< 1e-4)");

    // 4. Mode::StemMix filtered to Out 2 (stem = 1)
    const auto dirStem2 = root.getChildFile("stem_out2_only");
    p.startExportIR(dirStem2, {verbp::ExportIrOptions::Mode::StemMix, 1});
    check(waitExport(p) && p.getExportState() == 2, "W2 C6a: StemMix(stem=1) completes cleanly");
    const auto stem2Wavs = dirStem2.findChildFiles(juce::File::findFiles, false, "*.wav");
    check(stem2Wavs.size() == 1
          && dirStem2.getChildFile(base + "_Out2.wav").existsAsFile()
          && !dirStem2.getChildFile(base + "_Out1.wav").exists(),
          "W2 C6b: StemMix(stem=1) writes only _Out2.wav");

    // 5. Mode::StemMix filtered to empty Out 4 (stem = 3) -> error state 3
    const auto dirEmpty = root.getChildFile("stem_empty");
    p.startExportIR(dirEmpty, {verbp::ExportIrOptions::Mode::StemMix, 3});
    check(waitExport(p) && p.getExportState() == 3,
          "W2 C7: StemMix on empty stem Out 4 reports error state 3");

    root.deleteRecursively();
    p.releaseResources();
}

inline void testForestPresetsRoundTrip() {
    std::printf("W2 D: Forest built-in presets in VerbProcessor & .verbroom Keep I/O ...\n");
    const auto rooms = verbp::builtinRooms();
    check(rooms.size() >= 19
          && rooms[17].name == "Forest (open clearing)"
          && rooms[18].name == "Forest (dense canopy)",
          "W2 D1: builtinRooms 17 and 18 are Forest presets");
    if (rooms.size() < 19) return;

    const std::array<int, 2> indices{17, 18};
    const std::array<int, 2> expectedCount{42, 68};
    const std::array<size_t, 2> expectedPortals{2, 1};  // 0.6 P1: open clearing = North Treeline + East Ridge, dense canopy = Woodland Bank
    juce::String densePreset;
    std::vector<verb::Portal> densePortals;

    for (size_t k = 0; k < 2; ++k) {
        const auto& room = rooms[(size_t)indices[k]];
        auto pPtr = std::make_unique<VerbProcessor>();
        auto& p = *pPtr;
        p.setTailSettings({8000, false});
        p.setPlayConfigDetails(2, 2, 48000, 512);
        p.prepareToPlay(48000, 512);
        check(waitReady(p, 90), ("W2 D2a: initial processor ready for " + room.name).c_str());
        p.loadSceneText(juce::String(room.text), juce::String(room.name), true);
        check(waitReady(p, 90), ("W2 D2b: " + room.name + " ready").c_str());

        const auto eOrig = measureImpulse6ch(p);
        const double stereoOrig = eOrig[0] + eOrig[1];
        check(eOrig[0] > 1e-10 && eOrig[1] > 1e-10 && stereoOrig > 1e-10,
              ("W2 D2c: " + room.name + " renders finite non-zero impulse").c_str());

        // 0.6 P2: the Forest built-ins start with enabled Echo portals (2 for the open clearing, 1 for the dense canopy)
        const auto portalsOn = p.getPortals();
        bool allEchoOn = !portalsOn.empty();
        for (const auto& po : portalsOn) allEchoOn = allEchoOn && verb::portalIsPlainEcho(po) && po.enabled;
        check(portalsOn.size() == expectedPortals[k] && allEchoOn && portalsOn[0].id == 1,
              ("W2 D2d: " + room.name + " starts with " + std::to_string(expectedPortals[k]) + " enabled Echo portal(s)").c_str());

        const juce::String preset = p.getRoomPresetText();
        if (k == 1) { densePreset = preset; densePortals = portalsOn; }

        auto qPtr = std::make_unique<VerbProcessor>();
        auto& q = *qPtr;
        q.setTailSettings({8000, false});
        q.setPlayConfigDetails(2, 2, 48000, 512);
        q.prepareToPlay(48000, 512);
        check(waitReady(q, 90), ("W2 D3a: reload processor ready for " + room.name).c_str());
        juce::String err;
        check(q.loadRoomPresetText(preset, err) && waitReady(q, 90),
              ("W2 D3b: .verbroom Keep I/O off reloads " + room.name).c_str());
        const auto sc = q.getDisplayScene();
        const auto eReload = measureImpulse6ch(q);
        const double stereoReload = eReload[0] + eReload[1];
        const double relDiff = stereoOrig > 0.0 ? std::abs(stereoReload - stereoOrig) / stereoOrig : 1.0;
        std::printf("  %s energy: orig=%.6g reload=%.6g relDiff=%.4f%%\n",
                    room.name.c_str(), stereoOrig, stereoReload, relDiff * 100.0);
        check(sc.clutter.material == "Tree_bark"
              && sc.clutter.count == expectedCount[k]
              && sc.ceilMat < 0
              && eReload[0] > 0.0 && eReload[1] > 0.0
              && relDiff < 0.05,
              ("W2 D3c: " + room.name + " preserves Tree_bark clutter, open sky and impulse energy").c_str());
        check(q.getPortals() == portalsOn,
              ("W2 D3d: .verbroom Keep I/O off preserves the " + std::to_string(portalsOn.size()) + " portal(s) of " + room.name + " exactly").c_str());

        // Disabling the portals through editScenePortals (the path of the WebView commands and the Classic UI) changes the sound
        // without re-tracing the world; enabling them again brings the original energy back.
        {
            flushSilence(p);
            auto off = portalsOn;
            for (auto& po : off) po.enabled = false;
            check(p.editScenePortals(off) && p.getPortals() == off,
                  ("W2 D3e: editScenePortals disables the portals of " + room.name).c_str());
            juce::MessageManager::getInstance()->runDispatchLoopUntil(300);  // the loader thread hands them to the engine
            flushSilence(p, 200);
            const auto eOff = measureImpulse6ch(p);
            const double stereoOff = eOff[0] + eOff[1];
            const double gainRel = stereoOrig > 0.0 ? (stereoOrig - stereoOff) / stereoOrig : 0.0;
            std::printf("  %s portals on=%.6g off=%.6g (portal share %.3f%%)\n", room.name.c_str(), stereoOrig, stereoOff, gainRel * 100.0);
            check(stereoOff > 1e-10 && stereoOrig > stereoOff && gainRel > 1e-3,
                  ("W2 D3f: " + room.name + " impulse energy with portals on exceeds portals off (measurable echo)").c_str());

            flushSilence(p);
            check(p.editScenePortals(portalsOn) && p.getPortals() == portalsOn,
                  ("W2 D3g: editScenePortals re-enables the portals of " + room.name).c_str());
            juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
            flushSilence(p, 200);
            const auto eBack = measureImpulse6ch(p);
            const double stereoBack = eBack[0] + eBack[1];
            const double backDiff = stereoOrig > 0.0 ? std::abs(stereoBack - stereoOrig) / stereoOrig : 1.0;
            check(backDiff < 0.05, ("W2 D3h: " + room.name + " energy returns to the original when the portals are re-enabled").c_str());
        }
        q.releaseResources();
        p.releaseResources();
    }

    // Keep I/O on with Forest (dense canopy): preserves local DeccaTree while updating Forest geometry & Tree_bark clutter
    if (densePreset.isNotEmpty()) {
        auto kPtr = std::make_unique<VerbProcessor>();
        auto& k = *kPtr;
        k.setTailSettings({8000, false});
        k.setPlayConfigDetails(2, 6, 48000, 512);
        k.prepareToPlay(48000, 512);
        check(waitReady(k, 90), "W2 D4a: Keep I/O processor ready");
        verbp::OutputCfg cfg;
        cfg.layout = (int)verb::Layout::DeccaTree;
        cfg.deccaSpacingM = 2.6;
        cfg.deccaCenterForwardM = 1.8;
        k.setOutputCfg(cfg);
        check(waitReady(k, 90), "W2 D4b: DeccaTree configured before Keep I/O on load");
        k.setKeepRoutingEnabled(true);
        juce::String err;
        check(k.loadRoomPresetText(densePreset, err) && waitReady(k, 90),
              "W2 D4c: Forest (dense canopy) .verbroom loads with Keep I/O on");
        const auto sc = k.getDisplayScene();
        const auto out = k.getOutputCfg();
        check(k.getSceneName() == "Forest (dense canopy)"
              && sc.clutter.material == "Tree_bark"
              && sc.clutter.count == 68
              && out.layout == (int)verb::Layout::DeccaTree
              && std::abs(out.deccaSpacingM - 2.6) < 1e-6,
              "W2 D4d: Keep I/O on preserves DeccaTree output while loading Forest Tree_bark geometry");
        check(densePortals.size() == 1 && k.getPortals() == densePortals,
              "W2 D4e: Keep I/O on loads the Forest (dense canopy) portal (scene document, not routing)");
        k.releaseResources();
    }
}

// An Echo portal is part of the scene document: the per-stem IR export (Points, StemMix) renders it, with a tail that is not cut.
inline void testPortalPerStemIrExport() {
    std::printf("W2 E: Per-Stem IR export includes the Echo portal ...\n");
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("verb-w2-052-portal-irexport");
    root.deleteRecursively();
    root.createDirectory();

    auto pPtr = std::make_unique<VerbProcessor>();
    auto& p = *pPtr;
    p.setTailSettings({4000, false});
    p.setPlayConfigDetails(6, 2, 48000, 512);
    p.prepareToPlay(48000, 512);
    check(waitReady(p, 90), "W2 E1: stereo export processor ready");

    std::vector<verbp::SourceCfg> cfgs(3);
    cfgs[0].name = "Src1"; cfgs[0].format = 0; cfgs[0].channels = 1; cfgs[0].firstIn = 0; cfgs[0].stem = 0;
    cfgs[1].name = "Src2"; cfgs[1].format = 0; cfgs[1].channels = 1; cfgs[1].firstIn = 1; cfgs[1].stem = 1;
    cfgs[2].name = "Src3"; cfgs[2].format = 0; cfgs[2].channels = 1; cfgs[2].firstIn = 2; cfgs[2].stem = 1;
    p.setSources(cfgs);
    setP(p, "s1x", 2.5); setP(p, "s1y", 4.5); setP(p, "s1z", 1.5);
    setP(p, "s2x", 4.0); setP(p, "s2y", 4.8); setP(p, "s2z", 1.5);
    setP(p, "s3x", 5.5); setP(p, "s3y", 4.2); setP(p, "s3z", 1.5);
    setP(p, "lx",  4.0); setP(p, "ly",  2.0); setP(p, "lz",  1.5);
    setP(p, "spatialDry", 0.0);
    setP(p, "mix", 50.0);
    check(waitReady(p, 90), "W2 E2: 3-source 2-stem setup ready");

    // One strong, long Echo portal in front of the sources (time mode: a clear 160 ms slap-back with feedback).
    verb::Portal portal;
    portal.id = 1;
    portal.name = "Export echo";
    portal.enabled = true;
    portal.pos = {4.0, 7.0, 1.8};
    portal.azimuthDeg = -90.0;
    portal.widthM = 12.0;
    portal.levelDb = 0.0;
    portal.echo.delayMode = verb::EchoDelayMode::Time;
    portal.echo.delayMs = 160.0;
    portal.echo.feedback = 0.6;
    portal.echo.taps = 6;
    check(p.editScenePortals({portal}) && p.getPortals().size() == 1, "W2 E3: Echo portal added to the scene");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
    flushSilence(p, 100);

    const juce::String base = juce::File::createLegalFileName(juce::File(p.getSceneName()).getFileNameWithoutExtension());
    struct Totals { double energy = 0.0; int longest = 0; bool finite = true; int files = 0; };
    auto read = [&](const juce::File& dir, const std::vector<juce::String>& names) {
        Totals t;
        for (const auto& n : names) {
            juce::AudioBuffer<float> b;
            int sr = 0;
            if (!readWavBuffer(dir.getChildFile(base + n), b, sr)) continue;
            ++t.files;
            t.longest = std::max(t.longest, b.getNumSamples());
            for (int c = 0; c < b.getNumChannels(); ++c)
                for (int i = 0; i < b.getNumSamples(); ++i) {
                    const float v = b.getSample(c, i);
                    if (!std::isfinite(v)) t.finite = false;
                    t.energy += (double)v * (double)v;
                }
        }
        return t;
    };
    const std::vector<juce::String> pointNames{"_Src1.wav", "_Src2.wav", "_Src3.wav"};
    const std::vector<juce::String> mixNames{"_Out1.wav", "_Out2.wav"};

    p.startExportIR(root.getChildFile("points_on"), {verbp::ExportIrOptions::Mode::Points, -1});
    check(waitExport(p) && p.getExportState() == 2, "W2 E4a: Points export with the portal completes cleanly");
    p.startExportIR(root.getChildFile("mix_on"), {verbp::ExportIrOptions::Mode::StemMix, -1});
    check(waitExport(p) && p.getExportState() == 2, "W2 E4b: StemMix export with the portal completes cleanly");

    auto off = p.getPortals();
    for (auto& po : off) po.enabled = false;
    check(p.editScenePortals(off), "W2 E5: the portal is disabled");
    juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
    p.startExportIR(root.getChildFile("points_off"), {verbp::ExportIrOptions::Mode::Points, -1});
    check(waitExport(p) && p.getExportState() == 2, "W2 E6a: Points export without the portal completes cleanly");
    p.startExportIR(root.getChildFile("mix_off"), {verbp::ExportIrOptions::Mode::StemMix, -1});
    check(waitExport(p) && p.getExportState() == 2, "W2 E6b: StemMix export without the portal completes cleanly");

    const auto pointsOn = read(root.getChildFile("points_on"), pointNames), pointsOff = read(root.getChildFile("points_off"), pointNames);
    const auto mixOn = read(root.getChildFile("mix_on"), mixNames), mixOff = read(root.getChildFile("mix_off"), mixNames);
    std::printf("  Points energy on=%.6g off=%.6g, longest %d / %d samples; StemMix energy on=%.6g off=%.6g, longest %d / %d samples\n",
                pointsOn.energy, pointsOff.energy, pointsOn.longest, pointsOff.longest, mixOn.energy, mixOff.energy, mixOn.longest, mixOff.longest);
    check(pointsOn.files == 3 && pointsOff.files == 3 && pointsOn.finite && pointsOff.finite
              && pointsOff.energy > 1e-12 && pointsOn.energy > pointsOff.energy * 1.001 && pointsOn.longest >= pointsOff.longest,
          "W2 E7: Points export with the portal carries more energy than without it, finite and not truncated");
    check(mixOn.files == 2 && mixOff.files == 2 && mixOn.finite && mixOff.finite
              && mixOff.energy > 1e-12 && mixOn.energy > mixOff.energy * 1.001 && mixOn.longest >= mixOff.longest,
          "W2 E8: StemMix export with the portal carries more energy than without it, finite and not truncated");

    root.deleteRecursively();
    p.releaseResources();
}

}  // namespace wave2test

inline int testWave2_052() {
    const int before = fails;
    wave2test::testDeccaTreeAndSpacedAB();
    wave2test::testABCompare();
    wave2test::testPerStemIrExport();
    wave2test::testForestPresetsRoundTrip();
    wave2test::testPortalPerStemIrExport();
    return fails == before ? 0 : 1;
}
