// R070-C0: Scene States (Preview) data model, v2 parser/serializer, validation limits,
// compactMaterials retention, aperture welding rule, effective key scene helper, and .verbroom v2 reload.
#include "geometry.hpp"
#include "rt_engine.hpp"
#include "scene.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace verb;

static int gFails = 0;
static int gPasses = 0;

static void check(bool ok, const char* label) {
    if (ok) {
        ++gPasses;
        std::printf("[PASS] %s\n", label);
    } else {
        ++gFails;
        std::printf("[FAIL] %s\n", label);
    }
}

static bool approx(double a, double b, double tol = 1e-9) {
    return std::fabs(a - b) <= tol;
}

static bool vecApprox(Vec3 a, Vec3 b, double tol = 1e-9) {
    return approx(a.x, b.x, tol) && approx(a.y, b.y, tol) && approx(a.z, b.z, tol);
}

static bool matEqual(const Material& a, const Material& b, double tol = 1e-6) {
    if (a.name != b.name || a.cls != b.cls) return false;
    for (int i = 0; i < NB; ++i)
        if (!approx(a.alpha[(size_t)i], b.alpha[(size_t)i], tol) || !approx(a.tau[(size_t)i], b.tau[(size_t)i], tol))
            return false;
    const double ahf = a.scatterHf < 0 ? a.scatter : a.scatterHf;
    const double bhf = b.scatterHf < 0 ? b.scatter : b.scatterHf;
    return approx(a.scatter, b.scatter, tol) && approx(ahf, bhf, tol);
}

// Compares state axes semantically across two scenes (resolving material indices through each scene's mats table,
// since serializeScene emits materials in first-use order rather than hand-authored declaration order).
static bool statesSemanticEqual(const Scene& a, const Scene& b) {
    if (a.stateAxes.size() != b.stateAxes.size()) return false;
    for (size_t ai = 0; ai < a.stateAxes.size(); ++ai) {
        const auto& ax = a.stateAxes[ai];
        const auto& bx = b.stateAxes[ai];
        if (ax.id != bx.id || ax.name != bx.name || ax.interp != bx.interp || !approx(ax.minMs, bx.minMs, 1e-9))
            return false;
        if (ax.keys.size() != bx.keys.size()) return false;
        for (size_t ki = 0; ki < ax.keys.size(); ++ki) {
            const auto& ak = ax.keys[ki];
            const auto& bk = bx.keys[ki];
            if (ak.index != bk.index || !approx(ak.pos, bk.pos, 1e-12) || ak.name != bk.name) return false;
            if (ak.overrides.size() != bk.overrides.size()) return false;
            for (size_t oi = 0; oi < ak.overrides.size(); ++oi) {
                const auto& ao = ak.overrides[oi];
                const auto& bo = bk.overrides[oi];
                if (ao.targetKind != bo.targetKind) return false;
                if (ao.targetKind == StateOverrideTarget::Group) {
                    if (ao.targetGroup != bo.targetGroup) return false;
                } else {
                    if (ao.targetMat < 0 || bo.targetMat < 0
                        || ao.targetMat >= (int)a.mats.size() || bo.targetMat >= (int)b.mats.size()
                        || !matEqual(a.mats[(size_t)ao.targetMat], b.mats[(size_t)bo.targetMat]))
                        return false;
                }
                if (ao.mat < 0 || bo.mat < 0 || ao.mat >= (int)a.mats.size() || bo.mat >= (int)b.mats.size()
                    || !matEqual(a.mats[(size_t)ao.mat], b.mats[(size_t)bo.mat]))
                    return false;
            }
        }
    }
    return true;
}

// Two-room studio with a full-height door (or door + transom lintel) between Room A (x in [0,4]) and Room B (x in [4,8]).
static std::string makeDoorSceneBaseText(bool withTransom, bool includeStateOnlyMaterials) {
    std::ostringstream o;
    o << "sr 48000\n"
      << "length 0.4\n"
      << "height 3\n"
      << "temp 20\n"
      << "humidity 50\n"
      << "order 1\n"
      << "rays 2000\n"
      << "seed 17\n"
      << "detect_radius 0.5\n"
      << "material Plaster 0.04 0.04 0.05 0.06 0.07 0.08 0.09 0.05 0.4\n"
      << "class Plaster 0\n"
      << "material Wooden_door 0.14 0.1 0.06 0.08 0.1 0.1 0.1 0.1 0.3\n"
      << "class Wooden_door 2\n"
      << "transmit Wooden_door 12 15 17 19 21 22 22\n"
      << "material Heavy_curtain 0.1 0.3 0.55 0.7 0.75 0.75 0.7 0.2 0.6\n"
      << "class Heavy_curtain 4\n"
      << "transmit Heavy_curtain 3 4.5 6 7.5 8.5 8.5 8.5\n";
    if (includeStateOnlyMaterials) {
        o << "material Open_aperture 0 0 0 0 0 0 0 0 0\n"
          << "class Open_aperture 7\n"
          << "transmit Open_aperture 0 0 0 0 0 0 0\n"
          << "material Acoustic_panel 0.2 0.55 0.9 0.95 0.95 0.95 0.9 0.1 0.3\n"
          << "class Acoustic_panel 5\n";
    }
    o << "floor Plaster\n"
      << "ceiling Plaster\n"
      << "#@verbroom-editor-v2 ceilingExtent walls\n"
      // Outer shell (0..8 x 0..5)
      << "wall 0 0 8 0 Plaster\n"
      << "wall 8 0 8 5 Plaster\n"
      << "wall 8 5 0 5 Plaster\n"
      << "wall 0 5 0 0 Heavy_curtain\n"
      // Partition at x = 4 with doorway y in [2, 3]
      << "wall 4 0 4 2 Plaster\n";
    if (withTransom) {
        o << "wall 4 2 4 3 Wooden_door 0 2.1\n"
          << "wall 4 2 4 3 Plaster 2.1 3\n";
    } else {
        o << "wall 4 2 4 3 Wooden_door\n";
    }
    o << "wall 4 3 4 5 Plaster\n"
      << "listener 6 2.5 1.5 180\n"
      << "source S 2 1.2 1.5 0 0 0 0\n"
      << "receiver L 6 3.8 1.5 180 0 0 0\n"
      << "#@verbroom-editor-v1 wall 3 \"West curtain\" \"Curtain \\\"A\\\"\" 0 0\n"
      << "#@verbroom-editor-v1 wall 5 \"Studio door\" \"Door A\" 0 0\n";
    return o.str();
}

static bool expectParseStateError(const std::string& text, const char* expectedCode, const char* label) {
    try {
        std::istringstream in(text);
        (void)parseScene(in, "err_test");
        std::printf("[FAIL] %s (expected SceneStateError '%s', but parsed OK)\n", label, expectedCode);
        ++gFails;
        return false;
    } catch (const SceneStateError& e) {
        const bool ok = e.reasonCode == expectedCode && std::string(e.what()).find(expectedCode) != std::string::npos;
        if (ok) {
            ++gPasses;
            std::printf("[PASS] %s (code=%s)\n", label, e.reasonCode.c_str());
        } else {
            ++gFails;
            std::printf("[FAIL] %s (expected '%s', got '%s': %s)\n", label, expectedCode, e.reasonCode.c_str(), e.what());
        }
        return ok;
    } catch (const std::exception& e) {
        ++gFails;
        std::printf("[FAIL] %s (expected SceneStateError '%s', got std::exception: %s)\n", label, expectedCode, e.what());
        return false;
    }
}

static std::vector<float> renderImpulseMono(const Scene& sc) {
    EngineConfig cfg;
    cfg.sharedTail = false;
    cfg.tailThread = false;
    cfg.tailRays = 1000;
    cfg.rebuildWorkers = 1;
    cfg.erOrder = 1;
    Engine eng(sc, cfg);
    constexpr int kBlock = 128;
    constexpr int kBlocks = 40;
    std::vector<float> in(kBlock, 0.f), out(kBlock, 0.f), acc;
    acc.reserve(kBlock * kBlocks);
    for (int b = 0; b < kBlocks; ++b) {
        std::fill(in.begin(), in.end(), 0.f);
        if (b == 0) in[0] = 1.f;
        const float* ip[] = {in.data()};
        float* op[] = {out.data()};
        eng.process(ip, op, kBlock);
        acc.insert(acc.end(), out.begin(), out.end());
    }
    return acc;
}

static bool compareGeoTopology(const Geo& a, const Geo& b, bool compareMats) {
    if (a.jStart != b.jStart || a.jRays.size() != b.jRays.size()) return false;
    for (size_t i = 0; i < a.jRays.size(); ++i)
        if (a.jRays[i].wall != b.jRays[i].wall || !approx(a.jRays[i].ang, b.jRays[i].ang, 1e-12)) return false;
    if (a.shells.size() != b.shells.size()) return false;
    for (size_t i = 0; i < a.shells.size(); ++i) {
        const auto& sa = a.shells[i];
        const auto& sb = b.shells[i];
        if (!approx(sa.x0, sb.x0) || !approx(sa.x1, sb.x1) || !approx(sa.y0, sb.y0) || !approx(sa.y1, sb.y1)
            || !approx(sa.z0, sb.z0) || !approx(sa.z1, sb.z1) || sa.opaque != sb.opaque)
            return false;
    }
    if (a.wallBottomJoined != b.wallBottomJoined || a.wallTopJoined != b.wallTopJoined) return false;
    if (a.freeReflectorHeights != b.freeReflectorHeights || a.plateJoined != b.plateJoined) return false;
    if (a.legWelds != b.legWelds) return false;
    if (a.weldsOfSurface != b.weldsOfSurface) return false;
    const auto& ca = a.weldCounts;
    const auto& cb = b.weldCounts;
    if (ca.edges != cb.edges || ca.freeEdges != cb.freeEdges || ca.shared != cb.shared
        || ca.partlyShared != cb.partlyShared || ca.coplanar != cb.coplanar || ca.wedge != cb.wedge
        || ca.tee != cb.tee || ca.multi != cb.multi || ca.domain != cb.domain
        || ca.corners != cb.corners || ca.unsupported != cb.unsupported || ca.originalEdges != cb.originalEdges)
        return false;
    if (a.welds.size() != b.welds.size()) return false;
    for (size_t i = 0; i < a.welds.size(); ++i) {
        const auto& wa = a.welds[i];
        const auto& wb = b.welds[i];
        if (!vecApprox(wa.A, wb.A) || !vecApprox(wa.B, wb.B) || !vecApprox(wa.u, wb.u)
            || !vecApprox(wa.e1, wb.e1) || !vecApprox(wa.e2, wb.e2) || !approx(wa.len, wb.len)
            || wa.vertical != wb.vertical || wa.domain != wb.domain || wa.n != wb.n || wa.kind != wb.kind
            || wa.contA != wb.contA || wa.contB != wb.contB)
            return false;
        for (int q = 0; q < wa.n; ++q) {
            if (!approx(wa.ang[q], wb.ang[q]) || wa.face[q] != wb.face[q]) return false;
            if (compareMats && wa.mat[q] != wb.mat[q]) return false;
        }
    }
    return true;
}

