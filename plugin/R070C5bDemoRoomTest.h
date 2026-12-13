#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace r070c5btest {

static double octaveBandRt60(const std::vector<float>& mono, double sr, double centerHz) {
    // 2nd-order Butterworth bandpass filter (Q = sqrt(2)) + Schroeder backward integration (T20: -5..-25 dB).
    const double w0 = 2.0 * verb::kPi * centerHz / sr;
    const double sn = std::sin(w0), cs = std::cos(w0);
    const double Q = 1.4142135623730951;
    const double alpha = sn / (2.0 * Q);
    const double b0 = alpha / (1.0 + alpha);
    const double b1 = 0.0;
    const double b2 = -alpha / (1.0 + alpha);
    const double a1 = (-2.0 * cs) / (1.0 + alpha);
    const double a2 = (1.0 - alpha) / (1.0 + alpha);

    const size_t n = mono.size();
    std::vector<double> y(n, 0.0);
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (size_t i = 0; i < n; ++i) {
        const double x0 = mono[i];
        const double out = b0 * x0 + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x0;
        y2 = y1; y1 = out;
        y[i] = out * out;
    }

    std::vector<double> edc(n, 0.0);
    double acc = 0.0;
    for (size_t i = n; i-- > 0;) {
        acc += y[i];
        edc[i] = acc;
    }
    if (edc.empty() || edc[0] <= 1e-24) return 0.0;

    // Locate -5 dB and -25 dB crossings (T20 -> *3) for robust RT60 estimate.
    int i5 = -1, i25 = -1;
    const double e0 = edc[0];
    for (size_t i = 0; i < n; ++i) {
        const double db = 10.0 * std::log10(std::max(1e-30, edc[i] / e0));
        if (i5 < 0 && db <= -5.0) i5 = (int)i;
        if (i25 < 0 && db <= -25.0) { i25 = (int)i; break; }
    }
    if (i5 < 0 || i25 <= i5) return 0.0;
    // Linear regression on dB(t) over [i5..i25]
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    const int count = i25 - i5 + 1;
    for (int i = i5; i <= i25; ++i) {
        const double t = (double)i / sr;
        const double db = 10.0 * std::log10(std::max(1e-30, edc[(size_t)i] / e0));
        sx += t; sy += db; sxx += t * t; sxy += t * db;
    }
    const double denom = count * sxx - sx * sx;
    if (std::abs(denom) <= 1e-18) return 0.0;
    const double slope = (count * sxy - sx * sy) / denom;  // dB/s (negative)
    return slope < -1e-6 ? (-60.0 / slope) : 0.0;
}

struct IrStats {
    std::vector<float> interleaved;  // L, R interleaved
    double rmsDb = -200.0;
    double peak = 0.0;
    double peakDb = -200.0;
    double earlyEnergy = 0.0;
    double totalEnergy = 0.0;
    bool finite = true;
    std::array<double, verb::NB> rt60{};
};

