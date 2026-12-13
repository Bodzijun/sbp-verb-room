#pragma once

#ifdef _WIN32
#include "../src/bake_diagnostics.hpp"
#endif

namespace r070d6test {

constexpr int frames = 256;
constexpr int rate = 48000;
constexpr int trackChannels = 16;

static void prepare(VerbProcessor& p) {
    p.setPlayConfigDetails(trackChannels, trackChannels, rate, frames);
    p.prepareToPlay(rate, frames);
    p.setKeepRoutingEnabled(false);
}

static bool ready(VerbProcessor& p, int channels) {
    const auto deadline = juce::Time::getMillisecondCounterHiRes() + 120000.;
    juce::AudioBuffer<float> audio(trackChannels, frames);
    juce::MidiBuffer midi;
    while (juce::Time::getMillisecondCounterHiRes() < deadline) {
        audio.clear();
        stage2Process(p, audio, midi);
        if (auto engine = E9bAccess::engine(p)) {
            const auto s = engine->stateTailStatus();
            if (p.numOutputChannels() == channels && s.phase == verb::StateTailPhase::Ready && s.keyCount == 2
                && s.keys[0].ready && s.keys[1].ready && juce::String(s.reasonCode).startsWith("motion-ambix-"))
                return true;
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil(3);
    }
    const auto s = p.sceneStateTailStatus();
    std::printf("AmbiX native wait timed out ch=%d phase=%d reason=%s\n", p.numOutputChannels(), (int)s.phase, s.reasonCode);
    return false;
}

static std::vector<float> impulse(VerbProcessor& p, float x, int input) {
    p.sceneStateParameter(0)->setValue(x);
    juce::AudioBuffer<float> audio(trackChannels, frames);
    juce::MidiBuffer midi;
    constexpr int blocks = 384;
    for (int b = 0; b < blocks; ++b) {
        audio.clear();
        stage2Process(p, audio, midi);
    }
    std::vector<float> w;
    w.reserve(blocks * frames);
    for (int b = 0; b < blocks; ++b) {
        audio.clear();
        if (!b) {
            audio.setSample(input, 0, 1.f);
            audio.setSample(input + 1, 0, 1.f);
        }
        stage2Process(p, audio, midi);
        w.insert(w.end(), audio.getReadPointer(0), audio.getReadPointer(0) + frames);
    }
    return w;
}

static void measureRotation(VerbProcessor& p, int channels) {
    const auto originalPath = p.getMovementPath(verbp::kListener);
    const auto engine = E9bAccess::engine(p);
    if (!engine) return;
    constexpr std::array<const char*, 4> coordinates{"lx", "ly", "lz", "laz"};
    std::array<float, 4> originalPose{};
    for (size_t i = 0; i < coordinates.size(); ++i)
        originalPose[i] = p.apvts.getRawParameterValue(coordinates[i])->load();
    auto path = originalPath;
    path.enabled = false;
    p.setMovementPath(verbp::kListener, path);
    setP(p, "lx", 3.);
    setP(p, "ly", 5.);
    setP(p, "lz", 1.4);
    using Clock = std::chrono::steady_clock;
    juce::AudioBuffer<float> audio(trackChannels, frames);
    juce::MidiBuffer midi;
    const auto before = engine->motionStats();
#ifdef _WIN32
    DWORD_PTR originalAffinity = 0;
    const int originalPriority = GetThreadPriority(GetCurrentThread());
    if (const auto* cpu = std::getenv("VERB_D6_PIN")) {
        const int index = std::atoi(cpu);
        if (index >= 0 && index < (int)(sizeof(DWORD_PTR) * 8)) {
            originalAffinity = SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR{1} << index);
            const auto boosted = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            std::printf("D6 native render thread core=%d pinned=%d aboveNormal=%d\n", index, originalAffinity != 0, boosted != 0);
        }
    }
#endif
    constexpr double budget = 1.e6 * frames / rate;
    constexpr int count = 1200;
    std::array<double, count> times{};
    uint32_t seed = 319;
    double yaw = 90.;
    for (bool sweep : {false, true}) {
        for (int b = -256; b < count; ++b) {
            const int speed = b < count / 3 ? 30 : b < 2 * count / 3 ? 180 : 720;
            yaw = std::remainder(yaw + (double)(speed * frames) / rate, 360.);
            setP(p, "laz", yaw);
            p.sceneStateParameter(0)->setValue(sweep ? .5f + .45f * std::sin(.026f * b) : .5f);
            audio.clear();
            for (int ch = 0; ch < 10; ++ch) for (int n = 0; n < frames; ++n) {
                seed = seed * 1664525u + 1013904223u;
                audio.setSample(ch, n, .06f * (float)(seed >> 16) / 65535.f - .03f);
            }
            const auto t = Clock::now();
            stage2Process(p, audio, midi);
            if (b >= 0) times[(size_t)b] = std::chrono::duration<double, std::micro>(Clock::now() - t).count();
        }
        std::sort(times.begin(), times.end());
        const auto late = times.end() - std::upper_bound(times.begin(), times.end(), budget);
        const double p999 = times[(size_t)std::ceil(count * .999) - 1];
        std::printf("D6 native yaw %d ch movingX=%d p99.9=%.1f us max=%.1f us late=%lld/%d budget=%.1f us\n",
                    channels, sweep, p999, times.back(), (long long)late, count, budget);
        if (channels == 4) check(late == 0 && p999 < .9 * budget, "D6 native AmbiX1 yaw meets block deadlines");
    }
    const auto after = engine->motionStats();
    check(after.transitionsStarted == before.transitionsStarted && after.retraceCancelled == before.retraceCancelled,
          "D6 native yaw does not replace the Motion bank");
    for (size_t i = 0; i < coordinates.size(); ++i) setP(p, coordinates[i], originalPose[i]);
    p.setMovementPath(verbp::kListener, originalPath);
#ifdef _WIN32
    if (originalAffinity) SetThreadAffinityMask(GetCurrentThread(), originalAffinity);
    if (originalPriority != THREAD_PRIORITY_ERROR_RETURN) SetThreadPriority(GetCurrentThread(), originalPriority);
#endif
}

static int run() {
    const auto* path = std::getenv("VERB_D6_OWNER_PRESET");
    if (!path) return 2;
    const auto data = juce::File(juce::String::fromUTF8(path)).loadFileAsString();
    const size_t allocatedBefore = stage2AudioAllocations;
    for (const auto layout : {verb::Layout::AmbiX1, verb::Layout::AmbiX2, verb::Layout::AmbiX3}) {
        const auto xml = juce::parseXML(data);
        auto* state = xml ? xml->getChildByName("VerbState") : nullptr;
        auto* output = state ? state->getChildByName("Output") : nullptr;
        if (!output) return 1;
        output->setAttribute("layout", (int)layout);
        VerbProcessor p;
        prepare(p);
        juce::String error;
        const bool loaded = p.loadRoomPresetText(xml->toString(), error);
        check(loaded && p.motionTailEnabled() && p.getSources().size() == 5 &&
              verbp::buildPoints(p.getSources()).size() == 9, "D6 native owner .verbroom preserves Motion and its inputs");
        if (!loaded) return 1;
        const int ch = (int)verb::speakersFor(layout, trackChannels).size();
        const bool available = ready(p, ch);
        check(available, "D6 native AmbiX door keys reach Ready");
        if (!available) continue;
        r070d5test::tailOnly(p);
        const auto saved = p.getRoomPresetText();
        setP(p, VerbProcessor::pathParamId(verbp::kListener), 1.);
        const auto closed = impulse(p, 0.f, 8);
        const auto local = impulse(p, 0.f, 6);
        const auto open = impulse(p, 1.f, 8);
        const double a = r070c2test::energy(closed), b = r070c2test::energy(open);
        const double c = r070c2test::energy(local);

        bool reloaded = false;
        double delta = -1.;
        double reloadEnergyDb = 0.;
        double residualDb = 0.;
        {
            VerbProcessor restored;
            prepare(restored);
            reloaded = restored.loadRoomPresetText(saved, error) && ready(restored, ch);
            check(reloaded && restored.getSources().size() == 5 && restored.getOutputCfg().layout == (int)layout
                && restored.getDisplayScene().stateAxes == p.getDisplayScene().stateAxes,
                "D6 AmbiX preset reload retains door states and I/O");
            if (reloaded) {
                setP(restored, VerbProcessor::pathParamId(verbp::kListener), 1.);
                const auto reopened = impulse(restored, 1.f, 8);
                delta = p4test::maxDiff(open, reopened);
                reloadEnergyDb = r070d5test::ratio(r070c2test::energy(reopened), b);
                double residual = 0.;
                for (size_t i = 0; i < open.size(); ++i) {
                    const double error = open[i] - reopened[i];
                    residual += error * error;
                }
                residualDb = r070d5test::ratio(residual, b);
            }
        }
        const auto status = E9bAccess::engine(p)->stateTailStatus();
        std::printf("D6 native %d ch reason=%s anchors=%d MiB=%.4f W closed/open/local=%.8g/%.8g/%.8g reloadDelta=%.7g reloadDb=%.5f residualDb=%.5f\n",
                    ch, status.reasonCode, status.motionAnchorCount, status.extraMemoryMB, a, b, c, delta, reloadEnergyDb, residualDb);
        check(a < .5 * b && b > 1.e-5 && c > 1.e-5 && status.selectedKey == 1,
              "D6 owner distant tail responds to the AmbiX door and local ambience stays audible");
        check(reloaded && delta >= 0. && residualDb < -30. && std::abs(reloadEnergyDb) < .1,
              "D6 owner AmbiX impulse shape and energy survive preset reload");
        setP(p, "soloTail", 0.);
        measureRotation(p, ch);
    }
    check(stage2AudioAllocations == allocatedBefore, "D6 native processBlock has zero allocations");
    return fails ? 1 : 0;
}

} // namespace r070d6test
