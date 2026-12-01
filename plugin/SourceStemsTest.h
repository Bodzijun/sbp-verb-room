#pragma once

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
    check(originalData == legacyData && original->getRoomPresetText() == legacyPreset,
          "ST-S1 newly saved zero-stem state and preset match 0.4.0");
    auto restored = makeProcessor();
    restored->setStateInformation(legacyData.getData(), (int)legacyData.getSize());
    const bool loadedLegacy = waitReady(*restored, 90);
    juce::MemoryBlock savedLegacyData;
    restored->getStateInformation(savedLegacyData);
    const auto savedLegacy = c1test::stateXmlOf(*restored);
    std::printf("    legacy state XML hashCode64: %016llx -> %016llx\n",
                (unsigned long long)legacyState.hashCode64(), (unsigned long long)savedLegacy.hashCode64());
    check(loadedLegacy && groups(*restored, {0, 0, 0}) && !legacyState.contains("stem=")
          && savedLegacy == legacyState && savedLegacyData == legacyData,
          "ST-S1 source state without stem round-trips byte-identically");
    check(!legacyPreset.contains("stem=") && loadPreset(*restored, legacyPreset)
          && groups(*restored, {0, 0, 0}) && restored->getRoomPresetText() == legacyPreset,
          "ST-S1 format 2 preset without stem round-trips byte-identically");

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