// Minimal XML attribute escape / unescape matching JUCE XmlElement for .verbroom format 2 sceneText checks.
static std::string xmlEscapeAttr(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 64);
    for (unsigned char ch : s) {
        if (ch == '&') out += "&amp;";
        else if (ch == '"') out += "&quot;";
        else if (ch == '<') out += "&lt;";
        else if (ch == '>') out += "&gt;";
        else if (ch == '\'') out += "&apos;";
        else if (ch == '\n') out += "&#10;";
        else if (ch == '\r') out += "&#13;";
        else out.push_back((char)ch);
    }
    return out;
}

static bool extractVerbroomSceneText(const std::string& xml, int& outFormatVersion, std::string& outSceneText) {
    outFormatVersion = 0;
    outSceneText.clear();
    const size_t fvPos = xml.find("formatVersion=\"");
    if (fvPos == std::string::npos) return false;
    const size_t fvStart = fvPos + 15;
    const size_t fvEnd = xml.find('"', fvStart);
    if (fvEnd == std::string::npos) return false;
    try { outFormatVersion = std::stoi(xml.substr(fvStart, fvEnd - fvStart)); } catch (...) { return false; }
    const size_t stPos = xml.find("sceneText=\"");
    if (stPos == std::string::npos) return false;
    const size_t stStart = stPos + 11;
    const size_t stEnd = xml.find('"', stStart);
    if (stEnd == std::string::npos) return false;
    const std::string raw = xml.substr(stStart, stEnd - stStart);
    std::string dec;
    dec.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '&') {
            const size_t semi = raw.find(';', i + 1);
            if (semi == std::string::npos) return false;
            const std::string ent = raw.substr(i + 1, semi - i - 1);
            if (ent == "amp") dec.push_back('&');
            else if (ent == "quot") dec.push_back('"');
            else if (ent == "lt") dec.push_back('<');
            else if (ent == "gt") dec.push_back('>');
            else if (ent == "apos") dec.push_back('\'');
            else if (ent == "#10" || ent == "#xA" || ent == "#xa") dec.push_back('\n');
            else if (ent == "#13" || ent == "#xD" || ent == "#xd") dec.push_back('\r');
            else return false;
            i = semi;
        } else {
            dec.push_back(raw[i]);
        }
    }
    outSceneText = std::move(dec);
    return true;
}

// Test 1: Round-trip & text stability (2 keys, 3 keys, smooth/linear, brief omitted-pos form, quotes/escapes).
static void testRoundTripAndStability() {
    std::printf("\n=== Test 1: Round-trip and text stability ===\n");
    {
        // Brief canonical example (with omitted `pos` on 2 keys).
        std::string txt = makeDoorSceneBaseText(false, true)
            + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
            + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
            + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
            + "#@verbroom-editor-v2 stateSet 1 1 group \"Door A\" Open_aperture\n"
            + "#@verbroom-editor-v2 stateSet 1 1 material Heavy_curtain Plaster\n";
        std::istringstream in(txt);
        Scene s1 = parseScene(in, "brief_example");
        check(sceneHasStates(s1) && sceneHasStateOverrides(s1), "1a: parsed brief 2-key scene has states and overrides");
        check(s1.stateAxes.size() == 1 && s1.stateAxes[0].id == 1 && s1.stateAxes[0].name == "Door"
              && s1.stateAxes[0].interp == StateInterp::Linear && approx(s1.stateAxes[0].minMs, 50.0),
              "1a: axis metadata parsed accurately");
        check(s1.stateAxes[0].keys.size() == 2
              && s1.stateAxes[0].keys[0].index == 0 && approx(s1.stateAxes[0].keys[0].pos, 0.0) && s1.stateAxes[0].keys[0].name == "Closed"
              && s1.stateAxes[0].keys[1].index == 1 && approx(s1.stateAxes[0].keys[1].pos, 1.0) && s1.stateAxes[0].keys[1].name == "Open",
              "1a: omitted pos defaults to 0 and 1 for 2 keys");
        check(s1.stateAxes[0].keys[1].overrides.size() == 2
              && s1.stateAxes[0].keys[1].overrides[0].targetKind == StateOverrideTarget::Group
              && s1.stateAxes[0].keys[1].overrides[0].targetGroup == "Door A"
              && s1.mats[(size_t)s1.stateAxes[0].keys[1].overrides[0].mat].name == "Open_aperture"
              && s1.stateAxes[0].keys[1].overrides[1].targetKind == StateOverrideTarget::Material
              && s1.mats[(size_t)s1.stateAxes[0].keys[1].overrides[1].targetMat].name == "Heavy_curtain"
              && s1.mats[(size_t)s1.stateAxes[0].keys[1].overrides[1].mat].name == "Plaster",
              "1a: group and material overrides parsed accurately");

        const std::string ser1 = serializeScene(s1);
        std::istringstream in2(ser1);
        Scene s2 = parseScene(in2, "roundtrip_2key");
        const std::string ser2 = serializeScene(s2);
        std::istringstream in3(ser2);
        Scene s3 = parseScene(in3, "roundtrip_2key_second");
        check(statesSemanticEqual(s1, s2) && s2.stateAxes == s3.stateAxes, "1b: 2-key model round-trip matches exactly");
        check(ser1 == ser2, "1b: 2-key double serialization is byte-for-byte identical");
        check(ser1.find("#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n") != std::string::npos,
              "1b: serialized stateAxis uses canonical format");
        check(ser1.find("#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n") != std::string::npos
              && ser1.find("#@verbroom-editor-v2 stateKey 1 1 \"Open\" pos 1\n") != std::string::npos,
              "1b: serialized stateKey writes explicit pos");
    }
    {
        // 3 keys, smooth interp, non-trivial position 0.35, quoted group name with quotes and spaces, custom minMs.
        std::string txt = makeDoorSceneBaseText(true, true)
            + "#@verbroom-editor-v2 stateAxis 1 \"Door & Curtain\" interp smooth minMs 125.5\n"
            + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n"
            + "#@verbroom-editor-v2 stateKey 1 2 \"Open\" pos 1\n"
            + "#@verbroom-editor-v2 stateKey 1 1 \"Half open\" pos 0.35\n"
            + "#@verbroom-editor-v2 stateSet 1 1 group \"Curtain \\\"A\\\"\" Acoustic_panel\n"
            + "#@verbroom-editor-v2 stateSet 1 2 group \"Door A\" Open_aperture\n"
            + "#@verbroom-editor-v2 stateSet 1 2 material Heavy_curtain Plaster\n";
        std::istringstream in(txt);
        Scene s1 = parseScene(in, "3key_smooth");
        check(s1.stateAxes.size() == 1 && s1.stateAxes[0].interp == StateInterp::Smooth
              && approx(s1.stateAxes[0].minMs, 125.5) && s1.stateAxes[0].keys.size() == 3,
              "1c: 3-key smooth axis parsed");
        check(s1.stateAxes[0].keys[0].index == 0 && approx(s1.stateAxes[0].keys[0].pos, 0.0)
              && s1.stateAxes[0].keys[1].index == 1 && approx(s1.stateAxes[0].keys[1].pos, 0.35)
              && s1.stateAxes[0].keys[2].index == 2 && approx(s1.stateAxes[0].keys[2].pos, 1.0),
              "1c: keys sorted by ascending position");
        check(s1.stateAxes[0].keys[1].overrides[0].targetGroup == "Curtain \"A\"",
              "1c: escaped quotes inside group name preserved");

        const std::string ser1 = serializeScene(s1);
        std::istringstream in2(ser1);
        Scene s2 = parseScene(in2, "3key_roundtrip");
        const std::string ser2 = serializeScene(s2);
        std::istringstream in3(ser2);
        Scene s3 = parseScene(in3, "3key_roundtrip_second");
        check(statesSemanticEqual(s1, s2) && s2.stateAxes == s3.stateAxes, "1d: 3-key model round-trip matches exactly");
        check(ser1 == ser2, "1d: 3-key double serialization is byte-for-byte identical");

        // Evaluate interpolation weights (linear vs smooth).
        const auto wMid = evaluateStateAxis(s1.stateAxes[0], 0.175);  // halfway between 0 and 0.35 -> smoothstep(0.5) = 0.5
        const auto wQuarter = evaluateStateAxis(s1.stateAxes[0], 0.35 * 0.25);  // smoothstep(0.25) = 0.15625
        check(wMid.keyA == 0 && wMid.keyB == 1 && approx(wMid.weightA, 0.5) && approx(wMid.weightB, 0.5)
              && wQuarter.keyA == 0 && wQuarter.keyB == 1 && approx(wQuarter.weightB, 0.15625),
              "1e: smoothstep evaluateStateAxis matches exact formula");
    }
    {
        // Plain scene without states: zero v2 state lines written.
        std::istringstream in(makeDoorSceneBaseText(false, false));
        Scene plain = parseScene(in, "plain");
        const std::string ser = serializeScene(plain);
        check(!sceneHasStates(plain) && ser.find("stateAxis") == std::string::npos
              && ser.find("stateKey") == std::string::npos && ser.find("stateSet") == std::string::npos,
              "1f: scene without states emits zero state v2 lines");
    }
}

