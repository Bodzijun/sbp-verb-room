#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

// Shared with the archived 0.4.0 processor probe. The caller configures the buses and manual tail worker.
namespace stemimpulse {
constexpr int blockSize = 128;
constexpr int sampleRate = 48000;

inline void param(VerbProcessor& p, const juce::String& id, float value) {
    auto* parameter = p.apvts.getParameter(id);
    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
}

enum class Mode { Physical, Duck, Positioned, Motion, PassThrough, Freeze };

inline void configure(VerbProcessor& p, Mode mode) {
    param(p, "mode", mode == Mode::Duck || mode == Mode::Freeze || mode == Mode::Motion ? 1 : 0);
    param(p, "predelay", 35);
    param(p, "stereoWidth", 160);
    param(p, "duck", mode == Mode::Duck ? 15 : 0);
    param(p, "spatialDry", mode != Mode::PassThrough);
    param(p, "mix", mode == Mode::Positioned ? 0 : mode == Mode::PassThrough ? 35 : 100);
    param(p, "freeze", 0);
    p.setMotionTailEnabled(mode == Mode::Motion);
}

template <typename Process>
bool warm(VerbProcessor& p, verb::Engine& engine, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi, Process process) {
    for (int b = 0; b < 512; ++b) {
        buffer.clear();
        process(p, buffer, midi);
        if ((b % 4) == 0 && !engine.tailIsCurrent()) engine.runWorkerStep();
    }
    return engine.tailIsCurrent();
}

template <typename Process>
std::vector<std::vector<float>> capture(VerbProcessor& p, verb::Engine& engine, Mode mode, int inputs, int impulseInput, Process process) {
    const int outputs = p.getTotalNumOutputChannels();
    juce::AudioBuffer<float> buffer(std::max(p.getTotalNumInputChannels(), outputs), blockSize);
    juce::MidiBuffer midi;
    if (!warm(p, engine, buffer, midi, process)) return {};
    const int blocks = mode == Mode::Freeze ? 750 : 200;
    std::vector<std::vector<float>> result((size_t)outputs, std::vector<float>((size_t)blocks * blockSize));
    const juce::String motionX = verbp::paramId(0, 0);
    const float x = p.apvts.getRawParameterValue(motionX)->load();
    for (int b = 0; b < blocks; ++b) {
        buffer.clear();
        if (mode == Mode::Motion)
            param(p, motionX, x + 0.15f * std::sin(b * 0.06f));
        if (mode == Mode::Freeze && b == 234) param(p, "freeze", 1);
        if (mode == Mode::Freeze && b == 420) param(p, "freeze", 0);
        for (int ch = 0; ch < inputs; ++ch) {
            if (impulseInput >= 0 && ch != impulseInput) continue;
            if (b == 0) buffer.setSample(ch, 0, 0.125f);
            if (mode == Mode::Freeze && b >= 8 && b < 234) {
                for (int i = 0; i < blockSize; ++i)
                    buffer.setSample(ch, i, 0.04f * std::sin((b * blockSize + i) * (0.024f + 0.009f * ch)));
            }
        }
        process(p, buffer, midi);
        for (int ch = 0; ch < outputs; ++ch)
            std::copy_n(buffer.getReadPointer(ch), blockSize, result[(size_t)ch].data() + b * blockSize);
    }
    return result;
}

inline uint64_t hash(const std::vector<std::vector<float>>& signal) {
    uint64_t h = 14695981039346656037ULL;
    for (const auto& channel : signal) for (float sample : channel) {
        uint32_t bits;
        std::memcpy(&bits, &sample, sizeof(bits));
        h = (h ^ bits) * 1099511628211ULL;
    }
    return h;
}
}
