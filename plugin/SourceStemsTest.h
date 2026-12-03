#pragma once

#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>

// Cross-platform structural comparison of two XML trees (used where the Windows-exported 0.4.0 fixtures cannot be
// compared byte-for-byte because float-to-text rounding differs between C runtimes).
namespace xmlstruct {
inline bool parseNumber(const juce::String& text, double& value) {
    std::istringstream in(text.trim().toStdString());
    in.imbue(std::locale::classic());
    in >> value;
    return !in.fail() && in.peek() == std::istringstream::traits_type::eof();
}

inline bool textEquivalent(const juce::String& a, const juce::String& b, double tolerance) {
    const auto na = a.replace("\r\n", "\n"), nb = b.replace("\r\n", "\n");
    if (na == nb) return true;
    const auto la = juce::StringArray::fromLines(na), lb = juce::StringArray::fromLines(nb);
    if (la.size() != lb.size()) return false;
    for (int lineIdx = 0; lineIdx < la.size(); ++lineIdx) {
        if (la[lineIdx] == lb[lineIdx]) continue;
        const auto ta = juce::StringArray::fromTokens(la[lineIdx], " \t", "");
        const auto tb = juce::StringArray::fromTokens(lb[lineIdx], " \t", "");
        if (ta.size() != tb.size()) return false;
        for (int tok = 0; tok < ta.size(); ++tok) {
            if (ta[tok] == tb[tok]) continue;
            double dx = 0, dy = 0;
            if (!parseNumber(ta[tok], dx) || !parseNumber(tb[tok], dy)
                || std::fabs(dx - dy) > tolerance * std::max(1.0, std::max(std::fabs(dx), std::fabs(dy))))
                return false;
        }
    }
    return true;
}

inline bool equivalent(const juce::XmlElement& a, const juce::XmlElement& b, juce::String& why, double tolerance = 2e-5) {
    if (a.isTextElement() != b.isTextElement()) { why = "text/element mismatch at <" + a.getTagName() + ">"; return false; }
    if (a.isTextElement()) {
        if (a.getText().trim() == b.getText().trim()) return true;
        why = "text differs: " + a.getText().trim() + " vs " + b.getText().trim();
        return false;
    }
    if (a.getTagName() != b.getTagName()) { why = "tag " + a.getTagName() + " vs " + b.getTagName(); return false; }
    if (a.getNumAttributes() != b.getNumAttributes()) {
        why = "<" + a.getTagName() + "> attribute count " + juce::String(a.getNumAttributes()) + " vs " + juce::String(b.getNumAttributes());
        return false;
    }
    for (int i = 0; i < a.getNumAttributes(); ++i) {
        const auto name = a.getAttributeName(i);
        if (!b.hasAttribute(name)) { why = "<" + a.getTagName() + "> missing attribute " + name; return false; }
        const auto x = a.getAttributeValue(i), y = b.getStringAttribute(name);
        if (x == y) continue;
        double dx = 0, dy = 0;
        if (parseNumber(x, dx) && parseNumber(y, dy) && std::fabs(dx - dy) <= tolerance * std::max(1.0, std::max(std::fabs(dx), std::fabs(dy)))) continue;
        if (name == "sceneText" && textEquivalent(x, y, tolerance)) continue;
        why = "<" + a.getTagName() + "> " + name + "=\"" + x + "\" vs \"" + y + "\"";
        return false;
    }
    auto significant = [](const juce::XmlElement* child) {
        while (child != nullptr && child->isTextElement() && child->getText().trim().isEmpty()) child = child->getNextElement();
        return child;
    };
    const auto* ca = significant(a.getFirstChildElement());
    const auto* cb = significant(b.getFirstChildElement());
    for (; ca != nullptr && cb != nullptr; ca = significant(ca->getNextElement()), cb = significant(cb->getNextElement()))
        if (!equivalent(*ca, *cb, why, tolerance)) return false;
    if (ca != nullptr || cb != nullptr) { why = "<" + a.getTagName() + "> child count differs"; return false; }
    return true;
}

inline bool equivalent(const juce::XmlElement* a, const juce::XmlElement* b, juce::String& why) {
    if (a == nullptr || b == nullptr) { why = "XML failed to parse"; return false; }
    return equivalent(*a, *b, why);
}

inline void printByteDiff(const char* label, const juce::String& expected, const juce::String& actual) {
    const auto a = expected.toStdString(), b = actual.toStdString();
    const auto [posA, posB] = std::mismatch(a.begin(), a.end(), b.begin(), b.end());
    if (posA == a.end() && posB == b.end()) return;
    const auto offset = static_cast<std::size_t>(posA - a.begin());
    std::printf("    %s: first difference at UTF-8 byte %zu (0-based, expected %zu bytes, actual %zu bytes)\n"
                "    expected: [%s]\n    actual:   [%s]\n",
                label, offset, a.size(), b.size(), a.substr(offset, 200).c_str(), b.substr(offset, 200).c_str());
}
}

