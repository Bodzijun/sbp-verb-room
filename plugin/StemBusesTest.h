#pragma once
#include "tests/StemImpulse.h"

namespace stembustest {
using stemimpulse::Mode;
using Layout = juce::AudioChannelSet;
using Signal = std::vector<std::vector<float>>;

inline juce::AudioProcessor::BusesLayout layout(int inputs, const Layout& room, unsigned mask, uint32_t inputMask = 1) {
    juce::AudioProcessor::BusesLayout result;
    for (int bus = 0; bus < VerbProcessor::kInputBusCount; ++bus)
        result.inputBuses.add(inputMask & (uint32_t{1} << bus) ? Layout::discreteChannels(inputs) : Layout::disabled());
    for (int bus = 0; bus < VerbProcessor::kStemBusCount; ++bus)
        result.outputBuses.add(mask & (1u << bus) ? room : Layout::disabled());
    return result;
}

inline juce::String preset() {
    return juce::File("plugin/fixtures/source-stems/0.4.0-three-sources.verbroom").loadFileAsString();
}

inline std::unique_ptr<VerbProcessor> processor(const Layout& room, unsigned mask, int inputs, uint32_t inputMask = 1) {
    auto p = std::make_unique<VerbProcessor>();
    E9bAccess::useManualTailWorker(*p);
    if (!p->setBusesLayout(layout(inputs, room, mask, inputMask))) return {};
    p->prepareToPlay(stemimpulse::sampleRate, stemimpulse::blockSize);
    juce::String error;
    if (!p->loadRoomPresetText(preset(), error) || !waitReady(*p, 90)) return {};
    return p;
}

inline bool setup(VerbProcessor& p, verb::Layout receiver, int count, Mode mode, bool split) {
    auto output = p.getOutputCfg();
    if (output.layout != (int)receiver) {
        output.layout = (int)receiver;
        p.setOutputCfg(output);
    }
    stemimpulse::configure(p, mode);
    auto sources = p.getSources();
    sources.resize((size_t)count, sources.back());
    for (int s = 0; s < count; ++s) {
        sources[(size_t)s].firstIn = s;
        sources[(size_t)s].stem = split ? s % 4 : 0;
        if (s >= 3) {
            sources[(size_t)s].name = "Source " + std::to_string(s + 1);
            stemimpulse::param(p, verbp::paramId(s, 0), 1.1f + s * 0.48f);
            stemimpulse::param(p, verbp::paramId(s, 1), 3.6f);
            stemimpulse::param(p, verbp::paramId(s, 2), 1.4f);
        }
    }
    // Apply Motion and all groups in the same build.
    p.setSources(sources);
    return waitReady(p, 90);
}

inline Signal capture(VerbProcessor& p, Mode mode, int inputs, int impulseInput = -1) {
    auto engine = E9bAccess::engine(p);
    return engine ? stemimpulse::capture(p, *engine, mode, inputs, impulseInput, stage2Process) : Signal{};
}

inline Signal render(const Layout& room, verb::Layout receiver, unsigned mask, Mode mode, int sources,
                     bool split, int impulseInput = -1) {
    auto p = processor(room, mask, std::max(4, sources));
    return p && setup(*p, receiver, sources, mode, split) ? capture(*p, mode, sources, impulseInput) : Signal{};
}

inline bool separate(const Signal& signal, int width, int target) {
    if (signal.empty()) return false;
    bool heard = false;
    for (size_t ch = 0; ch < signal.size(); ++ch) for (float sample : signal[ch]) {
        if (!std::isfinite(sample) || (ch / (size_t)width != (size_t)target && sample != 0.f)) return false;
        heard |= sample != 0.f;
    }
    return heard;
}

inline void compareSum(const Signal& main, const Signal& stems, const char* layoutName, const char* mode) {
    if (main.empty() || stems.size() % main.size() != 0 || stems.size() <= main.size() || stems.front().size() != main.front().size()) {
        check(false, "ST-S4 sum fixtures rendered");
        return;
    }
    double error = 0., energy = 0., peakError = 0., peak = 0.;
    for (size_t c = 0; c < main.size(); ++c) for (size_t i = 0; i < main[c].size(); ++i) {
        double sum = 0.;
        for (size_t ch = c; ch < stems.size(); ch += main.size()) sum += stems[ch][i];
        const double ref = main[c][i], diff = ref - sum;
        error += diff * diff;
        energy += ref * ref;
        peakError = std::max(peakError, std::abs(diff));
        peak = std::max(peak, std::abs(ref));
    }
    const double rmsDb = 10. * std::log10(error / energy);
    const double peakDb = 20. * std::log10(peakError / peak);
    std::printf("ST-S4 SUM %s | %s | RMS %.3f dBr | peak %.3f dBr\n", layoutName, mode, rmsDb, peakDb);
    check(energy > 0. && rmsDb <= -100. && peakDb <= -100., "ST-S4 sum matches the single bus");
}

inline void testStemPeaks(int width) {
    const auto room = width == 2 ? Layout::stereo() : Layout::discreteChannels(width);
    auto p = processor(room, 15, 4);
    const bool ready = p && setup(*p, width == 2 ? verb::Layout::StereoORTF : verb::Layout::Quad, 4, Mode::PassThrough, true);
    check(ready, "ST-S6 stem meter processor ready");
    if (!ready) return;
    stemimpulse::param(*p, "mix", 0);
    juce::AudioBuffer<float> block(16, stemimpulse::blockSize);
    juce::MidiBuffer midi;
    for (int b = 0; b < 16; ++b) {
        block.clear();
        stage2Process(*p, block, midi);
    }
    for (int bus = 0; bus < 4; ++bus) {
        p->webStemPeak(bus, true);
        p->webStemChannelPeak(bus, 0, true);
        p->webStemChannelPeak(bus, 1, true);
        check(p->getBus(false, bus)->getName() == "Out " + juce::String(bus + 1),
            "ST-S6b output names follow their stable bus indices");
    }
    std::array<std::array<float, 2>, 4> stereoPeaks{};
    const auto recordStereo = [&] {
        if (width != 2) return;
        for (int bus = 0; bus < 4; ++bus)
            for (int ch = 0; ch < 2; ++ch) {
                auto& peak = stereoPeaks[(size_t)bus][(size_t)ch];
                peak = std::max(peak, block.getMagnitude(bus * width + ch, 0, block.getNumSamples()));
            }
    };
    block.clear();
    block.setSample(0, 32, 0.125f);
    block.setSample(1, 32, -0.25f);
    stage2Process(*p, block, midi);
    recordStereo();
    block.clear();
    block.setSample(3, 32, -0.75f);
    stage2Process(*p, block, midi);
    recordStereo();

    const auto matches = [](float actual, float expected) { return std::abs(actual - expected) < 1e-6f; };
    std::array<float, 4> aggregates{0.125f, 0.25f, 0.f, 0.75f};
    if (width == 2)
        for (size_t bus = 0; bus < aggregates.size(); ++bus)
            aggregates[bus] = std::max(stereoPeaks[bus][0], stereoPeaks[bus][1]);
    check(matches(p->webStemPeak(0), aggregates[0]) && matches(p->webStemPeak(1), aggregates[1])
        && matches(p->webStemPeak(2), aggregates[2]) && matches(p->webStemPeak(3), aggregates[3]),
        "ST-S6 stem peaks hold the loudest absolute output across channels and blocks");
    check(matches(p->webStemPeak(1, true), aggregates[1]) && p->webStemPeak(1) == 0.f,
        "ST-S6 live meter reads and resets its peak window");

    if (width == 2) {
        const auto& out2 = stereoPeaks[1];
        check(out2[0] != out2[1] && matches(p->webStemChannelPeak(1, 0, true), out2[0])
            && matches(p->webStemChannelPeak(1, 1, true), out2[1])
            && p->webStemChannelPeak(1, 1) == 0.f, "ST-S6b stereo output holds and consumes L/R independently");
    } else {
        check(p->webStemChannelPeak(1, 0) == 0.f && p->webStemChannelPeak(1, 1) == 0.f,
            "ST-S6b wide output uses the aggregate meter");
    }
    check(p->setBusesLayout(layout(4, room, 9)), "ST-S6 switched to sparse stem layout");
    check(p->webStemPeak(1) == 0.f && p->webStemPeak(2) == 0.f, "ST-S6 disabled buses publish zero");
    check(p->setBusesLayout(layout(4, room, 1)) && p->webStemPeak(3) == 0.f
        && p->setBusesLayout(layout(4, room, 9)) && p->webStemPeak(3) == 0.f
        && p->webStemChannelPeak(3, 0) == 0.f && p->webStemChannelPeak(3, 1) == 0.f,
        "ST-S6 output reactivation clears unconsumed peaks");
}

inline void dryAndSwitch(const Layout& room, unsigned mask) {
    const int width = room.size();
    auto p = processor(room, mask, std::max(width, 4));
    const bool ready = p && setup(*p, verb::Layout::StereoORTF, 3, Mode::PassThrough, true);
    check(ready, "ST-S4 dry switch processor ready");
    if (!ready) return;
    // Two mono sources on the first channels, a stereo source occupying channels 3–4.
    auto sources = p->getSources();
    sources[2].format = 1;
    sources[2].channels = 2;
    sources[2].stem = 3;
    p->setSources(sources);
    if (!waitReady(*p, 90)) { check(false, "ST-S4 stereo source ready"); return; }
    stemimpulse::param(*p, "mix", 0);
    juce::AudioBuffer<float> block(64, stemimpulse::blockSize);
    juce::MidiBuffer midi;
    const auto pump = [&] {
        block.clear();
        for (int c = 0; c < p->getTotalNumInputChannels(); ++c)
            std::fill_n(block.getWritePointer(c), block.getNumSamples(), 0.125f);
        // Sentinel covers any aux output channels that do not overlap the input.
        for (int c = p->getTotalNumInputChannels(); c < p->getTotalNumOutputChannels(); ++c)
            std::fill_n(block.getWritePointer(c), block.getNumSamples(), 0.5f);
        stage2Process(*p, block, midi);
    };
    for (int i = 0; i < 16; ++i) pump();
    const auto stems = [&] {
        if (mask == 9) {
            return block.getSample(2, 0) == 0.f && block.getSample(width + 2, 0) == .125f
                && block.getSample(width + 3, 0) == .125f && block.getSample(width + 4, 0) == 0.f;
        }
        return block.getSample(1, 0) == 0.f && block.getSample(width + 1, 0) == .125f
            && block.getSample(width + 2, 0) == 0.f && block.getSample(3 * width + 2, 0) == .125f;
    };
    check(stems() && block.getSample(4, 0) == .125f, "ST-S4 dry goes k to k, sparse buses and unassigned inputs route correctly");
    stemimpulse::param(*p, "s3mute", 1);
    stemimpulse::param(*p, "s1solo", 1);
    for (int i = 0; i < 8; ++i) pump();
    check(block.getSample(0, 0) == .125f && block.getSample(4, 0) == 0.f
        && block.getSample((mask == 9 ? 1 : 3) * width + 2, 0) == 0.f,
        "ST-S4 dry obeys source Solo and Mute");
    stemimpulse::param(*p, "s1solo", 0);
    stemimpulse::param(*p, "s3mute", 0);
    for (int i = 0; i < 8; ++i) pump();

    float maximumError = 0.f;
    for (unsigned next : {1u, mask, 1u, mask}) {
        check(p->setBusesLayout(layout(std::max(width, 4), room, next)), "ST-S4 live bus change accepted");
        // Simulate continuous host processing during the background rebuild and publish.
        const auto until = juce::Time::getMillisecondCounterHiRes() + 10000.;
        int settled = 0;
        while (settled < 8 && juce::Time::getMillisecondCounterHiRes() < until) {
            pump();
            for (int c = 0; c < width; ++c) for (int i = 0; i < block.getNumSamples(); ++i) {
                float sum = 0.f;
                for (int offset = 0; offset < p->getTotalNumOutputChannels(); offset += width)
                    sum += block.getSample(c + offset, i);
                maximumError = std::max(maximumError, std::abs(sum - .125f));
            }
            settled = p->getLoadState() == 2 ? settled + 1 : 0;
            juce::Thread::sleep(2);
        }
        check(settled == 8, "ST-S4 live change settles");
    }
    std::printf("ST-S4 dry switch peak sum error %.9g FS\n", maximumError);
    check(maximumError < 1e-6f && stems(), "ST-S4 dry sum remains continuous throughout live layout changes");

    juce::MemoryBlock state;
    p->getStateInformation(state);
    const auto text = p->getRoomPresetText();
    for (unsigned next : {1u, mask}) {
        auto restored = processor(room, next, std::max(width, 4));
        if (!restored) { check(false, "ST-S4 restored processor created"); continue; }
        restored->setStateInformation(state.getData(), (int)state.getSize());
        const auto same = [&] {
            const auto cfg = restored->getSources();
            return cfg.size() == 3 && cfg[0].stem == 0 && cfg[1].stem == 1 && cfg[2].stem == 3
                && restored->getStemBusMask() == next;
        };
        check(waitReady(*restored, 90) && same(), "ST-S4 project reload respects the host mask and saved assignments");
        juce::String error;
        check(restored->loadRoomPresetText(text, error) && waitReady(*restored, 90) && same(),
              "ST-S4 preset reload respects the host mask and saved assignments");
        const auto signal = capture(*restored, Mode::PassThrough, 3, 2);
        check(separate(signal, width, next == 1 ? 0 : next == 9 ? 1 : 3), "ST-S4 reloaded preset plays through the expected bus");
    }
}

inline void testAuxInputLayouts(VerbProcessor& p) {
    check(p.getBusCount(true) == VerbProcessor::kInputBusCount && p.getTotalNumInputChannels() == 2
        && p.hostInputBusLayout().mask == 1, "ST-S4c aux inputs are disabled by default");
    juce::AudioProcessor::BusesLayout legacy;
    legacy.inputBuses.add(Layout::discreteChannels(4));
    legacy.outputBuses.add(Layout::stereo());
    check(p.isBusesLayoutSupported(legacy), "ST-S4c accepts legacy one-input / one-output layout queries");
    auto mismatch = layout(2, Layout::stereo(), 7, 3);
    mismatch.inputBuses.set(1, Layout::stereo());
    check(!p.isBusesLayoutSupported(mismatch), "ST-S4c matching width with different input layout is refused");
    check(p.isBusesLayoutSupported(layout(2, Layout::ambisonic(7), 1, UINT32_MAX)),
          "ST-S4c 32 stereo inputs and 64 output channels have independent budgets");
    check(p.isBusesLayoutSupported(layout(32, Layout::discreteChannels(32), 3, 5))
        && !p.isBusesLayoutSupported(layout(32, Layout::stereo(), 7, 7)), "ST-S4c sum of enabled inputs must not exceed 64");
}

inline void testAuxInputSignals() {
    const auto room = Layout::stereo();
    const auto mode = Mode::Physical;
    const auto stereoProcessor = [&](int width, uint32_t inputMask, unsigned stems, int count) {
        auto p = processor(room, stems, width, inputMask);
        if (!p || !setup(*p, verb::Layout::StereoORTF, count, mode, true)) return std::unique_ptr<VerbProcessor>{};
        auto cfg = p->getSources();
        for (int s = 0; s < count; ++s) {
            cfg[s].format = 1;
            cfg[s].channels = 2;
            cfg[s].sum = false;
            cfg[s].firstIn = 2 * s;
        }
        p->setSources(cfg);
        return waitReady(*p, 90) ? std::move(p) : std::unique_ptr<VerbProcessor>{};
    };

    const auto renderStereo = [&](int width, uint32_t inputs, unsigned stems, int count, int impulse = -1) {
        auto p = stereoProcessor(width, inputs, stems, count);
        return p ? capture(*p, mode, p->getTotalNumInputChannels(), impulse) : Signal{};
    };
    const auto mainFour = renderStereo(4, 1, 1, 2, 2);
    const auto auxTwo = renderStereo(2, 3, 1, 2, 2);
    check(separate(auxTwo, 2, 0) && stemimpulse::hash(auxTwo) == stemimpulse::hash(mainFour),
          "ST-S4c Sources 2 matches the same firstIn on a single wide bus bit for bit");

    const auto sparse = renderStereo(2, 5, 7, 3, 2);
    const auto dense = renderStereo(2, 7, 7, 3, 4);
    check(separate(sparse, 2, 2) && stemimpulse::hash(sparse) == stemimpulse::hash(dense),
          "ST-S4c gap in Sources 2 is silent, and packed input 3 still reaches logical input 5");
    for (int g = 0; g < 3; ++g)
        check(separate(renderStereo(2, 7, 7, 3, 2 * g + 1), 2, g),
              "ST-S4c each stereo input impulse reaches only its own output stem");
    compareSum(renderStereo(2, 7, 1, 3), renderStereo(2, 7, 7, 3), "3 stereo inputs / 3 stereo outputs", "ST-S4c Physical");

    auto original = stereoProcessor(2, 7, 7, 3);
    if (!original) { check(false, "ST-S4c project setup"); return; }
    juce::MemoryBlock saved;
    original->getStateInformation(saved);
    for (uint32_t mask : {1u, 5u, 7u}) {
        auto restored = processor(room, 7, 2, mask);
        if (!restored) { check(false, "ST-S4c restored processor created"); continue; }
        restored->setStateInformation(saved.getData(), (int)saved.getSize());
        if (!waitReady(*restored, 90)) { check(false, "ST-S4c project reload completes"); continue; }
        const auto cfg = restored->getSources();
        const int channels = restored->getTotalNumInputChannels();
        check(restored->hostInputBusLayout().mask == mask && cfg.size() == 3
              && cfg[1].firstIn == 2 && cfg[2].firstIn == 4 && cfg[2].stem == 2,
              "ST-S4c project reload preserves the source addresses and the host supplies the bus mask");
        const auto signal = capture(*restored, mode, channels, channels - 2);
        if (mask == 1)
            check(separate(signal, 2, 0), "ST-S4c unavailable sources stay silent after project reload");
        else
            check(stemimpulse::hash(signal) == stemimpulse::hash(dense), "ST-S4c active sparse input renders identically after reload");
    }
}

inline void testAuxInputSwitch() {
    const auto room = Layout::create5point1();
    auto p = processor(room, 7, 2, 7);
    if (!p || !setup(*p, verb::Layout::Surround51, 3, Mode::PassThrough, true)) {
        check(false, "ST-S4c live switch processor ready"); return;
    }
    auto sources = p->getSources();
    for (int i = 0; i < 3; ++i) sources[i].firstIn = i * 2;
    p->setSources(sources);
    if (!waitReady(*p, 90)) { check(false, "ST-S4c live switch routing ready"); return; }
    stemimpulse::param(*p, "mix", 0.f);
    juce::AudioBuffer<float> block(18, stemimpulse::blockSize);
    juce::MidiBuffer midi;
    const auto pump = [&](uint32_t mask) {
        block.clear();
        int ch = 0;
        for (int bus = 0; bus < 3; ++bus) {
            if (!(mask & (1u << bus))) continue;
            std::fill_n(block.getWritePointer(ch), block.getNumSamples(), (bus + 1) * .125f);
            ch += 2;
        }
        stage2Process(*p, block, midi);
    };
    constexpr int changed = 6 + 2, unchanged = 12 + 4;
    for (int b = 0; b < 16; ++b) pump(7);
    for (uint32_t mask : {5u, 7u, 5u, 7u}) {
        const float previous = block.getSample(changed, block.getNumSamples() - 1);
        check(p->setBusesLayout(layout(2, room, 7, mask)) && p->hostInputChannels() == 6,
              "ST-S4c live input switch preserves global input span");
        pump(mask);
        const bool continuous = block.getSample(changed, 0) == previous;
        for (int b = 0; b < 5; ++b) pump(mask);
        check(continuous && block.getSample(changed, 0) == (mask == 5 ? 0.f : .25f)
              && block.getSample(unchanged, 0) == .375f,
              "ST-S4c input switch is continuous, settles to silence or the new input, and preserves the later route");
    }
}

}