// Test 2: Old parser emulation (v2 state lines ignored) yields key 0 byte-identical to scene without states.
static void testOldParserCompatibility() {
    std::printf("\n=== Test 2: Old parser compatibility (key 0 byte-identical) ===\n");
    const std::string plainTxt = makeDoorSceneBaseText(false, false);
    const std::string stateTxt = makeDoorSceneBaseText(false, true)
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
        + "#@verbroom-editor-v2 stateSet 1 1 group \"Door A\" Open_aperture\n"
        + "#@verbroom-editor-v2 stateSet 1 1 material Heavy_curtain Plaster\n";

    std::istringstream inPlain(plainTxt);
    Scene plain = parseScene(inPlain, "plain");
    std::istringstream inStates(stateTxt);
    Scene withStates = parseScene(inStates, "with_states");
    const std::string serWithStates = serializeScene(withStates);

    // Emulate an older build (0.6.x) parsing the exact serialized text of the scene with states.
    std::istringstream inLegacy(serWithStates);
    Scene legacyParsed = parseScene(inLegacy, "legacy_emulated", ParseSceneOptions{/*parseStates=*/false});
    // Canonicalized plain scene (same serializer first-use material ordering as serWithStates).
    std::istringstream inPlainSer(serializeScene(plain));
    Scene plainCanon = parseScene(inPlainSer, "plain_canon");
    check(!sceneHasStates(legacyParsed), "2a: old parser ignores state v2 records without error");
    check(serializeScene(legacyParsed) == serializeScene(plain),
          "2b: re-serialized old-parsed scene is byte-for-byte identical to scene without states");

    // Base surface material indices (in canonical order) and properties match key 0 identically before compactMaterials.
    bool baseSurfsSame = legacyParsed.walls.size() == plainCanon.walls.size()
        && legacyParsed.floorMat == plainCanon.floorMat && legacyParsed.ceilMat == plainCanon.ceilMat;
    for (size_t i = 0; baseSurfsSame && i < plainCanon.walls.size(); ++i) {
        baseSurfsSame &= legacyParsed.walls[i].mat == plainCanon.walls[i].mat
            && matEqual(legacyParsed.mats[(size_t)legacyParsed.walls[i].mat], plainCanon.mats[(size_t)plainCanon.walls[i].mat]);
    }
    check(baseSurfsSame, "2c: old-parsed base surfaces and material indices match key 0 identically");

    Geo gPlain(plainCanon), gLegacy(legacyParsed);
    check(compareGeoTopology(gPlain, gLegacy, true), "2d: Geo topology of old-parsed scene matches plain scene identically");

    const auto irPlain = renderImpulseMono(plain);
    const auto irLegacy = renderImpulseMono(legacyParsed);
    const bool pcmIdentical = irPlain.size() == irLegacy.size()
        && std::memcmp(irPlain.data(), irLegacy.data(), irPlain.size() * sizeof(float)) == 0;
    check(pcmIdentical, "2e: Engine impulse of old-parsed scene is byte-for-byte identical to plain scene");

    // Future unknown v2 lines are still ignored by the new parser without error.
    std::istringstream inFuture(serWithStates + "#@verbroom-editor-v2 volume 1 \"Hall A\" 0 0 8 5 0 3\n#@verbroom-editor-v2 futureUnknown foo bar\n");
    Scene withFuture = parseScene(inFuture, "future_v2");
    check(statesSemanticEqual(withFuture, withStates) && serializeScene(withFuture) == serWithStates,
          "2f: unknown future v2 records are silently ignored");
}

// Test 3: Limits and validation errors (parser & mutation API), with reasonCode and no scene corruption.
static void testLimitsAndValidation() {
    std::printf("\n=== Test 3: Limits, reasonCode errors, and transactional safety ===\n");
    const std::string base = makeDoorSceneBaseText(false, true);

    // 3.1: 2nd axis
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateAxis 2 \"Curtain\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n",
        "state-axis-limit", "3a: parser rejects 2nd axis");

    // 3.2: duplicate axis 1
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateAxis 1 \"Door2\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n",
        "state-axis-duplicate", "3b: parser rejects duplicate axis id");

    // 3.3: 4th key
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"K0\" pos 0\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"K1\" pos 0.3\n"
        + "#@verbroom-editor-v2 stateKey 1 2 \"K2\" pos 0.6\n"
        + "#@verbroom-editor-v2 stateKey 1 3 \"K3\" pos 1\n",
        "state-key-limit", "3c: parser rejects 4th key");

    // 3.4: 33rd override
    {
        std::ostringstream big;
        big << base;
        for (int i = 0; i < 33; ++i)
            big << "material M" << i << " 0.2 0.2 0.2 0.2 0.2 0.2 0.2 0.1 0.3\n";
        big << "#@verbroom-editor-v2 stateAxis 1 \"Many\" interp linear minMs 50\n"
            << "#@verbroom-editor-v2 stateKey 1 0 \"Base\" pos 0\n"
            << "#@verbroom-editor-v2 stateKey 1 1 \"Alt\" pos 1\n";
        for (int i = 0; i < 33; ++i)
            big << "#@verbroom-editor-v2 stateSet 1 1 material M" << i << " Plaster\n";
        expectParseStateError(big.str(), "state-override-limit", "3d: parser rejects 33rd override");
    }

    // 3.5: key without base key 0
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Half\" pos 0.5\n"
        + "#@verbroom-editor-v2 stateKey 1 2 \"Open\" pos 1\n",
        "state-missing-base-key", "3e: parser rejects keys without base key 0");

    // 3.6: base key 0 with non-zero position
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0.2\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\" pos 1\n",
        "state-base-key-pos-invalid", "3f: parser rejects base key 0 at pos != 0");

    // 3.7: too few keys (only base key 0)
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n",
        "state-too-few-keys", "3g: parser rejects axis with only 1 key");

    // 3.8: duplicate key position
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"A\" pos 0.5\n"
        + "#@verbroom-editor-v2 stateKey 1 2 \"B\" pos 0.5\n",
        "state-key-pos-duplicate", "3h: parser rejects duplicate key position");

    // 3.9: unknown group
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
        + "#@verbroom-editor-v2 stateSet 1 1 group \"Nonexistent Group\" Open_aperture\n",
        "state-unknown-group", "3i: parser rejects unknown group");

    // 3.10: unknown replacement material and unknown target material
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
        + "#@verbroom-editor-v2 stateSet 1 1 group \"Door A\" NoSuchMaterial\n",
        "state-unknown-material", "3j: parser rejects unknown replacement material");
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
        + "#@verbroom-editor-v2 stateSet 1 1 material NoSuchTarget Plaster\n",
        "state-unknown-material", "3k: parser rejects unknown target material");

    // 3.11: position outside [0, 1]
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Bad\" pos 1.05\n",
        "state-key-pos-out-of-range", "3l: parser rejects pos > 1");
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Bad\" pos -0.01\n",
        "state-key-pos-out-of-range", "3m: parser rejects pos < 0");

    // 3.12: minMs outside [0, 2000]
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs -5\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n",
        "state-minms-out-of-range", "3n: parser rejects minMs < 0");
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 2001\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n",
        "state-minms-out-of-range", "3o: parser rejects minMs > 2000");

    // 3.13: invalid interp, override on base key 0, duplicate override target, malformed syntax
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp cubic minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n",
        "state-invalid-interp", "3p: parser rejects invalid interpolation");
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
        + "#@verbroom-editor-v2 stateSet 1 0 group \"Door A\" Open_aperture\n",
        "state-base-key-override", "3q: parser rejects override on base key 0");
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
        + "#@verbroom-editor-v2 stateSet 1 1 group \"Door A\" Open_aperture\n"
        + "#@verbroom-editor-v2 stateSet 1 1 group \"Door A\" Plaster\n",
        "state-override-duplicate", "3r: parser rejects duplicate override target");
    expectParseStateError(
        base
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
        + "#@verbroom-editor-v2 stateSet 1 1 group \"Door A\" Open_aperture trailing_junk\n",
        "state-invalid-syntax", "3s: parser rejects trailing syntax garbage");

    // 3.14: Transactional mutation API checks — scene must remain completely unmodified on error!
    std::istringstream in(base);
    Scene sc = parseScene(in, "mutation_api");
    // Add 33 extra materials to test exact 32/33 boundary.
    for (int i = 0; i < 33; ++i) {
        Material m = sc.mats[0];
        m.name = "ExtraMat_" + std::to_string(i);
        sc.mats.push_back(m);
    }

    auto expectFailNoMutate = [&](const StateValidationResult& r, const char* code, const std::vector<StateAxis>& before, const char* label) {
        const bool ok = !r.ok && r.reasonCode == code && sc.stateAxes == before;
        check(ok, label);
    };

    auto snap = sc.stateAxes;
    expectFailNoMutate(setStateAxis(sc, 2, "Second"), "state-axis-limit", snap, "3t: setStateAxis rejects axis 2 without corrupting scene");
    expectFailNoMutate(setStateAxis(sc, 1, "Door", StateInterp::Linear, -1.0), "state-minms-out-of-range", snap, "3u: setStateAxis rejects negative minMs");
    expectFailNoMutate(setStateAxis(sc, 1, "Door", StateInterp::Linear, 2500.0), "state-minms-out-of-range", snap, "3v: setStateAxis rejects minMs > 2000");

    check(setStateAxis(sc, 1, "Door", StateInterp::Linear, 50.0).ok, "3w: setStateAxis creates axis 1");
    snap = sc.stateAxes;
    expectFailNoMutate(addStateKey(sc, 1, 1.0, "Open"), "state-missing-base-key", snap, "3x: addStateKey rejects non-base key before base key 0");

    int k0 = -1, k1 = -1, k2 = -1;
    check(addStateKey(sc, 1, 0.0, "Closed", &k0).ok && k0 == 0, "3y: addStateKey creates base key 0");
    check(addStateKey(sc, 1, 1.0, "Open", &k1).ok && k1 == 1, "3z: addStateKey creates key 1 at 1.0");
    snap = sc.stateAxes;
    expectFailNoMutate(addStateKey(sc, 1, 1.0, "DupPos"), "state-key-pos-duplicate", snap, "3aa: addStateKey rejects duplicate pos");
    expectFailNoMutate(addStateKey(sc, 1, -0.1, "NegPos"), "state-key-pos-out-of-range", snap, "3ab: addStateKey rejects pos < 0");
    expectFailNoMutate(addStateKey(sc, 1, 1.1, "HighPos"), "state-key-pos-out-of-range", snap, "3ac: addStateKey rejects pos > 1");
    check(addStateKey(sc, 1, 0.5, "Half", &k2).ok && k2 == 2, "3ad: addStateKey creates 3rd key at 0.5");
    snap = sc.stateAxes;
    expectFailNoMutate(addStateKey(sc, 1, 0.75, "Fourth"), "state-key-limit", snap, "3ae: addStateKey rejects 4th key without corrupting scene");
    expectFailNoMutate(removeStateKey(sc, 1, 0), "state-base-key-immutable", snap, "3af: removeStateKey refuses to remove base key 0");

    // Override errors and 32 vs 33 limit.
    StateOverride badGroup{StateOverrideTarget::Group, "NoSuchGroup", -1, 0};
    StateOverride badMat{StateOverrideTarget::Group, "Door A", -1, 999};
    StateOverride badTargetMat{StateOverrideTarget::Material, {}, 999, 0};
    snap = sc.stateAxes;
    expectFailNoMutate(setStateOverride(sc, 1, 0, {StateOverrideTarget::Group, "Door A", -1, 0}), "state-base-key-override", snap, "3ag: setStateOverride rejects base key 0");
    expectFailNoMutate(setStateOverride(sc, 1, 1, badGroup), "state-unknown-group", snap, "3ah: setStateOverride rejects unknown group");
    expectFailNoMutate(setStateOverride(sc, 1, 1, badMat), "state-unknown-material", snap, "3ai: setStateOverride rejects unknown replacement mat");
    expectFailNoMutate(setStateOverride(sc, 1, 1, badTargetMat), "state-unknown-material", snap, "3aj: setStateOverride rejects unknown target mat");

    bool added32 = true;
    for (int i = 0; i < 32; ++i)
        added32 &= setStateOverride(sc, 1, 1, {StateOverrideTarget::Material, {}, 5 + i, 0}).ok;
    check(added32 && sc.stateAxes[0].keys[2].overrides.size() == 32, "3ak: 32 distinct overrides accepted on key 1");
    // Updating an existing target at 32/32 succeeds without growing count.
    check(setStateOverride(sc, 1, 1, {StateOverrideTarget::Material, {}, 5, 1}).ok
          && sc.stateAxes[0].keys[2].overrides.size() == 32,
          "3al: updating existing override at limit 32 succeeds in-place");
    snap = sc.stateAxes;
    expectFailNoMutate(setStateOverride(sc, 1, 1, {StateOverrideTarget::Material, {}, 5 + 32, 0}),
                       "state-override-limit", snap, "3am: 33rd override rejected without corrupting scene");
    check(validateSceneStates(sc).ok, "3an: scene remains completely valid after all rejected operations");
}

