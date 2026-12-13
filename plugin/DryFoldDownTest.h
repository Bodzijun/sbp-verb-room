#pragma once

#include "tests/StemImpulse.h"
#include "SourceStemsTest.h"  // xmlstruct::equivalent

namespace dryfoldtest {
using Layout = juce::AudioChannelSet;
constexpr auto StereoORTF = verb::Layout::StereoORTF;
using stemimpulse::param;
constexpr float impulse = 0.125f;
constexpr float equalPower = 0.70710678118654752440f;

inline void mode(VerbProcessor& p, bool fold) {
    auto output = p.getOutputCfg();
    output.dryFoldDown = fold;
    p.setOutputCfg(output);
}

inline bool ready(VerbProcessor& p, const Layout& room, unsigned outputs, verb::Layout layout) {
    // Four stereo input buses, with a hole before Sources 3 and Sources 4.
    if (!p.setBusesLayout(stembustest::layout(2, room, outputs, 0b11101))) return false;
    p.prepareToPlay(stemimpulse::sampleRate, stemimpulse::blockSize);
    if (!waitReady(p, 90)) return false;
    p.setTailSettings({8000, false});
    auto output = p.getOutputCfg();
    output.layout = (int)layout;
    p.setOutputCfg(output);

    std::vector<verbp::SourceCfg> sources(4);
    for (int s = 0; s < 4; ++s) {
        auto& source = sources[(size_t)s];
        source.name = "Fold " + std::to_string(s + 1);
        source.firstIn = std::array{0, 4, 6, 8}[(size_t)s];
        source.format = s == 3 ? 0 : 1;
        source.channels = s == 3 ? 1 : 2;
        source.sum = s == 1;  // positioned point summing preserves the dry stereo pair
        source.stem = s;
        param(p, verbp::paramId(s, 0), 1.2f + 0.5f * s);
        param(p, verbp::paramId(s, 1), 4.f);
        param(p, verbp::paramId(s, 2), 1.5f);
        param(p, verbp::paramId(s, 4), 0);
    }
    p.setSources(sources);
    param(p, "spatialDry", 0);
    param(p, "mix", 0);
    return waitReady(p, 90);
}

struct Audio {
    VerbProcessor& p;
    juce::AudioBuffer<float> block{64, stemimpulse::blockSize};
    juce::MidiBuffer midi;
    void pump(int input = -1, bool constant = false) {
        block.clear();
        if (input >= 0) {
            if (constant) std::fill_n(block.getWritePointer(input), block.getNumSamples(), impulse);
            else block.setSample(input, 0, impulse);
        }
        stage2Process(p, block, midi);
    }
    void settle(int count = 8) { for (int i = 0; i < count; ++i) pump(); }
    bool firstSample(int input, int slot, const std::array<float, 3>& coeffs) {
        pump(input);
        const int width = p.hostOutputChannels();
        for (int ch = 0; ch < p.getTotalNumOutputChannels(); ++ch) {
            const int r = ch % width;
            const float expected = ch / width == slot && r < 3 ? impulse * coeffs[(size_t)r] : 0.f;
            if (std::abs(block.getSample(ch, 0) - expected) > 1e-6f) return false;
        }
        return true;
    }
};

inline uint64_t xmlHash(const juce::String& xml) {
    uint64_t hash = 14695981039346656037ULL;
    const auto* utf8 = xml.toRawUTF8();
    for (const auto* ch = utf8; *ch; ++ch) hash = (hash ^ (uint8_t)*ch) * 1099511628211ULL;
    return hash;
}

inline juce::String contents(const juce::MemoryBlock& bytes) {
    // The JUCE state envelope has an eight-byte header and one trailing NUL.
    if (bytes.getSize() <= 9) return {};
    return juce::String::fromUTF8(static_cast<const char*>(bytes.getData()) + 8, (int)bytes.getSize() - 9);
}

inline void states() {
    auto p = std::make_unique<VerbProcessor>();
    check(p->getOutputCfg().dryFoldDown, "ST-S5 new instance defaults to Fold down");
    p->prepareToPlay(48000, 128);
    check(waitReady(*p, 90), "ST-S5 fresh processor ready");
    check(p->getParameters().size() == verbp::kProcessorParamCount,
          "ST-S5 processor parameter count matches kProcessorParamCount (283 APVTS + 16 Mod Out + 4 Scene State)");

    juce::MemoryBlock old, saved;
    check(juce::File("plugin/fixtures/source-stems/0.4.0-three-sources.state").loadFileAsData(old),
          "ST-S5 uses historical 0.4.0 project fixture");
    p->setStateInformation(old.getData(), (int)old.getSize());
    check(waitReady(*p, 90) && !p->getOutputCfg().dryFoldDown,
          "ST-S5 historical project uses Pass-through");
    p->getStateInformation(saved);
    const auto before = contents(old);
    const auto after = contents(saved);
    std::printf("ST-S5 0.4.0 project XML FNV-1a64 %016llx -> %016llx\n",
                (unsigned long long)xmlHash(before), (unsigned long long)xmlHash(after));
#if defined(_WIN32)
    check(before.isNotEmpty() && old == saved, "ST-S5 historical project XML round trip is byte-identical");
#else
    {
        juce::String why;
        const auto oldXml = juce::AudioProcessor::getXmlFromBinary(old.getData(), (int)old.getSize());
        const auto savedXml = juce::AudioProcessor::getXmlFromBinary(saved.getData(), (int)saved.getSize());
        const bool structural = xmlstruct::equivalent(savedXml.get(), oldXml.get(), why);
        if (!structural) std::printf("ST-S5 structural mismatch: %s\n", why.toRawUTF8());
        juce::MemoryBlock saved2;
        p->setStateInformation(saved.getData(), (int)saved.getSize());
        const bool reloaded = waitReady(*p, 90) && !p->getOutputCfg().dryFoldDown;
        p->getStateInformation(saved2);
        check(before.isNotEmpty() && structural && !after.contains("dryFoldDown") && reloaded && saved2 == saved,
              "ST-S5 historical project XML is structurally equal to 0.4.0 and re-saves byte-identically");
    }
#endif

    mode(*p, true);
    const auto preset = p->getRoomPresetText();
    auto xml = juce::parseXML(preset);
    auto* state = xml ? xml->getChildByName("VerbState") : nullptr;
    auto* output = state ? state->getChildByName("Output") : nullptr;
    check(xml && xml->getIntAttribute("formatVersion") == 2 && output && output->getBoolAttribute("dryFoldDown"),
          "ST-S5 Fold down exports an optional attribute in format 2");
    p->getStateInformation(saved);
    mode(*p, false);
    p->setStateInformation(saved.getData(), (int)saved.getSize());
    check(waitReady(*p, 90) && p->getOutputCfg().dryFoldDown, "ST-S5 Fold down project reloads");
    mode(*p, false);
    juce::String error;
    p->setKeepRoutingEnabled(true);
    check(p->loadRoomPresetText(preset, error) && waitReady(*p, 90) && !p->getOutputCfg().dryFoldDown,
          "ST-S5 Keep I/O retains the local dry route");
    p->setKeepRoutingEnabled(false);
    check(p->loadRoomPresetText(preset, error) && waitReady(*p, 90) && p->getOutputCfg().dryFoldDown,
          "ST-S5 Fold down preset reloads");
    check(p->loadRoomPresetText(stembustest::preset(), error) && waitReady(*p, 90) && !p->getOutputCfg().dryFoldDown,
          "ST-S5 historical preset restores Pass-through");
    p->loadSceneText(p->getRoomText(), "Fresh geometry", true);
    check(waitReady(*p, 90) && p->getOutputCfg().dryFoldDown, "ST-S5 fresh geometry defaults to Fold down");
}

inline void impulses(const Layout& room, verb::Layout layout) {
    auto p = std::make_unique<VerbProcessor>();
    E9bAccess::useManualTailWorker(*p);
    const bool ok = ready(*p, room, 15, layout);
    check(ok, "ST-S5 Fold down layout ready");
    if (!ok) return;
    Audio audio{*p};
    audio.settle();
    const bool ambisonic = verb::isAmbisonicLayout(layout);
    const bool center = room.size() >= 6;
    for (int input = 0; input < 7; ++input) {
        std::array<float, 3> expected{};
        if (ambisonic) expected[0] = 1.f;
        else if (input < 6) expected[(size_t)(input % 2)] = 1.f;
        else expected = center ? std::array{0.f, 0.f, 1.f} : std::array{equalPower, equalPower, 0.f};
        check(audio.firstSample(input, input / 2, expected), "ST-S5 source impulse matches the analytical per-stem coefficients");
    }
    if (ambisonic) {
        auto output = p->getOutputCfg();
        output.ambisonicsNormalization = 2;
        p->setOutputCfg(output);
        check(audio.firstSample(5, 2, {equalPower, 0, 0}), "ST-S5 FuMa dry uses W at 1/sqrt(2)");
    }
}

inline void switchesAndSum() {
    auto p = std::make_unique<VerbProcessor>();
    E9bAccess::useManualTailWorker(*p);
    if (!ready(*p, Layout::stereo(), 15, StereoORTF)) { check(false, "ST-S5 stereo switch processor ready"); return; }
    Audio audio{*p};
    audio.settle();
    auto pumpAll = [&] {
        audio.block.clear();
        for (int ch = 0; ch < 7; ++ch) audio.block.setSample(ch, 0, impulse * (ch + 1) / 7.f);
        stage2Process(*p, audio.block, audio.midi);
    };
    pumpAll();
    std::array<float, 2> split{};
    for (int slot = 0; slot < 4; ++slot)
        for (int c = 0; c < 2; ++c) split[(size_t)c] += audio.block.getSample(slot * 2 + c, 0);

    const auto changeBuses = [&](unsigned mask) {
        return p->setBusesLayout(stembustest::layout(2, Layout::stereo(), mask, 0b11101)) && waitReady(*p, 90);
    };
    check(changeBuses(13), "ST-S5 disabling Stem 2 is accepted");
    audio.settle();
    check(audio.firstSample(2, 0, {1, 0, 0}), "ST-S5 disabled stem folds into Room");
    check(changeBuses(1), "ST-S5 disabling all stems is accepted");
    audio.settle();
    pumpAll();
    for (int c = 0; c < 2; ++c) {
        const double ref = audio.block.getSample(c, 0);
        const double residual = std::abs(ref - split[(size_t)c]) / std::abs(ref);
        std::printf("ST-S5 stereo stem sum ch%d %.3f dBr\n", c + 1, 20 * std::log10(residual));
        check(residual <= 1e-5, "ST-S5 stem sum matches single-bus Fold down within -100 dBr");
    }

    param(*p, "s2g", -6);
    audio.settle();
    const float gain = juce::Decibels::decibelsToGain(-6.f);
    check(audio.firstSample(2, 0, {gain, 0, 0}), "ST-S5 Fold down applies source Gain");
    param(*p, "s2solo", 1);
    audio.settle();
    check(audio.firstSample(0, 0, {}) && audio.firstSample(2, 0, {gain, 0, 0}),
          "ST-S5 Source Solo gates other inputs");
    param(*p, "s2mute", 1);
    audio.settle();
    check(audio.firstSample(2, 0, {}), "ST-S5 Mute takes precedence over Source Solo");
    param(*p, "s2mute", 0);
    param(*p, "soloDirect", 1);
    audio.settle();
    check(audio.firstSample(2, 0, {}), "ST-S5 engine Solo suppresses the unpositioned dry route");
    param(*p, "soloDirect", 0);
    param(*p, "s2solo", 0);


    audio.settle();
    audio.pump(2, true);
    float previous = audio.block.getSample(0, audio.block.getNumSamples() - 1);
    float maximumStep = 0.f;
    const auto before = stage2AudioAllocations;
    for (bool fold : {false, true, false, true}) {
        mode(*p, fold);
        for (int b = 0; b < 8; ++b) {
            audio.pump(2, true);
            for (int i = 0; i < audio.block.getNumSamples(); ++i) {
                const float sample = audio.block.getSample(0, i);
                maximumStep = std::max(maximumStep, std::abs(sample - previous));
                previous = sample;
            }
        }
    }
    std::printf("ST-S5 routing switch largest sample step %.9g FS\n", maximumStep);
    check(maximumStep <= impulse * gain / 479.f && std::abs(previous - impulse * gain) < 1e-6f,
          "ST-S5 live route switches follow the 10 ms ramp to the correct endpoint");
    check(stage2AudioAllocations == before, "ST-S5 Fold down and its crossfade allocate no C++ memory in processBlock");

    // An odd Ring input uses consecutive pairs plus one mono channel, across a bus boundary.
    auto sources = p->getSources();
    sources.resize(3);
    sources[2].format = 7;
    sources[2].channels = 3;
    p->setSources(sources);
    check(waitReady(*p, 90), "ST-S5 odd Ring source ready");
    audio.settle();
    check(audio.firstSample(4, 0, {1, 0, 0}) && audio.firstSample(5, 0, {0, 1, 0})
        && audio.firstSample(6, 0, {equalPower, equalPower, 0}), "ST-S5 Ring uses pairs and sends the last odd channel as mono");
}

inline void mix() {
    std::array<stembustest::Signal, 3> captures;
    const std::array levels{0, 50, 100};
    for (size_t i = 0; i < levels.size(); ++i) {
        auto p = stembustest::processor(Layout::stereo(), 1, 4);
        if (!p || !stembustest::setup(*p, StereoORTF, 3, stemimpulse::Mode::PassThrough, false)) break;
        mode(*p, true);
        param(*p, "mix", (float)levels[i]);
        captures[i] = stembustest::capture(*p, stemimpulse::Mode::PassThrough, 3, 2);
    }
    if (captures[0].empty() || captures[1].empty() || captures[2].empty()) {
        check(false, "ST-S5 Mix 0/50/100 render");
        return;
    }
    const auto& dry = captures[0];
    const auto& half = captures[1];
    const auto& wet = captures[2];
    double error = 0.;
    bool wetAudible = false;
    for (size_t ch = 0; ch < dry.size(); ++ch)
        for (size_t i = 0; i < dry[ch].size(); ++i) {
            const float expectedDry = i == 0 ? impulse * equalPower : 0.f;
            const float expectedHalf = equalPower * (expectedDry + wet[ch][i]);
            error = std::max({error, std::abs((double)half[ch][i] - expectedHalf),
                std::abs((double)dry[ch][i] - expectedDry)});
            wetAudible |= i > 0 && std::abs(wet[ch][i]) > 1e-6f;
        }
    check(wetAudible && wet[0][0] == 0.f && wet[1][0] == 0.f && error <= 1e-6,
        "ST-S5 Mix 0/50/100 gives pure dry, equal-power sum, and delayed wet");
}

inline void positioned() {
    std::array<uint64_t, 2> hashes{};
    for (int fold = 0; fold < 2; ++fold) {
        auto p = stembustest::processor(Layout::stereo(), 1, 4);
        if (!p || !stembustest::setup(*p, StereoORTF, 3, stemimpulse::Mode::Positioned, false)) break;
        mode(*p, fold != 0);
        const auto signal = stembustest::capture(*p, stemimpulse::Mode::Positioned, 3, 2);
        if (!signal.empty()) hashes[(size_t)fold] = stemimpulse::hash(signal);
    }
    check(hashes[0] != 0 && hashes[0] == hashes[1], "ST-S5 Positioned dry output is identical in both modes");
}
} // namespace dryfoldtest

static int testDryFoldDown() {
    const int before = fails;
    using namespace dryfoldtest;
    states();
    impulses(Layout::stereo(), StereoORTF);
    impulses(Layout::create5point1(), verb::Layout::Surround51);
    impulses(Layout::create7point1point4(), verb::Layout::Surround714);
    impulses(Layout::ambisonic(1), verb::Layout::AmbiX1);
    switchesAndSum();
    mix();
    positioned();
    return fails == before ? 0 : 1;
}
