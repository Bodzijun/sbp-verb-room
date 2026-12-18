#pragma once
// R061-D4 (0.6.1): FX portal modules through the processor: XML state, .verbroom format 1 and 2, scene text (plain Echo
// byte-identical, module keys only on FX portals, R061-D1 keys read), editScenePortals, Per-Stem IR export of every module
// combination. Run with VERB_ONLY_R061_FX=1 VerbPluginTest. Included after Wave2_052Test.h (reuses its helpers).

namespace r061test {
using namespace wave2test;

inline std::unique_ptr<VerbProcessor> makeProcessor() {
    auto p = std::make_unique<VerbProcessor>();
    p->setTailSettings({4000, false});
    p->setPlayConfigDetails(2, 2, 48000, 512);
    p->prepareToPlay(48000, 512);
    return p;
}

struct WavTotals { double energy = 0.0; int longest = 0; bool finite = true; int files = 0; std::vector<std::vector<float>> data; };
inline WavTotals readAll(const juce::File& dir) {
    WavTotals t;
    auto files = dir.findChildFiles(juce::File::findFiles, false, "*.wav");
    std::sort(files.begin(), files.end(), [](const juce::File& a, const juce::File& b) { return a.getFileName() < b.getFileName(); });
    for (const auto& f : files) {
        juce::AudioBuffer<float> b;
        int sr = 0;
        if (!readWavBuffer(f, b, sr)) continue;
        ++t.files;
        t.longest = std::max(t.longest, b.getNumSamples());
        for (int c = 0; c < b.getNumChannels(); ++c) {
            t.data.emplace_back(b.getReadPointer(c), b.getReadPointer(c) + b.getNumSamples());
            for (int i = 0; i < b.getNumSamples(); ++i) {
                const float v = b.getSample(c, i);
                if (!std::isfinite(v)) t.finite = false;
                t.energy += (double)v * (double)v;
            }
        }
    }
    return t;
}
inline double maxAbsDiff(const WavTotals& a, const WavTotals& b) {
    if (a.data.size() != b.data.size()) return 1e9;
    double m = 0;
    for (size_t c = 0; c < a.data.size(); ++c) {
        const size_t n = std::min(a.data[c].size(), b.data[c].size());
        for (size_t i = 0; i < n; ++i) m = std::max(m, (double)std::fabs(a.data[c][i] - b.data[c][i]));
        if (a.data[c].size() != b.data[c].size()) m = std::max(m, 1e-3);
    }
    return m;
}

inline int run() {
    std::printf("R061-D4: FX portal modules in the processor ...\n");
    const auto rooms = verbp::builtinRooms();
    if (rooms.size() < 19 || rooms[17].name != "Forest (open clearing)") { check(false, "D4 Forest (open clearing) built-in present"); return 1; }
    auto pPtr = makeProcessor();
    auto& p = *pPtr;
    check(waitReady(p, 90), "D4 processor ready");
    p.loadSceneText(juce::String(rooms[17].text), juce::String(rooms[17].name), true);
    check(waitReady(p, 90), "D4 Forest (open clearing) ready");
    const auto echoPortals = p.getPortals();
    check(echoPortals.size() == 2 && verb::portalIsPlainEcho(echoPortals[0]) && verb::portalIsPlainEcho(echoPortals[1]),
          "D4 the forest preset starts with its two plain Echo portals (old scene text without module keys)");
    const juce::String echoRoomText = p.getRoomText();
    check(!echoRoomText.contains("echoOn=") && !echoRoomText.contains("order="), "D4 plain Echo portals write no module keys");

    // North Treeline: Echo off + Dispersion (solo); East Ridge: Echo -> ... order dispersion first with Build-up off
    auto fx = echoPortals;
    fx[0].echo.enabled = false;
    fx[0].disp.enabled = true;
    fx[0].disp.lengthMs = 47.25;
    fx[0].disp.centreHz = 1234.5678901234;
    fx[0].disp.widthOct = 4.5;
    fx[0].disp.direction = verb::DispersionDirection::Up;
    fx[1].disp.enabled = true;
    fx[1].disp.buildUp = true;
    fx[1].order = {verb::PortalModule::Dispersion, verb::PortalModule::Echo};
    check(p.editScenePortals(fx) && p.getPortals() == fx, "D4 editScenePortals accepts FX portals unchanged");
    const juce::String text = p.getRoomText();
    check(text.contains(" echo \"North Treeline Echo\"")
              && text.contains("echoOn=0 dispOn=1 dispLen=47.25 dispCentre=1234.5678901234 dispWidth=4.5 dispDir=up dispBuild=0 order=echo,dispersion")
              && text.contains("dispBuild=1 order=dispersion,echo") && !text.contains("kind="),
          "D4 room text: type token echo, module keys on the FX portals");
    {
        auto back = fx;
        back[0] = echoPortals[0];
        back[1] = echoPortals[1];
        check(p.editScenePortals(back) && p.getRoomText() == echoRoomText, "D4 plain Echo portals write byte-identical scene text after an FX excursion");
        check(p.editScenePortals(fx), "D4 FX portals restored");
    }
    // R061-D1 test scene text (kind=dispersive) opens in the module model
    {
        const juce::String d1 = echoRoomText.replaceFirstOccurrenceOf("echo \"North Treeline Echo\"", "echo \"North Treeline Echo\" kind=dispersive disp=0.8 dispHz=700 dispDir=up");
        check(d1 != echoRoomText, "D4 D1 keys inserted into the forest scene text");
        auto qPtr = makeProcessor();
        auto& q = *qPtr;
        check(waitReady(q, 90), "D4 D1-scene processor ready");
        q.loadSceneText(d1, "D1 scene", true);
        check(waitReady(q, 90), "D4 D1-scene loaded");
        const auto ps = q.getPortals();
        bool any = false;
        for (const auto& po : ps)
            any |= po.echo.enabled && po.disp.enabled && po.disp.buildUp && po.disp.widthOct == 3.0 && std::fabs(po.disp.lengthMs - 24.0) < 1e-9
                   && po.disp.direction == verb::DispersionDirection::Up;
        check(ps.size() == 2 && any, "D4 a D1 test scene (kind=dispersive disp=0.8 dispHz=700 dispDir=up) opens as Echo + Dispersion Build-up 24 ms, width 3, Up");
    }

    // XML state (project) round trip
    {
        juce::MemoryBlock mb;
        p.getStateInformation(mb);
        auto qPtr = makeProcessor();
        auto& q = *qPtr;
        check(waitReady(q, 90), "D4 state reload processor ready");
        q.setStateInformation(mb.getData(), (int)mb.getSize());
        check(waitReady(q, 90) && q.getPortals() == fx, "D4 plug-in XML state keeps the FX portals exactly");
    }
    // .verbroom format 2 and the same container marked format 1
    const juce::String preset = p.getRoomPresetText();
    for (int format : {2, 1}) {
        juce::String t = preset;
        if (format == 1) t = t.replace("formatVersion=\"2\"", "formatVersion=\"1\"");
        auto qPtr = makeProcessor();
        auto& q = *qPtr;
        check(waitReady(q, 90), "D4 preset reload processor ready");
        juce::String err;
        const bool ok = q.loadRoomPresetText(t, err) && waitReady(q, 90);
        check(ok && q.getPortals() == fx, ("D4 .verbroom format " + std::to_string(format) + " keeps the FX portals exactly").c_str());
    }

    // Per-Stem IR export carries every module combination
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("verb-r061-d4-irexport");
    root.deleteRecursively();
    root.createDirectory();
    auto exportWith = [&](const std::vector<verb::Portal>& list, const char* dir) {
        check(p.editScenePortals(list), ("D4 export setup " + std::string(dir)).c_str());
        juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
        p.startExportIR(root.getChildFile(dir), {verbp::ExportIrOptions::Mode::Points, -1});
        check(waitExport(p) && p.getExportState() == 2, ("D4 Points export " + std::string(dir) + " completes").c_str());
        return readAll(root.getChildFile(dir));
    };
    auto echo = echoPortals;
    // R080-E1: Echo "Wind" off in these exports. The Wind LFO phase follows the engine's sample count
    // (rt_engine.cpp, modAt(gcount)), and the offline export processor warms up for a wall-clock time (>= 650 ms of
    // 10 ms sleeps, PluginProcessor.cpp runExport), so with Wind on two exports of the same setup start at a different
    // LFO phase: "echo repeat" was 0 in most runs but up to 1.5e-3 in others (R070-C2 Windows, R080-CI1 macOS), and
    // 10 x that exceeded the 0.008 effect of a module. Without Wind the exports are reproducible and the comparison
    // below measures only the modules.
    for (auto& po : echo) { po.levelDb = 6.0; po.echo.feedback = 0.5; po.echo.modDepth = 0.0; }
    auto withDisp = [&](bool echoOn, bool build, bool dispFirst, double len) {
        auto l = echo;
        l[0].echo.enabled = echoOn;
        l[0].disp.enabled = true; l[0].disp.lengthMs = len; l[0].disp.buildUp = build;
        if (dispFirst) l[0].order = {verb::PortalModule::Dispersion, verb::PortalModule::Echo};
        return l;
    };
    auto geo = echo;
    geo[0].echo.enabled = false;
    auto none = echo;
    for (auto& po : none) po.enabled = false;
    const auto eE = exportWith(echo, "echo"), eE2 = exportWith(echo, "echo2"), eZ = exportWith(withDisp(true, false, false, 0.0), "len0"),
               eA = exportWith(withDisp(true, false, false, 60.0), "echo-disp"), eB = exportWith(withDisp(true, false, true, 60.0), "disp-echo"),
               eU = exportWith(withDisp(true, true, false, 30.0), "buildup"), eS = exportWith(withDisp(false, false, false, 60.0), "solo"),
               eG = exportWith(geo, "geometry"), eN = exportWith(none, "off");
    const double dEE = maxAbsDiff(eE2, eE), dZ = maxAbsDiff(eZ, eE), dA = maxAbsDiff(eA, eE), dB = maxAbsDiff(eB, eE), dAB = maxAbsDiff(eA, eB),
                 dU = maxAbsDiff(eU, eE), dS = maxAbsDiff(eS, eE), dG = maxAbsDiff(eG, eE), dSG = maxAbsDiff(eS, eG);
    std::printf("  export energy: echo %.6g, len0 %.6g, echo->disp %.6g, disp->echo %.6g, build-up %.6g, solo %.6g, geometry %.6g, off %.6g\n",
                eE.energy, eZ.energy, eA.energy, eB.energy, eU.energy, eS.energy, eG.energy, eN.energy);
    std::printf("  export max |x - echo|: echo repeat %.3g, len0 %.3g, echo->disp %.3g, disp->echo %.3g, build-up %.3g, solo %.3g, geometry %.3g; "
                "|echo->disp - disp->echo| %.3g, |solo - geometry| %.3g; longest echo %d, build-up %d\n",
                dEE, dZ, dA, dB, dU, dS, dG, dAB, dSG, eE.longest, eU.longest);
    bool fin = true;
    for (const auto* t : {&eE, &eZ, &eA, &eB, &eU, &eS, &eG, &eN}) fin &= t->finite && t->files == eE.files && t->files > 0;
    check(fin, "D4 every export is finite with the same files");
    check(dZ <= dEE * 1.5 + 1e-7, "D4 export: Dispersion Length 0 differs from Echo no more than an Echo repeat");
    // Each module must stand out from the repeat noise (now 0) and be audible in absolute terms: the smallest effect
    // measured on every platform is 0.0080 (build-up), the floor 0.001 sits 8x below it.
    const double moduleFloor = std::max(10.0 * dEE, 1.0e-3);
    check(dA > moduleFloor && dB > moduleFloor && dU > moduleFloor && dS > moduleFloor && dG > moduleFloor && dSG > moduleFloor,
          "D4 export: echo -> disp, disp -> echo, build-up, dispersion solo and geometry only are each in the IR (each differs from Echo, solo from geometry)");
    check(eG.energy > eN.energy * 1.0001 && eS.energy > eN.energy * 1.0001 && eU.longest >= eE.longest,
          "D4 export: Echo off still returns the portal (more energy than portals off; no Echo filtering, so it may exceed Echo); build-up tail not truncated");
    check(dAB < 0.5 * dA, "D4 export: the two orders without Build-up sound alike (LTI with Wind off)");
    root.deleteRecursively();
    return fails ? 1 : 0;
}
}  // namespace r061test
