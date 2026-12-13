#pragma once

#include "../src/motion_house_fixture.hpp"

namespace r070d7test {

constexpr int frames = 256;
constexpr int rate = 48000;
constexpr int inputs = 4;

static void prepare(VerbProcessor& p) {
    p.setPlayConfigDetails(inputs, 2, rate, frames);
    p.prepareToPlay(rate, frames);
    p.setKeepRoutingEnabled(false);
}

static bool ready(VerbProcessor& p) {
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 120000.;
    juce::AudioBuffer<float> audio(inputs, frames);
    juce::MidiBuffer midi;
    while (juce::Time::getMillisecondCounterHiRes() < deadline) {
        audio.clear();
        stage2Process(p, audio, midi);
        const auto s = p.sceneStateTailStatus();
        if (s.phase == verb::StateTailPhase::Ready && s.motionAnchorCount == 4 &&
            s.keyCount == 2 && s.keys[0].ready && s.keys[1].ready) return true;
        juce::MessageManager::getInstance()->runDispatchLoopUntil(3);
    }
    const auto s = p.sceneStateTailStatus();
    std::printf("D7 house wait timed out phase=%d reason=%s anchors=%d\n", (int)s.phase, s.reasonCode, s.motionAnchorCount);
    return false;
}

static std::vector<float> impulse(VerbProcessor& p, const verbp::SourceCfg& source, float pose, float state) {
    setP(p, "lpath", pose);
    p.sceneStateParameter(0)->setValue(state);
    juce::AudioBuffer<float> audio(inputs, frames);
    juce::MidiBuffer midi;
    constexpr int blocks = 464;
    for (int b = 0; b < blocks; ++b) {
        audio.clear();
        stage2Process(p, audio, midi);
    }
    std::vector<float> ir;
    ir.reserve(2u * blocks * frames);
    for (int b = 0; b < blocks; ++b) {
        audio.clear();
        if (b == 0)
            for (int c = 0; c < source.channels; ++c) audio.setSample(source.firstIn + c, 0, 1.f);
        stage2Process(p, audio, midi);
        for (int ch = 0; ch < 2; ++ch)
            ir.insert(ir.end(), audio.getReadPointer(ch), audio.getReadPointer(ch) + frames);
    }
    return ir;
}

static bool loadFixture(VerbProcessor& p) {
    p.setTailSettings({36000, true});
    p.setMotionTailEnabled(true);
    p.loadSceneText(verb::test::motionHouse, "D7 house fixture", true);
    if (!waitReady(p, 90.)) return false;
    auto sources = p.getSources();
    if (sources.size() != 2) return false;
    for (size_t i = 0; i < sources.size(); ++i) {
        auto& source = sources[i];
        source.firstIn = (int)i;
        source.format = 0;
        source.channels = 1;
        source.sum = false;
    }
    p.setSources(sources);
    verbp::MovementPath path;
    path.points = {{{3., 3., 1.5}}, {{3., 5.6, 1.5}}, {{3., 7.5, 1.5}}};
    if (!p.setMovementPath(verbp::kListener, path)) return false;
    setP(p, "lpath", 1.);
    p.sceneStateParameter(0)->setValue(.5f);
    return waitReady(p, 90.);
}

static int run() {
#ifdef _WIN32
    const verb::bake_diag::ScopedDenormalMode pluginFpMode(1);
#endif
    const auto allocations = stage2AudioAllocations;
    const int before = fails;
    const auto* preset = std::getenv("VERB_D7_OWNER_PRESET");
    VerbProcessor original;
    prepare(original);
    juce::String error;
    const bool loaded = preset ? original.loadRoomPresetText(juce::File(juce::String::fromUTF8(preset)).loadFileAsString(), error)
        : loadFixture(original);
    const bool prepared = loaded && ready(original);
    check(prepared, "House preset has four prepared poses and two keys at 48 kHz/B256");
    if (!prepared) return 1;

    const auto axes = original.getDisplayScene().stateAxes;
    const auto path = original.getMovementPath(verbp::kListener);
    const auto sources = original.getSources();
    const float state = original.sceneStateParameter(0)->getValue();
    const float position = original.apvts.getRawParameterValue("lpath")->load();
    if (sources.size() != 2 || path.points.size() != 3) return 1;
    if (preset)
        check(sources[0].name == "Voice" && sources[1].name == "Source 2" &&
              sources[0].firstIn == 0 && sources[1].firstIn == 2 && sources[0].channels == 2 && sources[1].channels == 2 &&
              verbp::buildPoints(sources).size() == 4 && path.enabled && position == 1.f && path.points.back()[1] > 8.,
              "Owner house retains its two stereo inputs and the exterior path endpoint");

    auto data = original.getRoomPresetText();
    if (const auto* pathToWrite = std::getenv("VERB_D7_RELOAD_PRESET")) {
        const juce::File file(juce::String::fromUTF8(pathToWrite));
        if (!file.replaceWithText(data)) { check(false, "D7 saves the house .verbroom copy"); return 1; }
        data = file.loadFileAsString();
    }
    VerbProcessor restored;
    prepare(restored);
    const bool reopened = restored.loadRoomPresetText(data, error) && ready(restored);
    const auto routing = restored.getSources();
    check(reopened && restored.motionTailEnabled() && restored.getDisplayScene().stateAxes == axes &&
          restored.getMovementPath(verbp::kListener) == path && routing.size() == sources.size() &&
          std::abs(restored.sceneStateParameter(0)->getValue() - state) < 1.e-6f &&
          restored.apvts.getRawParameterValue("lpath")->load() == position, "Reload preserves both keys, state, Motion, and the listener path");
    if (!reopened || routing.size() != sources.size()) return 1;

    r070d5test::tailOnly(original);
    r070d5test::tailOnly(restored);
    for (size_t s = 0; s < sources.size(); ++s) {
        const auto& input = sources[s];
        check(input.name == routing[s].name && input.channels == routing[s].channels && input.firstIn == routing[s].firstIn,
              "House reload preserves the input route");
        for (float control : {0.f, 1.f}) {
            const auto a = impulse(original, input, 1.f, control);
            const auto b = impulse(restored, routing[s], 1.f, control);
            const double energy = r070c2test::energy(a);
            double residual = 0.;
            for (size_t i = 0; i < a.size(); ++i) residual += (double)(a[i] - b[i]) * (a[i] - b[i]);
            const double relative = std::sqrt(residual / std::max(1.e-30, energy));
            std::printf("D7 reload stem=%zu key=%.0f energy=%.9g residual/energy=%.6g\n", s, control, energy, residual / energy);
            check(energy > 1.e-8 && relative < 1.e-4, "Reload renders the same exterior tail for each stem and key");
        }
    }
    std::printf("D7 native processBlock allocations=%zu\n", stage2AudioAllocations - allocations);
    check(stage2AudioAllocations == allocations, "House preset processBlock has zero C++ allocations");
    return fails != before;
}

} // namespace r070d7test