// Test 4: compactMaterials retains materials referenced only in state keys and remaps indices cleanly.
static void testCompactMaterials() {
    std::printf("\n=== Test 4: compactMaterials retains state-only materials ===\n");
    std::string txt = makeDoorSceneBaseText(false, true)
        + "material Unused_garbage 0.5 0.5 0.5 0.5 0.5 0.5 0.5 0.1 0.1\n"
        + "material StateOnlyTarget 0.3 0.3 0.3 0.3 0.3 0.3 0.3 0.1 0.2\n"
        + "material StateOnlyRepl 0.8 0.8 0.8 0.8 0.8 0.8 0.8 0.2 0.4\n"
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
        + "#@verbroom-editor-v2 stateSet 1 1 group \"Door A\" Open_aperture\n"
        + "#@verbroom-editor-v2 stateSet 1 1 material StateOnlyTarget StateOnlyRepl\n";

    std::istringstream in(txt);
    Scene sc = parseScene(in, "compact_test");
    const size_t beforeCount = sc.mats.size();
    compactMaterials(sc);

    auto hasMat = [&](const std::string& n) {
        for (const auto& m : sc.mats) if (m.name == n) return true;
        return false;
    };
    check(sc.mats.size() < beforeCount && !hasMat("Unused_garbage") && !hasMat("Acoustic_panel"),
          "4a: unreferenced materials are dropped by compactMaterials");
    check(hasMat("Plaster") && hasMat("Wooden_door") && hasMat("Heavy_curtain"),
          "4b: base materials survive compactMaterials");
    check(hasMat("Open_aperture") && hasMat("StateOnlyTarget") && hasMat("StateOnlyRepl"),
          "4c: materials referenced only in state keys (target and replacement) survive compactMaterials");

    const auto& ovs = sc.stateAxes[0].keys[1].overrides;
    check(ovs.size() == 2
          && ovs[0].mat >= 0 && ovs[0].mat < (int)sc.mats.size() && sc.mats[(size_t)ovs[0].mat].name == "Open_aperture"
          && ovs[1].targetMat >= 0 && ovs[1].targetMat < (int)sc.mats.size() && sc.mats[(size_t)ovs[1].targetMat].name == "StateOnlyTarget"
          && ovs[1].mat >= 0 && ovs[1].mat < (int)sc.mats.size() && sc.mats[(size_t)ovs[1].mat].name == "StateOnlyRepl",
          "4d: state override material indices remapped accurately");
    check(validateSceneStates(sc).ok, "4e: scene passes validateSceneStates after compactMaterials");
    const std::string s1 = serializeScene(sc);
    std::istringstream in2(s1);
    Scene reloaded = parseScene(in2, "compact_reloaded");
    check(reloaded.stateAxes == sc.stateAxes && serializeScene(reloaded) == s1,
          "4f: compacted state scene round-trips identically");
}

// Embedded T0-equivalent S1, S2, S4 scene builders (always executed on CI even without out/R070/T0/).
static std::string makeS1Text(bool openKey, bool withStateRecords) {
    std::ostringstream o;
    o << "sr 48000\nlength 3.0\nheight 3.2\ntemp 20\nhumidity 50\norder 2\nrays 100000\nseed 101\ndetect_radius 0.8\ndiffraction 1\n"
      << "material Control_wall 0.25 0.35 0.50 0.60 0.65 0.65 0.60 0.15 0.50\nclass Control_wall 5\n"
      << "material Live_wall 0.12 0.10 0.08 0.08 0.09 0.10 0.10 0.10 0.40\nclass Live_wall 2\n"
      << "material Studio_partition 0.10 0.10 0.08 0.08 0.09 0.10 0.10 0.08 0.35\nclass Studio_partition 0\n"
      << "material Parquet_floor 0.15 0.11 0.10 0.07 0.06 0.07 0.07 0.05 0.30\nclass Parquet_floor 2\n"
      << "material Carpet 0.05 0.10 0.25 0.45 0.65 0.70 0.70 0.20 0.60\nclass Carpet 4\n"
      << "material Ceiling_tiles 0.10 0.30 0.55 0.70 0.75 0.75 0.70 0.10 0.50\nclass Ceiling_tiles 5\n";
    if (!openKey || withStateRecords)
        o << "material Wooden_door 0.14 0.10 0.06 0.08 0.10 0.10 0.10 0.10 0.30\nclass Wooden_door 2\ntransmit Wooden_door 12 15 17 19 21 22 22\n";
    if (openKey || withStateRecords)
        o << "material Open_aperture 0 0 0 0 0 0 0 0 0\nclass Open_aperture 7\ntransmit Open_aperture 0 0 0 0 0 0 0\n";
    o << "floor Parquet_floor\nceiling Live_wall\n#@verbroom-editor-v2 ceilingExtent walls\n"
      << "zone floor Carpet 0 0 5 0 5 6 0 6\nzone ceiling Ceiling_tiles 0 0 5 0 5 6 0 6\n"
      << "wall 0 0 5 0 Control_wall\nwall 5 0 12 0 Live_wall\nwall 12 0 12 6 Live_wall\n"
      << "wall 12 6 5 6 Live_wall\nwall 5 6 0 6 Control_wall\nwall 0 6 0 0 Control_wall\n"
      << "wall 5 0 5 2.3 Studio_partition\nwall 5 3.7 5 6 Studio_partition\n"
      << "wall 5 2.3 5 3.7 Studio_partition 2.2 3.2\n"
      << "wall 5 2.3 5 3.7 " << (openKey ? "Open_aperture" : "Wooden_door") << " 0 2.2\n"
      << "listener 2.5 3.0 1.4 0\nsource Live_Src 8.5 3.0 1.5 180 0 0 0\n"
      << "receiver L 2.5 3.09 1.4 30 0.5 0 0\nreceiver R 2.5 2.91 1.4 -30 0.5 0 0\n"
      << "#@verbroom-editor-v1 wall 9 \"Studio Door\" \"Studio_Door\" 0 0\n";
    if (withStateRecords) {
        o << "#@verbroom-editor-v2 stateAxis 1 \"Studio_Door\" interp linear minMs 50\n"
          << "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n"
          << "#@verbroom-editor-v2 stateKey 1 1 \"Open\" pos 1\n"
          << "#@verbroom-editor-v2 stateSet 1 1 group \"Studio_Door\" Open_aperture\n";
    }
    return o.str();
}