// ST-S1: source metadata in project state and portable presets, plus DSP null tests.
static int testSourceStems() {
    const int before = fails;
    constexpr auto scene =
        "sr 48000\nlength 1\nheight 3\n"
        "material Wood 0.25 0.25 0.25 0.25 0.25 0.25 0.25 0.15 0.3\n"
        "floor Wood\nceiling Wood\n"
        "wall 0 0 6 0 Wood\nwall 6 0 6 5 Wood\nwall 6 5 0 5 Wood\nwall 0 5 0 0 Wood\n"
        "listener 3 2 1.5 90\n"
        "source Strings 1 4 1.3\nsource Winds 3 4 1.5\nsource Brass 5 4 1.8\n"
        "receiver L 2.91 2 1.5 120 0.5\nreceiver R 3.09 2 1.5 60 0.5\n";
    auto makeProcessor = [] {
        auto p = std::make_unique<VerbProcessor>();
        p->setPlayConfigDetails(4, 2, 48000, 128);
        p->setNonRealtime(true);
        p->prepareToPlay(48000, 128);
        p->setTailSettings({8000, false});
        return p;
    };
    auto groups = [](VerbProcessor& p, const std::array<int, 3>& expected) {
        const auto sources = p.getSources();
        return sources.size() == expected.size()
            && std::equal(sources.begin(), sources.end(), expected.begin(),
                          [](const auto& source, int stem) { return source.stem == stem; });
    };
    auto loadPreset = [](VerbProcessor& p, const juce::String& preset) {
        juce::String error;
        if (p.loadRoomPresetText(preset, error)) return waitReady(p, 90);
        std::printf("    preset rejected: %s\n", error.toRawUTF8());
        return false;
    };

    auto original = makeProcessor();
    original->loadSceneText(scene, "ST-S1 room", true);
    const bool ready = waitReady(*original, 90) && groups(*original, {0, 0, 0});
    check(ready, "ST-S1 three-source geometry loads with Stem 1 for every source");
    if (!ready) return 1;

    // These fixtures were exported by the 0.4.0 processor with the same geometry and settings.
    auto legacyOutput = original->getOutputCfg();
    legacyOutput.dryFoldDown = false;
    original->setOutputCfg(legacyOutput);
    const juce::File fixtures("plugin/fixtures/source-stems");
    juce::MemoryBlock legacyData;
    const bool readLegacy = fixtures.getChildFile("0.4.0-three-sources.state").loadFileAsData(legacyData);
    const auto stateXml = juce::AudioProcessor::getXmlFromBinary(legacyData.getData(), (int)legacyData.getSize());
    const auto legacyState = stateXml ? stateXml->toString() : juce::String();
    const auto presetXml = juce::parseXML(fixtures.getChildFile("0.4.0-three-sources.verbroom"));
    check(readLegacy && stateXml && presetXml, "ST-S1 reads project and preset fixtures exported by 0.4.0");
    if (!readLegacy || !stateXml || !presetXml) return 1;
    const auto legacyPreset = presetXml->toString();
    juce::MemoryBlock originalData;
    original->getStateInformation(originalData);
#if defined(_WIN32)
    check(originalData == legacyData && original->getRoomPresetText() == legacyPreset,
          "ST-S1 newly saved zero-stem state and preset match 0.4.0");
#else
    {
        juce::String why;
        const auto originalState = juce::AudioProcessor::getXmlFromBinary(originalData.getData(), (int)originalData.getSize());
        const auto originalPreset = juce::parseXML(original->getRoomPresetText());
        const bool same = xmlstruct::equivalent(originalState.get(), stateXml.get(), why)
                       && xmlstruct::equivalent(originalPreset.get(), presetXml.get(), why);
        if (!same) std::printf("    structural mismatch: %s\n", why.toRawUTF8());
        check(same, "ST-S1 newly saved zero-stem state and preset are structurally equal to 0.4.0");
    }
#endif
    auto restored = makeProcessor();
    restored->setStateInformation(legacyData.getData(), (int)legacyData.getSize());
    const bool loadedLegacy = waitReady(*restored, 90);
    juce::MemoryBlock savedLegacyData;
    restored->getStateInformation(savedLegacyData);
    const auto savedLegacy = c1test::stateXmlOf(*restored);
    std::printf("    legacy state XML hashCode64: %016llx -> %016llx\n",
                (unsigned long long)legacyState.hashCode64(), (unsigned long long)savedLegacy.hashCode64());
#if defined(_WIN32)
    check(loadedLegacy && groups(*restored, {0, 0, 0}) && !legacyState.contains("stem=")
          && savedLegacy == legacyState && savedLegacyData == legacyData,
          "ST-S1 source state without stem round-trips byte-identically");
#else
    {
        // Other platforms: structurally equal to the 0.4.0 fixture, and an exact self round trip afterwards.
        juce::String why;
        const auto savedXml = juce::AudioProcessor::getXmlFromBinary(savedLegacyData.getData(), (int)savedLegacyData.getSize());
        const bool structural = xmlstruct::equivalent(savedXml.get(), stateXml.get(), why);
        if (!structural) std::printf("    structural mismatch: %s\n", why.toRawUTF8());
        auto restored2 = makeProcessor();
        restored2->setStateInformation(savedLegacyData.getData(), (int)savedLegacyData.getSize());
        const bool loaded2 = waitReady(*restored2, 90);
        juce::MemoryBlock saved2Data;
        restored2->getStateInformation(saved2Data);
        check(loadedLegacy && groups(*restored, {0, 0, 0}) && !legacyState.contains("stem=")
              && !savedLegacy.contains("stem=") && structural
              && loaded2 && groups(*restored2, {0, 0, 0}) && saved2Data == savedLegacyData,
              "ST-S1 source state without stem is structurally equal to 0.4.0 and re-saves byte-identically");

    }
#endif

    {
        const bool presetLoaded = loadPreset(*restored, legacyPreset) && groups(*restored, {0, 0, 0});
        const auto resaved = presetLoaded ? restored->getRoomPresetText() : juce::String{};
        juce::String why;
        const auto resavedXml = juce::parseXML(resaved);
        const bool structural = xmlstruct::equivalent(resavedXml.get(), presetXml.get(), why);
        auto restoredPreset = makeProcessor();
        const bool presetAgain = resaved.isNotEmpty() && loadPreset(*restoredPreset, resaved)
                               && groups(*restoredPreset, {0, 0, 0});
        const auto reexported = presetAgain ? restoredPreset->getRoomPresetText() : juce::String{};
       #if defined(_WIN32)
        const bool stable = presetAgain && reexported == resaved;
       #else
        // Position parameters are stored as float32 fractions of the automation range. On arm64 (fused multiply-add) the
        // load -> export cycle can move a position by one float32 step (about 6e-6 m), so non-Windows platforms compare
        // the second export numerically instead of byte-for-byte. The structure and every non-numeric value stay exact.
        bool stable = false;
        if (presetAgain) {
            juce::String driftWhy;
            const auto reexportedXml = juce::parseXML(reexported);
            stable = reexported == resaved || xmlstruct::equivalent(reexportedXml.get(), resavedXml.get(), driftWhy);
            if (!stable) std::printf("    second export differs beyond tolerance: %s\n", driftWhy.toRawUTF8());
        }
       #endif
        const bool hasStem = legacyPreset.contains("stem=") || resaved.contains("stem=");
        bool same = presetLoaded && structural && !hasStem && stable;
       #if defined(_WIN32)
        same = same && resaved == legacyPreset;
       #endif
        if (!same) {
            std::printf("    preset loaded with default stems=%d, matching structure=%d, stem attribute present=%d, "
                        "reloaded with default stems=%d, identical re-export=%d\n",
                        presetLoaded, structural, hasStem, presetAgain, stable);
            if (!structural) std::printf("    structural mismatch: %s\n", why.toRawUTF8());
            xmlstruct::printByteDiff("0.4.0 fixture vs first export", legacyPreset, resaved);
            xmlstruct::printByteDiff("first vs second export", resaved, reexported);
        }
       #if defined(_WIN32)
        check(same, "ST-S1 format 2 preset without stem round-trips byte-identically");
       #else
        check(same, "ST-S1 format 2 preset without stem is structurally equal to 0.4.0 and re-exports within one float32 step");
       #endif
    }

    for (int i = 0; i < 3; ++i) original->setSourceStem(i, i + 1);
    const auto state = c1test::stateXmlOf(*original);
    const auto preset = original->getRoomPresetText();
    check(c1test::loadStateXml(*restored, state) && groups(*restored, {1, 2, 3})
          && c1test::stateXmlOf(*restored) == state,
          "ST-S1 project state reloads groups 1, 2, 3 and preserves exact XML");
    check(loadPreset(*restored, preset) && groups(*restored, {1, 2, 3})
          && restored->getRoomPresetText() == preset,
          "ST-S1 preset write/read/re-export preserves all three nonzero groups");
    check(c1test::loadStateXml(*restored, state.replace("stem=\"1\"", "stem=\"-8\"")
                                             .replace("stem=\"2\"", "stem=\"4294967296\""))
          && groups(*restored, {0, 3, 3}), "ST-S1 off-range project attributes clamp to 0 and 3");
    check(loadPreset(*restored, preset.replace("stem=\"1\"", "stem=\"-8\"")
                                      .replace("stem=\"2\"", "stem=\"4294967296\""))
          && groups(*restored, {0, 3, 3}), "ST-S1 off-range preset attributes clamp to 0 and 3");
    check(loadPreset(*restored, legacyPreset) && groups(*restored, {0, 0, 0}),
          "ST-S1 reloading an older preset resets previously assigned groups");
    restored->setSourceStem(0, 2);
    restored->setKeepRoutingEnabled(true);
    check(loadPreset(*restored, preset) && groups(*restored, {2, 0, 0}),
          "ST-S1 Keep I/O retains the local groups along with local source configuration");

    auto render = [&](const juce::String& text, int mode, bool positionedDry) {
        auto p = makeProcessor();
        if (!loadPreset(*p, text)) return std::vector<float>{};
        setP(*p, "mode", mode);
        setP(*p, "spatialDry", positionedDry ? 1 : 0);
        setP(*p, "mix", positionedDry ? 0 : 100);
        return c1test::captureImpulse(*p, 3);
    };
    for (const auto* mode : {"Physical", "Creative", "Positioned dry"}) {
        const bool creative = std::strcmp(mode, "Creative") == 0;
        const bool dry = std::strcmp(mode, "Positioned dry") == 0;
        const auto oldIr = render(legacyPreset, creative ? 1 : 0, dry);
        const auto stemIr = render(preset, creative ? 1 : 0, dry);
        const bool signal = std::any_of(oldIr.begin(), oldIr.end(), [](float v) { return v != 0; })
                         && std::all_of(oldIr.begin(), oldIr.end(), [](float v) { return std::isfinite(v); });
        const bool exact = signal && oldIr.size() == stemIr.size()
            && std::memcmp(oldIr.data(), stemIr.data(), oldIr.size() * sizeof(float)) == 0;
        std::printf("    %s: %zu samples per render\n", mode, oldIr.size());
        check(exact, (juce::String(mode) + " impulse renders are bit-identical").toRawUTF8());
    }
    return fails == before ? 0 : 1;
}