static IrStats renderImpulse(VerbProcessor& p, double durationSec = 3.2) {
    constexpr int blockSize = 512;
    const double sr = 48000.0;
    const auto engine = E9bAccess::engine(p);
    const int flushBlocks = std::max(40, (int)std::ceil(((engine ? engine->tailSeconds() : 3.0) + 0.5) * sr / blockSize));
    juce::AudioBuffer<float> buf(2, blockSize);
    juce::MidiBuffer midi;
    for (int b = 0; b < flushBlocks; ++b) {
        buf.clear();
        stage2Process(p, buf, midi);
    }

    const int nBlocks = (int)std::ceil(durationSec * sr / blockSize);
    const int nSamples = nBlocks * blockSize;
    IrStats st;
    st.interleaved.reserve((size_t)nSamples * 2);
    std::vector<float> mono;
    mono.reserve((size_t)nSamples);

    const int earlyCutoff = (int)(0.080 * sr);  // 0..80 ms window for direct + early reflections
    double sumSq = 0.0;
    int sampleIdx = 0;
    for (int b = 0; b < nBlocks; ++b) {
        buf.clear();
        if (b == 0) {
            buf.setSample(0, 0, 1.0f);
            buf.setSample(1, 0, 1.0f);
        }
        stage2Process(p, buf, midi);
        const float* l = buf.getReadPointer(0);
        const float* r = buf.getReadPointer(1);
        for (int i = 0; i < blockSize; ++i, ++sampleIdx) {
            const float fl = l[i], fr = r[i];
            if (!std::isfinite(fl) || !std::isfinite(fr)) st.finite = false;
            st.interleaved.push_back(fl);
            st.interleaved.push_back(fr);
            const double e = double(fl) * fl + double(fr) * fr;
            sumSq += e;
            if (sampleIdx < earlyCutoff) st.earlyEnergy += e;
            st.peak = std::max(st.peak, std::max(std::abs((double)fl), std::abs((double)fr)));
            mono.push_back(0.5f * (fl + fr));
        }
    }
    st.totalEnergy = sumSq;
    const double rms = std::sqrt(sumSq / std::max(1, nSamples * 2));
    st.rmsDb = 20.0 * std::log10(std::max(1e-12, rms));
    st.peakDb = 20.0 * std::log10(std::max(1e-12, st.peak));
    static constexpr double kBands[verb::NB] = {125, 250, 500, 1000, 2000, 4000, 8000};
    for (int b = 0; b < verb::NB; ++b)
        st.rt60[(size_t)b] = octaveBandRt60(mono, sr, kBands[b]);
    return st;
}