static std::string makeS2Text(int keyMode /*0=Closed,1=Half,2=Open*/, bool withStateRecords) {
    std::ostringstream o;
    const char* curMat = keyMode == 0 ? "Curtain_heavy_wall" : keyMode == 1 ? "Curtain_light_wall" : "Plaster";
    o << "sr 48000\nlength 6.5\nheight 7.0\ntemp 20\nhumidity 50\norder 2\nrays 60000\nseed 102\ndetect_radius 0.5\ndiffraction 1\n"
      << "material Parquet_floor 0.15 0.11 0.10 0.07 0.06 0.07 0.07 0.05 0.30\nclass Parquet_floor 2\n"
      << "material Plaster 0.02 0.03 0.04 0.05 0.06 0.07 0.08 0.05 0.40\nclass Plaster 0\n";
    if (keyMode == 0 || withStateRecords)
        o << "material Curtain_heavy_wall 0.35 0.55 0.72 0.80 0.82 0.80 0.75 0.20 0.60\nclass Curtain_heavy_wall 4\n";
    if (keyMode == 1 || withStateRecords)
        o << "material Curtain_light_wall 0.15 0.25 0.35 0.42 0.46 0.48 0.45 0.15 0.50\nclass Curtain_light_wall 4\n";
    o << "floor Parquet_floor\nceiling Plaster\n#@verbroom-editor-v2 ceilingExtent walls\n"
      << "wall 0 0 2 0 Plaster\nwall 2 0 12 0 " << curMat << "\nwall 12 0 14 0 Plaster\n"
      << "wall 14 0 14 2 Plaster\nwall 14 2 14 16 " << curMat << "\nwall 14 16 14 18 Plaster\n"
      << "wall 14 18 0 18 Plaster\nwall 0 18 0 16 Plaster\nwall 0 16 0 2 " << curMat << "\n"
      << "wall 0 2 0 0 Plaster\n"
      << "listener 7.0 6.0 1.4 90\nsource Stage_Src 7.0 14.0 1.6 -90 0 0 0\n"
      << "receiver L 6.91 6.0 1.4 120 0.5 0 0\nreceiver R 7.09 6.0 1.4 60 0.5 0 0\n"
      << "#@verbroom-editor-v1 wall 1 \"Curtain Rear\" \"Wall_Curtain\" 0 0\n"
      << "#@verbroom-editor-v1 wall 4 \"Curtain East\" \"Wall_Curtain\" 0 0\n"
      << "#@verbroom-editor-v1 wall 8 \"Curtain West\" \"Wall_Curtain\" 0 0\n";
    if (withStateRecords) {
        o << "#@verbroom-editor-v2 stateAxis 1 \"Curtain\" interp linear minMs 50\n"
          << "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n"
          << "#@verbroom-editor-v2 stateKey 1 1 \"Half\" pos 0.5\n"
          << "#@verbroom-editor-v2 stateKey 1 2 \"Open\" pos 1\n"
          << "#@verbroom-editor-v2 stateSet 1 1 group \"Wall_Curtain\" Curtain_light_wall\n"
          << "#@verbroom-editor-v2 stateSet 1 2 group \"Wall_Curtain\" Plaster\n";
    }
    return o.str();
}

static std::string makeS4Text(bool openKey, bool withStateRecords) {
    std::ostringstream o;
    const char* doorMat = openKey ? "Open_aperture" : "Corridor_door";
    o << "sr 48000\nlength 6.0\nheight 6.5\ntemp 20\nhumidity 50\norder 2\nrays 100000\nseed 104\ndetect_radius 0.9\ndiffraction 1\n"
      << "material HallA_wall 0.30 0.35 0.45 0.50 0.55 0.55 0.50 0.20 0.55\nclass HallA_wall 5\n"
      << "material Corridor_wall 0.04 0.05 0.06 0.06 0.07 0.08 0.08 0.10 0.40\nclass Corridor_wall 0\n"
      << "material HallB_wall 0.04 0.04 0.05 0.05 0.06 0.06 0.07 0.05 0.30\nclass HallB_wall 0\n"
      << "material Studio_partition 0.06 0.08 0.08 0.08 0.09 0.10 0.10 0.05 0.35\nclass Studio_partition 0\n"
      << "material Carpet 0.05 0.10 0.25 0.45 0.65 0.70 0.70 0.20 0.60\nclass Carpet 4\n"
      << "material Ceiling_tiles 0.10 0.30 0.55 0.70 0.75 0.75 0.70 0.10 0.50\nclass Ceiling_tiles 5\n";
    if (!openKey || withStateRecords)
        o << "material Corridor_door 0.14 0.12 0.10 0.10 0.10 0.11 0.11 0.15 0.45\nclass Corridor_door 2\ntransmit Corridor_door 7 8 9 9.5 10 10.5 10.5\n";
    if (openKey || withStateRecords)
        o << "material Open_aperture 0 0 0 0 0 0 0 0 0\nclass Open_aperture 7\ntransmit Open_aperture 0 0 0 0 0 0 0\n";
    o << "floor HallB_wall\nceiling HallB_wall\n#@verbroom-editor-v2 ceilingExtent walls\n"
      << "zone floor Carpet 0 0 8 0 8 8 0 8\nzone ceiling Ceiling_tiles 0 0 8 0 8 8 0 8\n"
      << "wall 0 0 8 0 HallA_wall\nwall 8 0 8 2.8 HallA_wall\nwall 8 2.8 10.5 2.8 Corridor_wall\n"
      << "wall 10.5 2.8 10.5 -5 HallB_wall\nwall 10.5 -5 28.5 -5 HallB_wall\nwall 28.5 -5 28.5 13 HallB_wall\n"
      << "wall 28.5 13 10.5 13 HallB_wall\nwall 10.5 13 10.5 5.2 HallB_wall\nwall 10.5 5.2 8 5.2 Corridor_wall\n"
      << "wall 8 5.2 8 8 HallA_wall\nwall 8 8 0 8 HallA_wall\nwall 0 8 0 0 HallA_wall\n"
      << "wall 8 2.8 8 5.2 Studio_partition 2.8 6.5\nwall 10.5 2.8 10.5 5.2 Studio_partition 2.8 6.5\n"
      << "wall 8 2.8 8 5.2 " << doorMat << " 0 2.8\nwall 10.5 2.8 10.5 5.2 " << doorMat << " 0 2.8\n"
      << "listener 5.8 4.0 1.4 0\nsource HallB_Src 11.7 4.0 1.5 180 0.5 0 0\n"
      << "receiver L 5.8 4.09 1.4 30 0.5 0 0\nreceiver R 5.8 3.91 1.4 -30 0.5 0 0\n"
      << "#@verbroom-editor-v1 wall 14 \"Door Hall A\" \"Corridor_Doors\" 0 0\n"
      << "#@verbroom-editor-v1 wall 15 \"Door Hall B\" \"Corridor_Doors\" 0 0\n";
    if (withStateRecords) {
        o << "#@verbroom-editor-v2 stateAxis 1 \"Corridor_Doors\" interp linear minMs 50\n"
          << "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n"
          << "#@verbroom-editor-v2 stateKey 1 1 \"Open\" pos 1\n"
          << "#@verbroom-editor-v2 stateSet 1 1 group \"Corridor_Doors\" Open_aperture\n";
    }
    return o.str();
}