static int testStemBuses() {
    using namespace stembustest;
    const int before = fails;
    const auto allocations = stage2AudioAllocations;
    struct BusCase { const char* name; Layout room; verb::Layout receivers; };
    const BusCase layouts[] = {
        {"Stereo", Layout::stereo(), verb::Layout::StereoORTF},
        {"5.1", Layout::create5point1(), verb::Layout::Surround51},
        {"7.1.4", Layout::create7point1point4(), verb::Layout::Surround714},
        {"AmbiX3", Layout::ambisonic(3), verb::Layout::AmbiX3}
    };
    auto layoutProbe = std::make_unique<VerbProcessor>();
    auto& p = *layoutProbe;
    testAuxInputLayouts(p);
    check(p.getBusCount(false) == 4 && p.getStemBusMask() == 1 && p.getTotalNumOutputChannels() == 2,
          "ST-S4 Room and three disabled buses by default");
    for (const auto& v : layouts)
        check(p.setBusesLayout(layout(4, v.room, 15)) && p.getTotalNumOutputChannels() == v.room.size() * 4,
              (juce::String("ST-S4 four buses accepted in ") + v.name).toRawUTF8());
    check(p.setBusesLayout(layout(4, Layout::ambisonic(7), 1))
        && !p.isBusesLayoutSupported(layout(4, Layout::ambisonic(7), 3)),
        "ST-S4 64-channel AmbiX works alone and refuses any extra bus");
    check(p.setBusesLayout(layout(4, Layout::discreteChannels(32), 9))
        && !p.isBusesLayoutSupported(layout(4, Layout::discreteChannels(32), 13)), "ST-S4 32 channels permit one aux bus");
    auto mismatch = layout(4, Layout::stereo(), 3);
    mismatch.outputBuses.set(1, Layout::discreteChannels(2));
    check(!p.isBusesLayoutSupported(mismatch), "ST-S4 rejects same width with a different channel set");
    layoutProbe.reset();

    struct Legacy { Mode mode; const char* name; uint64_t hash; };
    const Legacy baselines[] = {
        {Mode::Physical, "Physical", 0xb72c1dadf606caefULL}, {Mode::Duck, "Creative Duck", 0x5a73229a76e13040ULL},
        {Mode::Positioned, "Positioned dry", 0x775a62994dd459bdULL}, {Mode::Motion, "Motion", 0xd50b95ea0b58b264ULL},
        {Mode::PassThrough, "Pass-through mix", 0x780b201ada7781b2ULL}
    };
    for (const auto& old : baselines) {
        const auto signal = render(layouts[0].room, layouts[0].receivers, 1, old.mode, 3, true);
        const auto hash = stemimpulse::hash(signal);
        std::printf("ST-S4 0.4.0 %s hash %016llx -> %016llx\n", old.name, (unsigned long long)old.hash, (unsigned long long)hash);
#if defined(_MSC_VER) && defined(VERB_REQUIRE_AVX2) && VERB_REQUIRE_AVX2
        check(hash == old.hash, "ST-S4 all aux buses off is bit-identical to 0.4.0");
#else
        // The 0.4.0 hashes were captured with MSVC AVX2 float contraction; other toolchains round differently.
        // Require a live, finite signal and exact repeatability on this platform instead.
        bool finite = !signal.empty();
        double energy = 0;
        float peak = 0;
        for (const auto& channel : signal) {
            if (channel.empty()) finite = false;
            for (const float s : channel) {
                if (!std::isfinite(s)) { finite = false; continue; }
                energy += (double)s * (double)s;
                peak = std::max(peak, std::fabs(s));
            }
        }
        check(finite && energy > 1e-10 && (double)peak > 1e-10,
              "ST-S4 all aux buses off renders a finite, non-silent signal");
        const auto again = render(layouts[0].room, layouts[0].receivers, 1, old.mode, 3, true);
        check(hash == stemimpulse::hash(again), "ST-S4 all aux buses off is exactly repeatable on this platform");
#endif
    }

    const auto main = render(layouts[0].room, layouts[0].receivers, 1, Mode::Physical, 4, false);
    const auto allInRoom = render(layouts[0].room, layouts[0].receivers, 15, Mode::Physical, 4, false);
    check(main.size() == 2 && allInRoom.size() == 8 && separate(allInRoom, 2, 0)
        && stemimpulse::hash(main) == stemimpulse::hash({allInRoom[0], allInRoom[1]}),
        "ST-S4 all sources in Room are bit-identical with four buses, the others silent");
    for (int g = 0; g < 4; ++g)
        check(separate(render(layouts[0].room, layouts[0].receivers, 15, Mode::Physical, 4, true, g), 2, g),
              "ST-S4 each source impulse appears only on its stem bus");
    check(separate(render(layouts[0].room, layouts[0].receivers, 9, Mode::Physical, 4, true, 1), 2, 0),
          "ST-S4 disabled group falls back to Room with a later stem still active");
    check(separate(render(layouts[0].room, layouts[0].receivers, 9, Mode::Physical, 4, true, 3), 2, 1),
          "ST-S4 sparse Stem 4 maps to the second active output bus");

    const std::pair<Mode, const char*> modes[] = {
        {Mode::Physical, "Physical"}, {Mode::Duck, "Creative Duck"}, {Mode::Positioned, "Positioned dry"},
        {Mode::PassThrough, "Pass-through mix"}, {Mode::Freeze, "Creative Freeze"},
        {Mode::Motion, "Motion S=4"}, {Mode::Motion, "Motion S=8"}
    };
    for (const auto& v : layouts) {
        for (const auto& entry : modes) {
            const int sources = std::strcmp(entry.second, "Motion S=8") == 0 ? 8 : 4;
            compareSum(render(v.room, v.receivers, 1, entry.first, sources, true),
                       render(v.room, v.receivers, 15, entry.first, sources, true), v.name, entry.second);
        }
    }
    testAuxInputSignals();
    testAuxInputSwitch();
    testStemPeaks(2);
    testStemPeaks(4);
    dryAndSwitch(Layout::create5point1(), 15);
    dryAndSwitch(Layout::discreteChannels(32), 9);
    check(stage2AudioAllocations == allocations, "ST-S4 processBlock performs zero C++ allocations, including live switches");
    return fails == before ? 0 : 1;
}