static int run() {
    std::printf("\n=== R070-C5b Built-in Studio door (Scene States, Preview) ===\n");
    const int before = fails;

    // 1. Presence in builtinRooms() without breaking existing room indices
    const auto rooms = verbp::builtinRooms();
    check(rooms.size() == 20, "C5b built-in library count is 20");
    check(rooms.size() >= 20
          && rooms[17].name == "Forest (open clearing)"
          && rooms[18].name == "Forest (dense canopy)"
          && rooms[19].name == "Studio door (Scene States, Preview)",
          "C5b Studio door (Scene States, Preview) is appended at index 19 without shifting existing rooms");
    if (rooms.size() < 20) return 1;

    const auto& room = rooms[19];
    check(room.setup.empty() && room.micPattern == -1,
          "C5b built-in room uses default single stereo output / standard source setup");

    // 2. Parse, geometry/material authoring checks, serialize->parse round-trip, and 0.6.x compatibility
    verb::Scene sc;
    bool parsedOk = false;
    try {
        std::istringstream is(room.text);
        sc = verb::parseScene(is, room.name);
        parsedOk = true;
    } catch (const std::exception& ex) {
        std::printf("  parse error: %s\n", ex.what());
    }
    check(parsedOk, "C5b room text parses cleanly");
    if (!parsedOk) return 1;

    // Geometry, heights, clearances, opaque exterior/partition walls, budgets
    bool outerClosed = sc.walls.size() == 10;
    if (outerClosed) {
        for (int i = 0; i < 6; ++i) {
            const auto& a = sc.walls[(size_t)i];
            const auto& b = sc.walls[(size_t)((i + 1) % 6)];
            if (std::hypot(a.bx - b.ax, a.by - b.ay) > 1e-6) outerClosed = false;
            if (std::hypot(a.bx - a.ax, a.by - a.ay) < 1e-3) outerClosed = false;
        }
    }
    check(outerClosed && sc.walls.size() <= 64, "C5b 10 walls with closed 6-wall outer contour (within order-2 ER budget)");

    int elevatedPlates = 0;
    for (const auto& z : sc.floorZones) if (z.z >= 0.0) ++elevatedPlates;
    for (const auto& z : sc.ceilZones) if (z.z >= 0.0) ++elevatedPlates;
    check(elevatedPlates == 0 && sc.floorZones.size() == 1 && sc.ceilZones.size() == 1,
          "C5b uses floor/ceiling patches (0 elevated plates <= 8)");

    bool opaqueShellAndPartition = true;
    for (size_t i = 0; i < 9 && i < sc.walls.size(); ++i) {
        const auto& m = sc.mats[(size_t)sc.walls[i].mat];
        for (int b = 0; b < verb::NB; ++b)
            if (m.tau[(size_t)b] != 0.0) opaqueShellAndPartition = false;
    }
    check(opaqueShellAndPartition, "C5b all exterior and partition walls (0..8) are strictly opaque (tau=0)");

    const auto& doorWall = sc.walls[9];
    const auto& doorMat = sc.mats[(size_t)doorWall.mat];
    check(std::abs(doorWall.z0 - 0.0) < 1e-6 && std::abs(doorWall.z1 - 2.2) < 1e-6
          && std::abs(sc.walls[8].z0 - 2.2) < 1e-6 && std::abs(sc.walls[8].z1 - 3.2) < 1e-6
          && doorWall.editor.name == "Studio Door" && doorWall.editor.group == "Studio_Door"
          && doorMat.name == "Wooden_door" && doorMat.tau[3] > 0.0 && doorMat.tau[3] < 0.05,
          "C5b wall[9] is Studio Door (group Studio_Door, z=0..2.2, Wooden_door) under lintel wall[8] (z=2.2..3.2)");

    check(sc.sources.size() == 1 && sc.sources[0].name == "Live" && sc.hasListener
          && std::abs(sc.height - 3.2) < 1e-6
          && sc.sources[0].pos.x > 1.0 && sc.sources[0].pos.x < 5.0
          && sc.sources[0].pos.y > 6.0 && sc.sources[0].pos.y < 11.0
          && sc.sources[0].pos.z > 0.5 && sc.sources[0].pos.z < 2.7
          && sc.listenerPos.x > 1.0 && sc.listenerPos.x < 5.0
          && sc.listenerPos.y > 1.0 && sc.listenerPos.y < 4.0
          && sc.listenerPos.z > 0.5 && sc.listenerPos.z < 2.7,
          "C5b source Live (live room) and listener (control room) have >=1m clearances and realistic heights");

    // State axis, keys, overrides, minMs
    bool statesOk = sc.stateAxes.size() == 1
        && sc.stateAxes[0].id == 1
        && sc.stateAxes[0].name == "Studio Door"
        && sc.stateAxes[0].interp == verb::StateInterp::Linear
        && std::abs(sc.stateAxes[0].minMs - 50.0) < 1e-6
        && sc.stateAxes[0].keys.size() == 2
        && sc.stateAxes[0].keys[0].index == 0 && std::abs(sc.stateAxes[0].keys[0].pos) < 1e-6
        && sc.stateAxes[0].keys[0].name == "Closed" && sc.stateAxes[0].keys[0].overrides.empty()
        && sc.stateAxes[0].keys[1].index == 1 && std::abs(sc.stateAxes[0].keys[1].pos - 1.0) < 1e-6
        && sc.stateAxes[0].keys[1].name == "Open" && sc.stateAxes[0].keys[1].overrides.size() == 1
        && sc.stateAxes[0].keys[1].overrides[0].targetKind == verb::StateOverrideTarget::Group
        && sc.stateAxes[0].keys[1].overrides[0].targetGroup == "Studio_Door";
    if (statesOk) {
        const auto& openMat = sc.mats[(size_t)sc.stateAxes[0].keys[1].overrides[0].mat];
        statesOk &= (openMat.name == "Open");
        for (int b = 0; b < verb::NB; ++b)
            statesOk &= (std::abs(openMat.alpha[(size_t)b]) < 1e-9 && std::abs(openMat.tau[(size_t)b] - 1.0) < 1e-9);
    }
    check(statesOk, "C5b Scene::stateAxes has axis 'Studio Door' (minMs=50), keys Closed/Open, group Studio_Door -> Open");

    // Text round-trip and legacy 0.6.x parser compatibility
    {
        const std::string text2 = verb::serializeScene(sc);
        std::istringstream is2(text2);
        const auto sc2 = verb::parseScene(is2, room.name);
        check(sc2.walls.size() == sc.walls.size() && sc2.sources.size() == sc.sources.size()
              && sc2.stateAxes == sc.stateAxes,
              "C5b text parse -> serialize -> parse preserves geometry and stateAxes");

        std::istringstream isOld(room.text);
        const auto scOld = verb::parseScene(isOld, room.name, verb::ParseSceneOptions{false});
        check(scOld.stateAxes.empty() && scOld.walls.size() == 10
              && scOld.mats[(size_t)scOld.walls[9].mat].name == "Wooden_door",
              "C5b legacy pre-0.7 parser loads Key 0 (Wooden_door) without error");
    }

    // 3. Load into live VerbProcessor, verify minMs, bakePaused, impulses at x=0 and x=1, and .verbroom round-trip
    VerbProcessor p;
    p.setTailSettings({48000, false});
    p.setPlayConfigDetails(2, 2, 48000, 512);
    p.prepareToPlay(48000, 512);
    p.loadSceneText(room.text, room.name, true);
    check(waitReady(p, 90), "C5b processor loads built-in Studio door room");

    const auto bankReady = [](const VerbProcessor& proc) {
        const auto st = proc.sceneStateTailStatus();
        return st.phase == verb::StateTailPhase::Ready && st.keyCount == 2;
    };
    check(r070c1test::waitFor(p, [&] { return bankReady(p); }, 45.),
          "C5b state bank reaches Ready with 2 keys");
    check(p.getDisplayScene().stateAxes.size() == 1
          && std::abs(p.sceneStateSlewMs(0) - 50.0) < 1e-3
          && p.sceneStateTailStatus().bakePaused
          && p.pathBakeStatus()["reason"].toString() == "Bake paused: Scene States",
          "C5b loaded room preserves stateAxes, minMs=50 and sets bakePaused=true");

    // Full room impulse at x = 0 (Closed) and x = 1 (Open)
    setP(p, "mode", 0.);   // Physical
    setP(p, "mix", 100.);  // 100% wet (room signal)

    p.sceneStateParameter(0)->setValue(0.0f);
    check(r070c1test::waitFor(p, [&] {
        return p.sceneStateTailStatus().selectedKey == 0 && std::abs(p.effectiveSceneState() - 0.0) < 1e-4;
    }, 10.), "C5b settles on Key 0 (Closed) at x=0");
    const auto irClosed = renderImpulse(p, 3.2);

    p.sceneStateParameter(0)->setValue(1.0f);
    check(r070c1test::waitFor(p, [&] {
        return p.sceneStateTailStatus().selectedKey == 1 && std::abs(p.effectiveSceneState() - 1.0) < 1e-4;
    }, 10.), "C5b settles on Key 1 (Open) at x=1");
    const auto irOpen = renderImpulse(p, 3.2);

    const double earlyGainDb = 10.0 * std::log10(std::max(1e-30, irOpen.earlyEnergy) / std::max(1e-30, irClosed.earlyEnergy));
    const double totalGainDb = 10.0 * std::log10(std::max(1e-30, irOpen.totalEnergy) / std::max(1e-30, irClosed.totalEnergy));

    std::printf("  C5b x=0 (Closed): RMS=%.2f dBFS, peak=%.2f dBFS (%.6f), earlyE=%.6e, totalE=%.6e\n",
                irClosed.rmsDb, irClosed.peakDb, irClosed.peak, irClosed.earlyEnergy, irClosed.totalEnergy);
    std::printf("  C5b x=0 RT60 [125..8k]: %.3f %.3f %.3f %.3f %.3f %.3f %.3f s\n",
                irClosed.rt60[0], irClosed.rt60[1], irClosed.rt60[2], irClosed.rt60[3], irClosed.rt60[4], irClosed.rt60[5], irClosed.rt60[6]);
    std::printf("  C5b x=1 (Open):   RMS=%.2f dBFS, peak=%.2f dBFS (%.6f), earlyE=%.6e, totalE=%.6e\n",
                irOpen.rmsDb, irOpen.peakDb, irOpen.peak, irOpen.earlyEnergy, irOpen.totalEnergy);
    std::printf("  C5b x=1 RT60 [125..8k]: %.3f %.3f %.3f %.3f %.3f %.3f %.3f s\n",
                irOpen.rt60[0], irOpen.rt60[1], irOpen.rt60[2], irOpen.rt60[3], irOpen.rt60[4], irOpen.rt60[5], irOpen.rt60[6]);
    std::printf("  C5b Open vs Closed: early_delta=+%.2f dB, total_delta=+%.2f dB\n", earlyGainDb, totalGainDb);

    check(irClosed.finite && irOpen.finite && irClosed.totalEnergy > 1e-9 && irOpen.totalEnergy > 1e-8,
          "C5b both x=0 and x=1 impulses are finite and non-silent");
    check(earlyGainDb > 6.0 && totalGainDb > 3.0,
          "C5b Key 1 genuinely opens the door (direct+early energy rises > +6 dB in control room)");
    check(irOpen.rt60[3] > 0.2 && irOpen.rt60[3] < 4.0 && irClosed.rt60[3] > 0.1 && irClosed.rt60[3] < 4.0,
          "C5b 1 kHz RT60 values are physically realistic for a studio room");

    // 4. .verbroom save -> reload round-trip (Keep I/O OFF): exact impulse match (<= 1e-6 FS) and keys preserved
    const auto preset = p.getRoomPresetText();
    check(preset.contains("stateAxis 1") && preset.contains("Studio_Door") && preset.contains("SceneStateValues"),
          "C5b exported .verbroom carries stateAxis, Studio_Door override and SceneStateValues");

    VerbProcessor q;
    q.setTailSettings({48000, false});
    q.setPlayConfigDetails(2, 2, 48000, 512);
    q.prepareToPlay(48000, 512);
    q.setKeepRoutingEnabled(false);
    juce::String err;
    const bool reloaded = q.loadRoomPresetText(preset, err) && waitReady(q, 90)
        && r070c1test::waitFor(q, [&] {
            return bankReady(q) && q.sceneStateTailStatus().selectedKey == 1 && std::abs(q.effectiveSceneState() - 1.0) < 1e-4;
        }, 45.);
    check(reloaded, "C5b .verbroom reloads into clean processor and settles on Key 1");
    if (reloaded) {
        check(q.getDisplayScene().stateAxes == p.getDisplayScene().stateAxes
              && std::abs(q.sceneStateSlewMs(0) - 50.0) < 1e-3
              && q.sceneStateTailStatus().bakePaused,
              "C5b reloaded .verbroom preserves exact stateAxes, minMs=50 and bakePaused=true");
        const auto irReloaded = renderImpulse(q, 3.2);
        const double maxDelta = p4test::maxDiff(irOpen.interleaved, irReloaded.interleaved);
        std::printf("  C5b .verbroom reload max_error_FS=%.9g\n", maxDelta);
        check(maxDelta <= 1e-6, "C5b .verbroom reload reproduces identical impulse (<= 1e-6 FS)");
    }

    // 5. Keep I/O ON round-trip: preserves local 2-source setup while importing room stateAxes and st1
    VerbProcessor qKeep;
    qKeep.setTailSettings({8000, false});
    qKeep.setPlayConfigDetails(4, 2, 48000, 512);
    qKeep.prepareToPlay(48000, 512);
    check(waitReady(qKeep, 60), "C5b Keep I/O processor ready");
    std::vector<verbp::SourceCfg> localSources(2);
    localSources[0].name = "LocalA"; localSources[0].format = 0; localSources[0].channels = 1; localSources[0].firstIn = 0;
    localSources[1].name = "LocalB"; localSources[1].format = 0; localSources[1].channels = 1; localSources[1].firstIn = 1;
    qKeep.setSources(localSources);
    qKeep.setKeepRoutingEnabled(true);
    err.clear();
    const bool keepLoaded = qKeep.loadRoomPresetText(preset, err) && waitReady(qKeep, 90)
        && r070c1test::waitFor(qKeep, [&] { return bankReady(qKeep); }, 45.);
    check(keepLoaded
          && qKeep.getSources().size() == 2
          && qKeep.getSources()[0].name == "LocalA"
          && qKeep.getDisplayScene().stateAxes == p.getDisplayScene().stateAxes
          && std::abs(qKeep.sceneStateValue(0) - 1.0) < 1e-3,
          "C5b Keep I/O ON preserves local sources while importing Studio door stateAxes and st1");

    return fails != before;
}

}  // namespace r070c5btest
