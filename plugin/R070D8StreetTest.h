#pragma once

namespace r070d8test {

constexpr int inputs = 15, frames = 256;

static std::vector<float> impulse(VerbProcessor& p, const verbp::SourceCfg& source, float key) {
    p.sceneStateParameter(0)->setValue(key);
    juce::AudioBuffer<float> audio(inputs, frames);
    juce::MidiBuffer midi;
    constexpr int blocks = 576;
    for (int b = 0; b < blocks; ++b) {
        audio.clear();
        stage2Process(p, audio, midi);
    }
    std::vector<float> out;
    out.reserve((size_t)blocks * frames * 2);
    for (int b = 0; b < blocks; ++b) {
        audio.clear();
        if (b == 0)
            for (int c = 0; c < source.channels; ++c) audio.setSample(source.firstIn + c, 0, 1.f);
        stage2Process(p, audio, midi);
        for (int ch = 0; ch < 2; ++ch)
            out.insert(out.end(), audio.getReadPointer(ch), audio.getReadPointer(ch) + frames);
    }
    return out;
}

static int run() {
    const int previousFails = fails;
    const auto allocations = stage2AudioAllocations;
    const auto dir = juce::File::getCurrentWorkingDirectory();
    const char* owner = std::getenv("VERB_D8_OWNER_PRESET");
    const auto prepare = [](VerbProcessor& p) {
        p.setPlayConfigDetails(inputs, 2, 48000, frames);
        p.prepareToPlay(48000, frames);
        p.setKeepRoutingEnabled(false);
    };
    VerbProcessor original;
    prepare(original);
    juce::String error;
    bool loaded;
    if (owner) {
        loaded = original.loadRoomPresetText(juce::File(juce::String::fromUTF8(owner)).loadFileAsString(), error);
    } else {
        const auto scene = dir.getChildFile("scenes/r070_d8_street.txt").loadFileAsString();
        original.setMotionTailEnabled(true);
        original.setTailSettings({48000, true});
        original.loadSceneText(scene, "Street test", true);
        loaded = scene.isNotEmpty() && waitReady(original, 240.);
        if (loaded) {
            auto routing = original.getSources();
            constexpr std::array<int, 7> formats{0, 7, 1, 7, 7, 3, 0};
            constexpr std::array<int, 7> channels{1, 2, 2, 2, 2, 4, 1};
            constexpr std::array<int, 7> firstInput{0, 2, 4, 6, 8, 10, 14};
            constexpr std::array<double, 7> spreads{.5, .5, .5, 2.245, 2.666, 3.64, .5};
            loaded = routing.size() == formats.size();
            for (size_t i = 0; loaded && i < routing.size(); ++i) {
                auto& source = routing[i];
                source.format = formats[i];
                source.channels = channels[i];
                source.firstIn = firstInput[i];
                source.spread = spreads[i];
            }
            if (loaded) original.setSources(routing);
        }
    }
    const bool prepared = loaded && waitReady(original, 240.) && r070d5test::ready(original, inputs, 240.);
    check(prepared, "Street preset prepares four poses and both keys");
    if (!prepared) return 1;
    const auto sources = original.getSources();
    const auto axes = original.getDisplayScene().stateAxes;
    check(sources.size() == 7 && original.numPoints() == 14 && sources.back().firstIn == 14,
          "Street retains seven source routes, fourteen points, and the car input");
    if (sources.size() != 7) return 1;

    auto preset = original.getRoomPresetText();
    if (const char* path = std::getenv("VERB_D8_RELOAD_PRESET")) {
        const juce::File file(juce::String::fromUTF8(path));
        if (!file.replaceWithText(preset)) return 1;
        preset = file.loadFileAsString();
    }
    VerbProcessor restored;
    prepare(restored);
    const bool reopened = restored.loadRoomPresetText(preset, error) && waitReady(restored, 240.) &&
        r070d5test::ready(restored, inputs, 240.);
    check(reopened && restored.motionTailEnabled() && restored.getDisplayScene().stateAxes == axes &&
          restored.numPoints() == original.numPoints(), "Street reload preserves Motion, both keys and all acoustic points");
    if (!reopened) return 1;

    const auto routing = restored.getSources();
    if (routing.size() != sources.size()) return 1;
    r070d5test::tailOnly(original);
    r070d5test::tailOnly(restored);
    for (size_t index : {0u, 3u, 6u}) {
        const auto& source = sources[index];
        check(source.firstIn == routing[index].firstIn && source.channels == routing[index].channels,
              "Street reload preserves the input route");
        for (float key : {0.f, 1.f}) {
            const auto a = impulse(original, source, key);
            const auto b = impulse(restored, routing[index], key);
            const double energy = r070c2test::energy(a);
            double residual = 0.;
            for (size_t i = 0; i < a.size(); ++i) residual += (double)(a[i] - b[i]) * (a[i] - b[i]);
            const double relative = std::sqrt(residual / std::max(1.e-30, energy));
            std::printf("street-reload,%zu,%.0f,%.9g,%.9g\n", index, key, energy, relative);
            check((key == 0.f || energy > 1.e-12) && relative < .035,
                  "Street reload keeps impulse residual below -29 dB for each door key");
        }
    }

    restored.setKeepRoutingEnabled(true);
    const bool kept = restored.loadRoomPresetText(preset, error) && waitReady(restored, 240.) &&
        r070d5test::ready(restored, inputs, 240.);
    const auto local = restored.getSources();
    if (kept) r070d5test::tailOnly(restored);
    const double restoredCar = kept && local.size() == sources.size() ?
        r070c2test::energy(impulse(restored, local.back(), 1.f)) : 0.;
    const double originalCar = r070c2test::energy(impulse(original, sources.back(), 1.f));
    std::printf("street-keep-io,kept=%d,routes=%zu/%zu,restored=%.9g,original=%.9g\n",
                (int)kept, local.size(), sources.size(), restoredCar, originalCar);
    check(kept && local.size() == sources.size() && local.back().firstIn == sources.back().firstIn &&
          restoredCar > 0. && std::abs(r070d5test::ratio(restoredCar, originalCar)) < .25,
          "Keep I/O preserves the car route and its open-door impulse level");

    if (auto engine = E9bAccess::engine(original)) {
        const auto before = engine->p7ProfileStats();
        const auto refresh = engine->tailRefreshCount();
        juce::AudioBuffer<float> audio(inputs, frames);
        juce::MidiBuffer midi;
        bool ready = true;
        for (double y : {7., -14., -34.}) {
            const auto estimates = engine->p7ProfileStats().workerMotionEsts;
            setP(original, "s7y", y);
            for (int b = 0; b < 200; ++b) {
                audio.clear();
                stage2Process(original, audio, midi);
                ready &= original.sceneStateTailStatus().phase == verb::StateTailPhase::Ready;
                if (engine->p7ProfileStats().workerMotionEsts > estimates) break;
                juce::MessageManager::getInstance()->runDispatchLoopUntil(3);
            }
            if (std::getenv("VERB_P7_PROFILE"))
                ready &= engine->p7ProfileStats().workerMotionEsts > estimates;
        }
        const auto after = engine->p7ProfileStats();
        std::printf("street-host,feedUpdates=%llu,photos=%llu,anchorBanks=%llu,refreshes=%llu\n",
                    (unsigned long long)(after.workerMotionEsts - before.workerMotionEsts),
                    (unsigned long long)(after.motionPhotoBuilds - before.motionPhotoBuilds),
                    (unsigned long long)(after.motionAnchorBuilds - before.motionAnchorBuilds),
                    (unsigned long long)(engine->tailRefreshCount() - refresh));
        check(ready && E9bAccess::engine(original) == engine && engine->tailRefreshCount() == refresh &&
              after.motionPhotoBuilds == before.motionPhotoBuilds && after.motionAnchorBuilds == before.motionAnchorBuilds,
              "Host car position automation updates its feed and keeps the keyed photos ready");
    } else check(false, "Street host automation has an engine");
    check(stage2AudioAllocations == allocations, "Street preset processBlock has zero C++ allocations");
    return fails != previousFails;
}

} // namespace r070d8test
