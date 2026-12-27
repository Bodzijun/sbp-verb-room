#pragma once

namespace r070d5test {

static void prepare(VerbProcessor& p, int inputs) {
    p.setTailSettings({48000, false});
    p.setPlayConfigDetails(inputs, 2, 48000, 128);
    p.prepareToPlay(48000, 128);
    p.setKeepRoutingEnabled(false);
}

static bool ready(VerbProcessor& p, int inputs, double seconds = 90.) {
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.;
    juce::AudioBuffer<float> buffer(inputs, 128);
    juce::MidiBuffer midi;
    while (juce::Time::getMillisecondCounterHiRes() < deadline) {
        buffer.clear();
        stage2Process(p, buffer, midi);
        if (auto e = E9bAccess::engine(p)) {
            const auto status = e->stateTailStatus();
            if (status.phase == verb::StateTailPhase::Ready && status.motionAnchorCount == 4 &&
                status.keyCount == 2 && status.keys[0].ready && status.keys[1].ready) return true;
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil(3);
    }
    const auto s = p.sceneStateTailStatus();
    std::printf("wait timed out after %.0f s: load=%d phase=%d reason=%s anchors=%d keys=%d\n", seconds, p.getLoadState(),
                (int)s.phase, s.reasonCode, s.motionAnchorCount, s.keyCount);
    return false;
}

static std::vector<float> impulse(VerbProcessor& p, int inputs, int firstIn, int channels, float x) {
    p.sceneStateParameter(0)->setValue(x);
    juce::AudioBuffer<float> buffer(inputs, 128);
    juce::MidiBuffer midi;
    for (int b = 0; b < 1440; ++b) {
        buffer.clear();
        stage2Process(p, buffer, midi);
    }
    std::vector<float> out;
    out.reserve(1128u * 128 * 2);
    for (int b = 0; b < 1128; ++b) {
        buffer.clear();
        if (b == 0)
            for (int i = 0; i < channels; ++i) buffer.setSample(firstIn + i, 0, 1.f);
        stage2Process(p, buffer, midi);
        for (int r = 0; r < 2; ++r) {
            const auto* data = buffer.getReadPointer(r);
            out.insert(out.end(), data, data + 128);
        }
    }
    return out;
}

static void tailOnly(VerbProcessor& p) {
    setP(p, "spatialDry", 1.);
    setP(p, "mix", 100.);
    setP(p, "soloDirect", 0.);
    setP(p, "soloEarly", 0.);
    setP(p, "soloTail", 1.);
}

static double ratio(double a, double b) { return 10. * std::log10(a / b); }

static void ownerCase(const juce::File& preset) {
    constexpr int inputs = 10;
    VerbProcessor p;
    prepare(p, inputs);
    juce::String error;
    const bool loaded = p.loadRoomPresetText(preset.loadFileAsString(), error) && waitReady(p, 90.);
    const auto sources = p.getSources();
    const auto movement = p.getMovementPath(verbp::kListener);
    const bool valid = loaded && p.motionTailEnabled() && sources.size() == 5 &&
        verbp::buildPoints(sources).size() == 9 && sources[3].firstIn == 6 && sources[4].firstIn == 8 &&
        movement.enabled && p.getTailSettings().adaptive && p.getTailSettings().rays == 48000;
    check(valid && ready(p, inputs), "Owner .verbroom loads five sources, nine points, and four shared Motion poses");
    if (!valid) return;

    tailOnly(p);
    const auto home = p.getDisplayScene().listenerPos;
    setP(p, VerbProcessor::pathParamId(verbp::kListener), 0.);
    const double a = r070c2test::energy(impulse(p, inputs, 8, 2, 0.f));
    setP(p, VerbProcessor::pathParamId(verbp::kListener), 1.);
    const double b = r070c2test::energy(impulse(p, inputs, 8, 2, 0.f));
    const double c = r070c2test::energy(impulse(p, inputs, 6, 2, 0.f));
    const double d = r070c2test::energy(impulse(p, inputs, 6, 2, 1.f));
    std::printf("D5 owner closed roomtone %.9g -> %.9g (%.5f dB), local outside closed/open %.9g/%.9g (%.5f dB)\n",
                a, b, ratio(b, a), c, d, ratio(c, d));
    check(home.y < 5. && ratio(b, a) < -15. && c > .04 && std::abs(ratio(c, d)) <= 2.,
          "Owner shared tail loses the departing ambience and preserves the local source with a closed door");
    setP(p, VerbProcessor::pathParamId(2), 1.);
    const double stepsClosed = r070c2test::energy(impulse(p, inputs, 4, 2, 0.f));
    const double stepsOpen = r070c2test::energy(impulse(p, inputs, 4, 2, 1.f));
    std::printf("D5 owner moved steps Tail x=0/x=1 %.9g/%.9g (%.5f dB)\n",
                stepsClosed, stepsOpen, ratio(stepsClosed, stepsOpen));
    check(stepsClosed > .1 && std::abs(ratio(stepsClosed, stepsOpen)) <= 3.,
          "Owner steps stay audible after both the listener and the source cross the door");
}

static int run() {
    const auto previousAllocations = stage2AudioAllocations;
    const int previousFailures = fails;
    std::istringstream text(verbp::studioDoorStatesRoom().text);
    auto scene = verb::parseScene(text, "D5 two-source Studio door");
    auto control = scene.sources.front();
    control.name = "Control";
    control.pos = {3.35, 1.55, 1.50};
    scene.sources.insert(scene.sources.begin(), control);

    VerbProcessor p;
    prepare(p, 2);
    p.setMotionTailEnabled(true);
    p.loadSceneText(verb::serializeScene(scene, 17), "D5 two-source Studio door", true);
    const bool loaded = waitReady(p, 90.);
    auto sources = p.getSources();
    check(loaded && sources.size() == 2, "D5 native two-source scene loads");
    if (!loaded || sources.size() != 2) return 1;
    for (int i = 0; i < 2; ++i) {
        auto& cfg = sources[(size_t)i];
        cfg.format = 0;
        cfg.channels = 1;
        cfg.firstIn = i;
        cfg.sum = false;
    }
    p.setSources(sources);
    tailOnly(p);
    constexpr float x = .35f;
    p.sceneStateParameter(0)->setValue(x);
    const bool warmed = waitReady(p, 90.) && ready(p, 2);
    check(warmed, "D5 native bank reaches Ready with all four poses");
    if (!warmed) return 1;
    const auto preset = juce::File::createTempFile(".verbroom");
    const bool saved = preset.replaceWithText(p.getRoomPresetText());

    VerbProcessor restored;
    prepare(restored, 2);
    juce::String error;
    const bool loadedAgain = saved && restored.loadRoomPresetText(preset.loadFileAsString(), error) &&
        waitReady(restored, 90.) && ready(restored, 2);
    const auto routes = restored.getSources();
    check(loadedAgain && restored.motionTailEnabled() && restored.getDisplayScene().stateAxes == scene.stateAxes &&
        routes.size() == 2 && routes[0].name == sources[0].name && routes[1].name == sources[1].name &&
        routes[0].firstIn == 0 && routes[1].firstIn == 1 && std::abs(restored.sceneStateParameter(0)->getValue() - x) < 1e-6f,
        "D5 .verbroom retains states, x, Motion and the two input routes");
    if (loadedAgain) {
        setP(p, "ly", 7.5);
        setP(restored, "ly", 7.5);
        for (int input = 0; input < 2; ++input) {
            const auto a = impulse(p, 2, input, 1, x);
            const auto b = impulse(restored, 2, input, 1, x);
            const double delta = p4test::maxDiff(a, b);
            std::printf("D5 preset input %d tail peak delta %.9g FS\n", input + 1, delta);
            check(r070c2test::energy(a) > 1e-6 && delta < 1e-5,
                  "D5 reload reproduces the separate room-two impulse for each input");
        }
    }

    VerbProcessor keep;
    prepare(keep, 4);
    const bool localReady = waitReady(keep, 60.);
    sources[0].name = "Kept A";
    sources[0].firstIn = 2;
    sources[1].firstIn = 3;
    keep.setSources(sources);
    keep.setKeepRoutingEnabled(true);
    error.clear();
    const bool kept = localReady && saved && keep.loadRoomPresetText(preset.loadFileAsString(), error) && waitReady(keep, 90.);
    const auto local = keep.getSources();
    std::printf("D5 Keep I/O loaded=%d inputs=%zu x=%.7f error=%s\n",
                kept, local.size(), keep.sceneStateValue(0), error.toRawUTF8());
    check(kept && local.size() == 2 && local[0].name == "Kept A" && local[0].firstIn == 2 && local[1].firstIn == 3 &&
        keep.getDisplayScene().stateAxes == scene.stateAxes && std::abs(keep.sceneStateValue(0) - x) < 1e-6f,
        "D5 Keep I/O preserves local routing and imports the room state");
    preset.deleteFile();

    if (const auto* path = std::getenv("VERB_D5_OWNER_PRESET")) ownerCase(juce::File(juce::String::fromUTF8(path)));
    std::printf("D5 native audio allocations=%zu\n", stage2AudioAllocations - previousAllocations);
    check(stage2AudioAllocations == previousAllocations, "D5 native processBlock has zero allocations");
    return fails != previousFailures;
}

} // namespace r070d5test