// Test 5: Aperture rule (a) differ=true on legWelds + (b) exclude high-tau overridden walls from buildShells();
// verifies invariance on S1, S2 (legWelds 10/10/10 vs 0.6.2 10/10/4), S4 (shells 1/1 vs 0.6.2 2/1),
// plus minimal door/opaque-door/plate cases and bit-identical baseline without states.
static void testApertureRule() {
    std::printf("\n=== Test 5: Aperture rule (legWelds differ=true, buildShells exclusion, S1/S2/S4, no-state identity) ===\n");
    // 5a-5e: Minimal door scene (full-height and with transom) + opaque-vs-open door sealing.
    for (bool withTransom : {false, true}) {
        std::string txt = makeDoorSceneBaseText(withTransom, true)
            + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
            + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
            + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
            + "#@verbroom-editor-v2 stateSet 1 1 group \"Door A\" Open_aperture\n";
        std::istringstream in(txt);
        Scene sc = parseScene(in, withTransom ? "door_transom" : "door_full");
        const StateSurfaceMask mask = computeStateSurfaceMask(sc);
        check(mask.active && mask.wallOverridden(5) && mask.wallExcludedFromShells(5) && !mask.wallOverridden(4),
              withTransom ? "5a(transom): mask marks overridden door wall and excludes high-tau door from shells"
                          : "5a(full): mask marks overridden door wall and excludes high-tau door from shells");

        Scene eff0 = buildStateKeyScene(sc, 1, 0);
        Scene eff1 = buildStateKeyScene(sc, 1, 1);
        Geo gOrig(sc);
        Geo g0(eff0, &mask);
        Geo g1(eff1, &mask);

        check(compareGeoTopology(gOrig, g0, true),
              withTransom ? "5b(transom): Geo(sc) matches Geo(eff0, &mask) identically" : "5b(full): Geo(sc) matches Geo(eff0, &mask) identically");
        check(compareGeoTopology(g0, g1, false),
              withTransom ? "5c(transom): welds, legWelds, shells, jRays identical between Closed and Open"
                          : "5c(full): welds, legWelds, shells, jRays identical between Closed and Open");

        // Closed door still enforces sqrt(tau) through jRays (no unattenuated leakage at jamb!),
        // whereas open door allows unattenuated diffraction around the jamb.
        DiffPath dpClosed, dpOpen;
        const Vec3 S{2.0, 1.0, 1.2}, R{6.0, 2.8, 1.2};
        const bool okClosed = diffractedPath(g0, S, R, speedOfSound(sc.tempC), dpClosed);
        const bool okOpen = diffractedPath(g1, S, R, speedOfSound(sc.tempC), dpOpen);
        check(okClosed && okOpen && dpOpen.amp[3] > dpClosed.amp[3] * 3.0f,
              withTransom ? "5d(transom): closed door attenuates jamb diffraction by sqrt(tau), open passes freely"
                          : "5d(full): closed door attenuates jamb diffraction by sqrt(tau), open passes freely");
    }

    // 5e: Opaque closed door matching neighbor material (Plaster -> Open_aperture): legWelds & shells invariant, zero jamb leakage.
    {
        std::string txt = makeDoorSceneBaseText(false, true)
            + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
            + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
            + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
            + "#@verbroom-editor-v2 stateSet 1 1 group \"Door A\" Open_aperture\n";
        std::istringstream in(txt);
        Scene sc = parseScene(in, "opaque_door");
        sc.walls[5].mat = 0;  // same opaque Plaster as neighbor partition in Key 0!
        const StateSurfaceMask mask = computeStateSurfaceMask(sc);
        Scene eff0 = buildStateKeyScene(sc, 1, 0);
        Scene eff1 = buildStateKeyScene(sc, 1, 1);
        Geo g0(eff0, &mask), g1(eff1, &mask);
        check(compareGeoTopology(g0, g1, false), "5e: opaque same-material door vs Open_aperture keeps identical legWelds and shells");
        DiffPath dpClosed, dpOpen;
        const Vec3 S{2.0, 1.0, 1.2}, R{6.0, 2.8, 1.2};
        const bool okClosed = diffractedPath(g0, S, R, speedOfSound(sc.tempC), dpClosed);
        const bool okOpen = diffractedPath(g1, S, R, speedOfSound(sc.tempC), dpOpen);
        check(!okClosed && okOpen, "5f: fully opaque closed door (tau=0) has zero jamb leakage; open key diffracts");
    }

    // 5g: T0 S1 (Studio Door): static 0.6.2 vs states
    {
        std::istringstream is0(makeS1Text(false, false)), is1(makeS1Text(true, false)), isSt(makeS1Text(false, true));
        Scene s0 = parseScene(is0, "S1_static_closed"), s1 = parseScene(is1, "S1_static_open"), sSt = parseScene(isSt, "S1_states");
        Geo gStatic0(s0), gStatic1(s1);
        const StateSurfaceMask mask = computeStateSurfaceMask(sSt);
        Scene e0 = buildStateKeyScene(sSt, 1, 0), e1 = buildStateKeyScene(sSt, 1, 1);
        Geo gSt0(e0, &mask), gSt1(e1, &mask);
        std::printf("  S1 no-state: Closed(welds=%zu free=%d legWelds=%zu shells=%zu) Open(welds=%zu free=%d legWelds=%zu shells=%zu)\n",
                    gStatic0.welds.size(), gStatic0.weldCounts.freeEdges, gStatic0.legWelds.size(), gStatic0.shells.size(),
                    gStatic1.welds.size(), gStatic1.weldCounts.freeEdges, gStatic1.legWelds.size(), gStatic1.shells.size());
        std::printf("  S1 states:   Closed(welds=%zu free=%d legWelds=%zu shells=%zu) Open(welds=%zu free=%d legWelds=%zu shells=%zu)\n",
                    gSt0.welds.size(), gSt0.weldCounts.freeEdges, gSt0.legWelds.size(), gSt0.shells.size(),
                    gSt1.welds.size(), gSt1.weldCounts.freeEdges, gSt1.legWelds.size(), gSt1.shells.size());
        check(gStatic0.legWelds.size() == 9 && gStatic1.legWelds.size() == 9 && gStatic0.shells.size() == 0 && gStatic1.shells.size() == 0,
              "5g: S1 without states matches 0.6.2 baseline (legWelds 9/9, shells 0/0)");
        check(gSt0.legWelds.size() == 9 && gSt1.legWelds.size() == 9 && gSt0.shells.size() == 0 && gSt1.shells.size() == 0
              && compareGeoTopology(gSt0, gSt1, false),
              "5h: S1 with states has identical welds/legWelds/shells across Closed and Open (9/9, 0/0)");
    }

    // 5i-5j: T0 S2 (Curtain, 3 keys): without states 10/10/4, with states 10/10/10!
    {
        std::istringstream is0(makeS2Text(0, false)), is1(makeS2Text(1, false)), is2(makeS2Text(2, false)), isSt(makeS2Text(0, true));
        Scene s0 = parseScene(is0, "S2_static_closed"), s1 = parseScene(is1, "S2_static_half"), s2 = parseScene(is2, "S2_static_open"), sSt = parseScene(isSt, "S2_states");
        Geo gStatic0(s0), gStatic1(s1), gStatic2(s2);
        const StateSurfaceMask mask = computeStateSurfaceMask(sSt);
        Scene e0 = buildStateKeyScene(sSt, 1, 0), e1 = buildStateKeyScene(sSt, 1, 1), e2 = buildStateKeyScene(sSt, 1, 2);
        Geo gSt0(e0, &mask), gSt1(e1, &mask), gSt2(e2, &mask);
        std::printf("  S2 no-state: Closed(legWelds=%zu shells=%zu) Half(legWelds=%zu shells=%zu) Open(legWelds=%zu shells=%zu)\n",
                    gStatic0.legWelds.size(), gStatic0.shells.size(), gStatic1.legWelds.size(), gStatic1.shells.size(), gStatic2.legWelds.size(), gStatic2.shells.size());
        std::printf("  S2 states:   Closed(legWelds=%zu shells=%zu) Half(legWelds=%zu shells=%zu) Open(legWelds=%zu shells=%zu)\n",
                    gSt0.legWelds.size(), gSt0.shells.size(), gSt1.legWelds.size(), gSt1.shells.size(), gSt2.legWelds.size(), gSt2.shells.size());
        check(gStatic0.legWelds.size() == 10 && gStatic1.legWelds.size() == 10 && gStatic2.legWelds.size() == 4
              && gStatic0.shells.size() == 0 && gStatic1.shells.size() == 0 && gStatic2.shells.size() == 0,
              "5i: S2 without states stays bit-identical to 0.6.2 (legWelds 10/10/4, shells 0/0/0)");
        check(gSt0.legWelds.size() == 10 && gSt1.legWelds.size() == 10 && gSt2.legWelds.size() == 10
              && gSt0.shells.size() == 0 && gSt1.shells.size() == 0 && gSt2.shells.size() == 0
              && !mask.wallExcludedFromShells(1) && !mask.wallExcludedFromShells(4) && !mask.wallExcludedFromShells(8)
              && compareGeoTopology(gSt0, gSt1, false) && compareGeoTopology(gSt0, gSt2, false),
              "5j: S2 with states keeps identical legWelds=10 and shells=0 across all 3 keys (Closed/Half/Open)");
    }

    // 5k-5l: T0 S4 (Two Halls + Corridor): without states shells 2/1, with states shells 1/1!
    {
        std::istringstream is0(makeS4Text(false, false)), is1(makeS4Text(true, false)), isSt(makeS4Text(false, true));
        Scene s0 = parseScene(is0, "S4_static_closed"), s1 = parseScene(is1, "S4_static_open"), sSt = parseScene(isSt, "S4_states");
        Geo gStatic0(s0), gStatic1(s1);
        const StateSurfaceMask mask = computeStateSurfaceMask(sSt);
        Scene e0 = buildStateKeyScene(sSt, 1, 0), e1 = buildStateKeyScene(sSt, 1, 1);
        Geo gSt0(e0, &mask), gSt1(e1, &mask);
        std::printf("  S4 no-state: Closed(welds=%zu legWelds=%zu shells=%zu) Open(welds=%zu legWelds=%zu shells=%zu)\n",
                    gStatic0.welds.size(), gStatic0.legWelds.size(), gStatic0.shells.size(),
                    gStatic1.welds.size(), gStatic1.legWelds.size(), gStatic1.shells.size());
        std::printf("  S4 states:   Closed(welds=%zu legWelds=%zu shells=%zu) Open(welds=%zu legWelds=%zu shells=%zu)\n",
                    gSt0.welds.size(), gSt0.legWelds.size(), gSt0.shells.size(),
                    gSt1.welds.size(), gSt1.legWelds.size(), gSt1.shells.size());
        check(gStatic0.legWelds.size() == 18 && gStatic1.legWelds.size() == 18
              && gStatic0.shells.size() == 2 && gStatic1.shells.size() == 1,
              "5k: S4 without states stays bit-identical to 0.6.2 (legWelds 18/18, shells 2/1)");
        check(gSt0.legWelds.size() == 18 && gSt1.legWelds.size() == 18
              && gSt0.shells.size() == 1 && gSt1.shells.size() == 1
              && mask.wallExcludedFromShells(14) && mask.wallExcludedFromShells(15)
              && compareGeoTopology(gSt0, gSt1, false),
              "5l: S4 with states keeps identical legWelds=18 and shells=1 across Closed and Open");
    }

    // 5m: Overridden horizontal plate keeps identical legWelds across keys when material matches/differs from wall.
    {
        std::string txt = makeDoorSceneBaseText(false, true);
        txt += "zone ceiling Plaster at 1.8 0 0 4 0 4 2 0 2\n"
               "#@verbroom-editor-v1 ceiling-zone 0 \"Canopy\" \"Panel\" 0 0\n"
               "#@verbroom-editor-v2 stateAxis 1 \"Treatment\" interp linear minMs 50\n"
               "#@verbroom-editor-v2 stateKey 1 0 \"Live\"\n"
               "#@verbroom-editor-v2 stateKey 1 1 \"Dead\"\n"
               "#@verbroom-editor-v2 stateSet 1 1 group \"Panel\" Acoustic_panel\n";
        std::istringstream in(txt);
        Scene sc = parseScene(in, "plate_state");
        const StateSurfaceMask mask = computeStateSurfaceMask(sc);
        Geo g0(buildStateKeyScene(sc, 1, 0), &mask), g1(buildStateKeyScene(sc, 1, 1), &mask);
        check(compareGeoTopology(g0, g1, false), "5m: overridden plate keeps identical welds/legWelds/shells across keys");
    }

    // 5n-5o: Without states, welding behavior is completely unchanged (matches E6 box/stacked-panel invariants).
    {
        Scene box;
        box.mats = surfacePresets();
        box.floorMat = 0;
        box.ceilMat = 0;
        box.height = 3.0;
        box.walls = {{0, 0, 4, 0, 0}, {4, 0, 4, 4, 0}, {4, 4, 0, 4, 0}, {0, 4, 0, 0, 0}};
        Geo gBox(box);
        check(!gBox.stateMask.active && gBox.weldCounts.freeEdges == 0 && gBox.legWelds.size() == 4,
              "5n: closed box without states keeps exact baseline welding (0 free edges, 4 legWelds)");

        box.walls[0] = {0, 0, 4, 0, presetIndexByName("Concrete"), 0, 1.2};
        box.walls.push_back({0, 0, 4, 0, presetIndexByName("Glass_window"), 1.2, 1e9});
        Geo gStacked(box);
        bool foundCoplanar = false;
        for (const auto& w : gStacked.welds)
            if (!w.vertical && w.kind == 1 && approx(w.A.z, 1.2) && approx(w.B.z, 1.2)) foundCoplanar = true;
        check(foundCoplanar, "5o: stacked panels without states still form coplanar weld (unchanged)");
    }
}

