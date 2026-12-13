#pragma once

namespace r070c1test {

static bool waitFor(VerbProcessor& p, const std::function<bool()>& condition, double seconds) {
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.;
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    while (juce::Time::getMillisecondCounterHiRes() < deadline) {
        buffer.clear();
        stage2Process(p, buffer, midi);
        if (condition()) return true;
        juce::MessageManager::getInstance()->runDispatchLoopUntil(3);
    }
    return false;
}

static void prepare(VerbProcessor& p) {
    p.setTailSettings({8000, false});
    p.setPlayConfigDetails(2, 2, 48000, 512);
    p.prepareToPlay(48000, 512);
}

static void addStates(verb::Scene& scene) {
    auto material = scene.mats[(size_t)scene.walls[0].mat];
    material.name = "Absorptive";
    material.alpha.fill(.8);
    scene.mats.push_back(material);
    scene.stateAxes = {{1, "Door", verb::StateInterp::Linear, 35., {
        {0, 0., "Closed", {}},
        {1, 1., "Open", {{verb::StateOverrideTarget::Material, {}, scene.walls[0].mat, (int)scene.mats.size() - 1}}}
    }}};
}

static int run() {
    const int before = fails;
    VerbProcessor p;
    prepare(p);
    p.loadSceneText(p4test::kScene, "R070-C1 corridor", true);
    check(waitReady(p, 90), "C1 processor loads the static room");
    verbp::MovementPath path;
    path.points = {{{2, 4, 1.5}}, {{3, 6, 1.5}}};
    check(p.setMovementPath(verbp::kListener, path), "C1 listener path accepted");
    check(p.startPathBake(verbp::kListener), "C1 Bake starts before states");
    check(p4test::waitBaked(p, 120), "C1 live Bake table ready");
    const auto bankReady = [](const VerbProcessor& proc) {
        return proc.sceneStateTailStatus().phase == verb::StateTailPhase::Ready;
    };
    check(p.editScene(addStates) && waitFor(p, [&] { return bankReady(p); }, 30.), "C1 loader publishes the bank in place");
    check(p.sceneStateSlewMs(0) == 35. && p.sceneStateTailStatus().bakePaused, "C1 loader applies axis slew and Bake pause");
    check(p.pathBakeStatus()["reason"].toString() == "Bake paused: Scene States" && !p.startPathBake(-1),
          "C1 native Bake blocked with reason");
    p.recordPathPass(false);
    check(p.pathBakeStatus()["passState"].toString().getIntValue() == 0, "C1 DAW pass capture blocked");

    const auto allocationsBefore = stage2AudioAllocations;
    int changes = 0;
    for (int size : {128, 512}) {
        juce::AudioBuffer<float> buffer(2, size);
        juce::MidiBuffer midi;
        for (int i = 0; i < 25; ++i) {
            const int key = (++changes & 1);
            p.sceneStateParameter(0)->setValue((float)key);
            for (int block = 0; block < (4800 / size); ++block) {
                buffer.clear();
                buffer.setSample(0, 0, .125f);
                stage2Process(p, buffer, midi);
            }
        }
    }
    check(stage2AudioAllocations == allocationsBefore, "C1 processBlock allocates zero times with 50 axis changes");
    p.sceneStateParameter(0)->setValue(1.f);
    check(waitFor(p, [&] { return p.sceneStateTailStatus().selectedKey == 1; }, 3.), "C1 effective axis selects the alternate tail");
    const auto preset = p.getRoomPresetText();
    check(preset.contains("BakeCache") && preset.contains("SceneStateValues"), "C1 paused Bake and axis survive preset serialization");

    VerbProcessor q;
    prepare(q);
    q.setKeepRoutingEnabled(false);
    juce::String error;
    check(q.loadRoomPresetText(preset, error) && waitReady(q, 90), "C1 preset reloads with states and Bake cache");
    check(waitFor(q, [&] { return bankReady(q) && q.sceneStateTailStatus().selectedKey == 1; }, 30.),
          "C1 preset selects the saved key");
    check(q.getRoomPresetText().contains("BakeCache") && q.sceneStateSlewMs(0) == 35.,
          "C1 reloaded paused table and slew retained");
    const auto render = [](VerbProcessor& proc) {
        const auto engine = E9bAccess::engine(proc);
        const auto blocks = (int)std::ceil((engine->tailSeconds() + .25) * 48000. / 512.);
        juce::AudioBuffer<float> silence(2, 512);
        juce::MidiBuffer midi;
        for (int i = 0; i < blocks; ++i) {
            silence.clear();
            stage2Process(proc, silence, midi);
        }
        return p4test::impulse(proc, "lpath", 0.);
    };
    const auto sourceIr = render(p), reloadedIr = render(q);
    const double reloadError = p4test::maxDiff(sourceIr, reloadedIr);
    std::printf("C1 preset impulse max error %.9g\n", reloadError);
    check(reloadError <= 1e-6, "C1 reloaded preset reproduces the selected key impulse");
    const auto remove = [](verb::Scene& s) { s.stateAxes.clear(); };
    check(q.editScene(remove) && p4test::waitBaked(q, 30), "C1 restored table resumes after removing states");
    check(p.editScene(remove) && p4test::waitBaked(p, 30), "C1 in-place table resumes after removing states");
    return fails != before;
}

} // namespace r070c1test