// Test 6: Effective scene of key 1 (and T0 S1/S2/S4 keys) matches static scenes (geometry, materials, audio).
static void testEffectiveKeyScene() {
    std::printf("\n=== Test 6: Effective scene helper matches static key scenes (incl. T0 S1/S2/S4) ===\n");
    std::string stateTxt = makeDoorSceneBaseText(false, true)
        + "#@verbroom-editor-v2 stateAxis 1 \"Door\" interp linear minMs 50\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
        // Precedence test: wall 3 has base mat Heavy_curtain AND group `Curtain "A"`.
        // Material override maps Heavy_curtain -> Plaster, while group override maps `Curtain "A"` -> Acoustic_panel.
        // Group override must win over material override regardless of declaration order!
        + "#@verbroom-editor-v2 stateSet 1 1 group \"Curtain \\\"A\\\"\" Acoustic_panel\n"
        + "#@verbroom-editor-v2 stateSet 1 1 group \"Door A\" Open_aperture\n"
        + "#@verbroom-editor-v2 stateSet 1 1 material Heavy_curtain Plaster\n";
    std::istringstream inS(stateTxt);
    Scene sc = parseScene(inS, "eff_source");

    // Static scene built directly with key 1's materials (wall 3 = Acoustic_panel, wall 5 = Open_aperture).
    std::istringstream inStatic(makeDoorSceneBaseText(false, true));
    Scene staticKey1 = parseScene(inStatic, "static_key1");
    auto findMatIdx = [](const Scene& s, const std::string& n) {
        for (size_t i = 0; i < s.mats.size(); ++i) if (s.mats[i].name == n) return (int)i;
        return -1;
    };
    staticKey1.walls[3].mat = findMatIdx(staticKey1, "Acoustic_panel");
    staticKey1.walls[5].mat = findMatIdx(staticKey1, "Open_aperture");
    compactMaterials(staticKey1);

    Scene eff0 = buildStateKeyScene(sc, 1, 0, true);
    Scene eff1 = buildStateKeyScene(sc, 1, 1, true);

    check(!sceneHasStates(eff0) && !sceneHasStates(eff1), "6a: effective key scenes have no stateAxes");
    check(eff1.walls.size() == staticKey1.walls.size()
          && eff1.mats[(size_t)eff1.walls[3].mat].name == "Acoustic_panel"
          && eff1.mats[(size_t)eff1.walls[5].mat].name == "Open_aperture",
          "6b: key 1 applies group overrides with priority over material overrides");
    check(serializeScene(eff1) == serializeScene(staticKey1),
          "6c: serialized effective scene of key 1 is byte-for-byte identical to static key-1 scene");

    const auto irEff1 = renderImpulseMono(eff1);
    const auto irStatic1 = renderImpulseMono(staticKey1);
    const auto irEff0 = renderImpulseMono(eff0);
    const bool exactMatch = irEff1.size() == irStatic1.size()
        && std::memcmp(irEff1.data(), irStatic1.data(), irEff1.size() * sizeof(float)) == 0;
    check(exactMatch, "6d: Engine impulse of effective key-1 scene is byte-for-byte identical to static key-1 scene");

    double e0 = 0.0, e1 = 0.0;
    bool finiteOk = true;
    for (float v : irEff0) { finiteOk &= std::isfinite(v); e0 += (double)v * v; }
    for (float v : irEff1) { finiteOk &= std::isfinite(v); e1 += (double)v * v; }
    check(finiteOk && e0 > 0.0 && e1 > e0,
          "6e: impulses are finite and non-silent, and opening the door increases transmitted energy");

    // Non-throwing tryBuildStateKeyScene reports reasonCode for missing axis / key.
    Scene dummy;
    StateValidationResult err;
    check(!tryBuildStateKeyScene(sc, 2, 0, dummy, &err) && err.reasonCode == "state-axis-not-found",
          "6f: tryBuildStateKeyScene reports state-axis-not-found");
    check(!tryBuildStateKeyScene(sc, 1, 9, dummy, &err) && err.reasonCode == "state-key-not-found",
          "6g: tryBuildStateKeyScene reports state-key-not-found");

    // Verify S1, S2 (3 keys), and S4 effective scenes match static scenes byte-for-byte in serializeScene.
    {
        std::istringstream iS1(makeS1Text(false, true)), iS1c(makeS1Text(false, false)), iS1o(makeS1Text(true, false));
        Scene s1 = parseScene(iS1, "s1"), s1c = parseScene(iS1c, "s1c"), s1o = parseScene(iS1o, "s1o");
        check(serializeScene(buildStateKeyScene(s1, 1, 0, true)) == serializeScene(s1c)
              && serializeScene(buildStateKeyScene(s1, 1, 1, true)) == serializeScene(s1o),
              "6h: S1 effective scenes (key 0, key 1) match static S1_Closed and S1_Open byte-for-byte");

        std::istringstream iS2(makeS2Text(0, true)), iS2c(makeS2Text(0, false)), iS2h(makeS2Text(1, false)), iS2o(makeS2Text(2, false));
        Scene s2 = parseScene(iS2, "s2"), s2c = parseScene(iS2c, "s2c"), s2h = parseScene(iS2h, "s2h"), s2o = parseScene(iS2o, "s2o");
        check(serializeScene(buildStateKeyScene(s2, 1, 0, true)) == serializeScene(s2c)
              && serializeScene(buildStateKeyScene(s2, 1, 1, true)) == serializeScene(s2h)
              && serializeScene(buildStateKeyScene(s2, 1, 2, true)) == serializeScene(s2o),
              "6i: S2 effective scenes (keys 0, 1, 2) match static S2_Closed, S2_Half, and S2_Open byte-for-byte");

        std::istringstream iS4(makeS4Text(false, true)), iS4c(makeS4Text(false, false)), iS4o(makeS4Text(true, false));
        Scene s4 = parseScene(iS4, "s4"), s4c = parseScene(iS4c, "s4c"), s4o = parseScene(iS4o, "s4o");
        check(serializeScene(buildStateKeyScene(s4, 1, 0, true)) == serializeScene(s4c)
              && serializeScene(buildStateKeyScene(s4, 1, 1, true)) == serializeScene(s4o),
              "6j: S4 effective scenes (key 0, key 1) match static S4_Closed and S4_Open byte-for-byte");
    }

    // When out/R070/T0/scenes/*.txt fixtures are present on disk, verify against the actual T0 files directly!
    auto readFileStr = [](const char* path, std::string& out) {
        std::ifstream f(path);
        if (!f) return false;
        std::ostringstream buf;
        buf << f.rdbuf();
        out = buf.str();
        return true;
    };
    std::string tS1c, tS1o, tS2c, tS2h, tS2o, tS4c, tS4o;
    if (readFileStr("out/R070/T0/scenes/S1_Closed.txt", tS1c)
        && readFileStr("out/R070/T0/scenes/S1_Open.txt", tS1o)
        && readFileStr("out/R070/T0/scenes/S2_Closed.txt", tS2c)
        && readFileStr("out/R070/T0/scenes/S2_Half.txt", tS2h)
        && readFileStr("out/R070/T0/scenes/S2_Open.txt", tS2o)
        && readFileStr("out/R070/T0/scenes/S4_Closed.txt", tS4c)
        && readFileStr("out/R070/T0/scenes/S4_Open.txt", tS4o)) {
        auto parseStr = [](const std::string& t, const char* name) { std::istringstream is(t); return parseScene(is, name); };
        const Scene fS1c = parseStr(tS1c, "T0/S1_Closed"), fS1o = parseStr(tS1o, "T0/S1_Open");
        const Scene fS2c = parseStr(tS2c, "T0/S2_Closed"), fS2h = parseStr(tS2h, "T0/S2_Half"), fS2o = parseStr(tS2o, "T0/S2_Open");
        const Scene fS4c = parseStr(tS4c, "T0/S4_Closed"), fS4o = parseStr(tS4o, "T0/S4_Open");

        // Build state-enabled scenes directly from T0's base files + extra key materials + v2 records.
        const Scene mS1 = parseStr(tS1c
            + "\nmaterial Open_aperture 0 0 0 0 0 0 0 0 0\nclass Open_aperture 7\ntransmit Open_aperture 0 0 0 0 0 0 0\n"
            + "#@verbroom-editor-v2 stateAxis 1 \"Studio_Door\" interp linear minMs 50\n"
            + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
            + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
            + "#@verbroom-editor-v2 stateSet 1 1 group \"Studio_Door\" Open_aperture\n", "T0/S1_states");
        const Scene mS2 = parseStr(tS2c
            + "\nmaterial Curtain_light_wall 0.15 0.25 0.35 0.42 0.46 0.48 0.45 0.15 0.50\nclass Curtain_light_wall 4\n"
            + "#@verbroom-editor-v2 stateAxis 1 \"Curtain\" interp linear minMs 50\n"
            + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n"
            + "#@verbroom-editor-v2 stateKey 1 1 \"Half\" pos 0.5\n"
            + "#@verbroom-editor-v2 stateKey 1 2 \"Open\" pos 1\n"
            + "#@verbroom-editor-v2 stateSet 1 1 group \"Wall_Curtain\" Curtain_light_wall\n"
            + "#@verbroom-editor-v2 stateSet 1 2 group \"Wall_Curtain\" Plaster\n", "T0/S2_states");
        const Scene mS4 = parseStr(tS4c
            + "\nmaterial Open_aperture 0 0 0 0 0 0 0 0 0\nclass Open_aperture 7\ntransmit Open_aperture 0 0 0 0 0 0 0\n"
            + "#@verbroom-editor-v2 stateAxis 1 \"Corridor_Doors\" interp linear minMs 50\n"
            + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\"\n"
            + "#@verbroom-editor-v2 stateKey 1 1 \"Open\"\n"
            + "#@verbroom-editor-v2 stateSet 1 1 group \"Corridor_Doors\" Open_aperture\n", "T0/S4_states");

        check(serializeScene(buildStateKeyScene(mS1, 1, 0, true)) == serializeScene(fS1c)
              && serializeScene(buildStateKeyScene(mS1, 1, 1, true)) == serializeScene(fS1o),
              "6k: actual T0 files S1_Closed/S1_Open match effective scenes byte-for-byte");
        check(serializeScene(buildStateKeyScene(mS2, 1, 0, true)) == serializeScene(fS2c)
              && serializeScene(buildStateKeyScene(mS2, 1, 1, true)) == serializeScene(fS2h)
              && serializeScene(buildStateKeyScene(mS2, 1, 2, true)) == serializeScene(fS2o),
              "6l: actual T0 files S2_Closed/S2_Half/S2_Open match effective scenes byte-for-byte");
        check(serializeScene(buildStateKeyScene(mS4, 1, 0, true)) == serializeScene(fS4c)
              && serializeScene(buildStateKeyScene(mS4, 1, 1, true)) == serializeScene(fS4o),
              "6m: actual T0 files S4_Closed/S4_Open match effective scenes byte-for-byte");

        const StateSurfaceMask maskS2 = computeStateSurfaceMask(mS2);
        const StateSurfaceMask maskS4 = computeStateSurfaceMask(mS4);
        Geo gT0S2_0(fS2c), gT0S2_1(fS2h), gT0S2_2(fS2o);
        Geo gT0S2s_0(buildStateKeyScene(mS2, 1, 0), &maskS2), gT0S2s_1(buildStateKeyScene(mS2, 1, 1), &maskS2), gT0S2s_2(buildStateKeyScene(mS2, 1, 2), &maskS2);
        Geo gT0S4_0(fS4c), gT0S4_1(fS4o);
        Geo gT0S4s_0(buildStateKeyScene(mS4, 1, 0), &maskS4), gT0S4s_1(buildStateKeyScene(mS4, 1, 1), &maskS4);
        check(gT0S2_0.legWelds.size() == 10 && gT0S2_1.legWelds.size() == 10 && gT0S2_2.legWelds.size() == 4
              && gT0S2s_0.legWelds.size() == 10 && gT0S2s_1.legWelds.size() == 10 && gT0S2s_2.legWelds.size() == 10
              && gT0S2s_0.shells.size() == 0 && gT0S2s_1.shells.size() == 0 && gT0S2s_2.shells.size() == 0,
              "6n: actual T0 S2 files confirm legWelds 10/10/4 (no-state) vs 10/10/10 (states), shells 0/0/0");
        check(gT0S4_0.shells.size() == 2 && gT0S4_1.shells.size() == 1
              && gT0S4s_0.shells.size() == 1 && gT0S4s_1.shells.size() == 1
              && gT0S4s_0.legWelds.size() == 18 && gT0S4s_1.legWelds.size() == 18,
              "6o: actual T0 S4 files confirm shells 2/1 (no-state) vs 1/1 (states), legWelds 18/18");
    }
}

// Test 7: .verbroom format 2 (and format 1) XML container preserves state v2 records inside sceneText.
static void testVerbroomFormat2Reload() {
    std::printf("\n=== Test 7: .verbroom format 2 XML sceneText round-trip ===\n");
    std::string stateTxt = makeDoorSceneBaseText(true, true)
        + "#@verbroom-editor-v2 stateAxis 1 \"Door & Curtain\" interp smooth minMs 80\n"
        + "#@verbroom-editor-v2 stateKey 1 0 \"Closed\" pos 0\n"
        + "#@verbroom-editor-v2 stateKey 1 1 \"Mid\" pos 0.4\n"
        + "#@verbroom-editor-v2 stateKey 1 2 \"Open\" pos 1\n"
        + "#@verbroom-editor-v2 stateSet 1 1 group \"Curtain \\\"A\\\"\" Acoustic_panel\n"
        + "#@verbroom-editor-v2 stateSet 1 2 group \"Door A\" Open_aperture\n"
        + "#@verbroom-editor-v2 stateSet 1 2 material Heavy_curtain Plaster\n";
    std::istringstream in(stateTxt);
    Scene original = parseScene(in, "verbroom_src");
    const std::string serialized = serializeScene(original, 6, std::numeric_limits<double>::max_digits10);

    // Format 2 container (same XML layout written by VerbProcessor::getRoomPresetText()).
    const std::string presetXml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<VerbRoomPreset formatVersion=\"2\" pluginVersion=\"0.6.2\">\n"
        "  <VerbState sceneText=\"" + xmlEscapeAttr(serialized) + "\" sceneName=\"Door States\">\n"
        "    <PARAM id=\"mix\" value=\"100.0\"/>\n"
        "  </VerbState>\n"
        "</VerbRoomPreset>\n";

    int fmt = 0;
    std::string extracted;
    check(extractVerbroomSceneText(presetXml, fmt, extracted) && fmt == 2,
          "7a: extracted sceneText from format 2 .verbroom container");
    check(extracted == serialized, "7b: XML escape/unescape preserves sceneText byte-for-byte");

    std::istringstream inReload(extracted);
    Scene reloaded = parseScene(inReload, "verbroom_reload");
    check(statesSemanticEqual(reloaded, original),
          "7c: reloaded format 2 .verbroom preserves all state axes, keys, positions, and overrides");
    check(serializeScene(reloaded, 6, std::numeric_limits<double>::max_digits10) == serialized,
          "7d: re-serialized sceneText after .verbroom reload is byte-for-byte identical");

    // Format 1 container (legacy without states) continues to load cleanly.
    const std::string legacyPlain = serializeScene(buildStateKeyScene(original, 1, 0, true), 6, std::numeric_limits<double>::max_digits10);
    const std::string presetV1 =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<VerbRoomPreset formatVersion=\"1\" pluginVersion=\"0.1.10\">\n"
        "  <VerbState sceneText=\"" + xmlEscapeAttr(legacyPlain) + "\" sceneName=\"Legacy Room\"/>\n"
        "</VerbRoomPreset>\n";
    int fmt1 = 0;
    std::string ext1;
    check(extractVerbroomSceneText(presetV1, fmt1, ext1) && fmt1 == 1, "7e: extracted sceneText from format 1 .verbroom");
    std::istringstream inV1(ext1);
    Scene sV1 = parseScene(inV1, "verbroom_v1");
    check(!sceneHasStates(sV1), "7f: format 1 .verbroom parses cleanly with no state axes");

    // Existing repository fixture test/Flate.verbroom (if present in working directory) parses cleanly.
    std::ifstream flate("test/Flate.verbroom");
    if (flate) {
        std::ostringstream buf;
        buf << flate.rdbuf();
        int fFmt = 0;
        std::string fText;
        check(extractVerbroomSceneText(buf.str(), fFmt, fText) && fFmt == 2,
              "7g: repo fixture test/Flate.verbroom format 2 sceneText extracted");
        std::istringstream inFlate(fText);
        Scene sFlate = parseScene(inFlate, "test/Flate.verbroom");
        check(!sceneHasStates(sFlate) && !sFlate.walls.empty(),
              "7h: repo fixture test/Flate.verbroom parses unchanged without states");
    }
}

int main() {
    testRoundTripAndStability();
    testOldParserCompatibility();
    testLimitsAndValidation();
    testCompactMaterials();
    testApertureRule();
    testEffectiveKeyScene();
    testVerbroomFormat2Reload();
    std::printf("\nscene_states_test summary: %d passed, %d failed\n", gPasses, gFails);
    return gFails == 0 ? 0 : 1;
}
