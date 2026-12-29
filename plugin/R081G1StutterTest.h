#pragma once
// R081-G1: after a Motion generation handover a per-source late convolver (up to 4 points, not shared) re-syncs its
// clean input history for up to P/64 = 30 blocks. In that time motionStateSlice() skips the Scene State key lanes,
// and the lanes must not render the partial sums pre-accumulated for an older block: before the fix the same
// 512-sample component was added to every block for 0.32 s (a stutter at the block rate).
// Offline, white noise in, 512-sample blocks, Motion on, the one-door studio, Solo Tail (the direct sound and the
// early reflections through the door would mask the late field). Through the load and two clutter changes (each one
// rebuilds the room and ends with a handover) consecutive output blocks of the noise response stay uncorrelated:
// the mean correlation of consecutive blocks over any 20 blocks is ~0 without the defect and ~0.9 with it. The
// verdict does not depend on how fast the machine bakes: the handover and the sync count blocks, and every block
// after the warm-up is checked.
#include "../src/motion_aperture_fixture.hpp"

namespace r081g1stutter {

constexpr int block = 512;
constexpr int window = 20;
constexpr double limit = 0.3;

static double correlation(const float* a, const float* b, int n) {
    double ma = 0, mb = 0;
    for (int i = 0; i < n; ++i) { ma += a[i]; mb += b[i]; }
    ma /= n; mb /= n;
    double ab = 0, aa = 0, bb = 0;
    for (int i = 0; i < n; ++i) {
        const double x = a[i] - ma, y = b[i] - mb;
        ab += x * y; aa += x * x; bb += y * y;
    }
    return aa > 1e-20 && bb > 1e-20 ? ab / std::sqrt(aa * bb) : 0.;
}

struct Stream {
    VerbProcessor& p;
    juce::AudioBuffer<float> audio{2, block};
    juce::MidiBuffer midi;
    std::vector<float> previous = std::vector<float>(block, 0.f);
    uint32_t seed = 12345u;
    long long blocks = 0;
    // The mean correlation of consecutive blocks over the last 20 blocks after the warm-up; the worst of a phase
    // (load, each change) and where it was; the blocks whose window is over the limit.
    std::vector<double> recent;
    double worstWindow = 0., phaseWorst = 0.;
    long long phaseWorstAt = -1, over = 0, phaseOver = 0;
    explicit Stream(VerbProcessor& proc) : p(proc) {}
    void phase() { phaseWorst = 0.; phaseWorstAt = -1; phaseOver = 0; }
    void step() {
        for (int ch = 0; ch < 2; ++ch) {
            float* x = audio.getWritePointer(ch);
            for (int i = 0; i < block; ++i) {
                seed = seed * 1664525u + 1013904223u;
                x[i] = 0.25f * ((float)(seed >> 8) / 8388608.f - 1.f);
            }
        }
        std::memcpy(audio.getWritePointer(1), audio.getReadPointer(0), sizeof(float) * block);
        stage2Process(p, audio, midi);
        const float* out = audio.getReadPointer(0);
        float peak = 0.f;
        for (int i = 0; i < block; ++i) peak = std::max(peak, std::abs(out[i]));
        if (blocks > 50 && peak > 1e-4f) {
            recent.push_back(correlation(previous.data(), out, block));
            if ((int)recent.size() > window) recent.erase(recent.begin());
            if ((int)recent.size() == window) {
                double mean = 0;
                for (double r : recent) mean += r;
                mean /= window;
                worstWindow = std::max(worstWindow, mean);
                if (mean > phaseWorst) { phaseWorst = mean; phaseWorstAt = blocks; }
                if (mean >= limit) { ++over; ++phaseOver; }
            }
        } else recent.clear();
        std::memcpy(previous.data(), out, sizeof(float) * block);
        ++blocks;
        juce::MessageManager::getInstance()->runDispatchLoopUntil(1);
    }
    static bool ready(const verb::StateTailStatus& s) {
        bool keys = s.keyCount == 2;
        for (int k = 0; k < s.keyCount && k < (int)s.keys.size(); ++k) keys = keys && s.keys[(size_t)k].ready;
        return keys && s.motionGraphNodes == 0 && (s.phase == verb::StateTailPhase::Ready || s.phase == verb::StateTailPhase::Unavailable);
    }
    // Renders until the status went not-ready (when asked) and back to ready, then `after` more blocks (longer than the
    // handover of a 3 s room, ~300 blocks, plus the 30 blocks of the clean-history sync).
    bool settle(bool needChange, double seconds, int after) {
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.;
        bool changed = !needChange;
        while (juce::Time::getMillisecondCounterHiRes() < deadline) {
            step();
            const bool now = ready(p.sceneStateTailStatus()) && p.getLoadState() == 2;
            if (!now) changed = true;
            else if (changed) {
                for (int i = 0; i < after; ++i) step();
                return true;
            }
        }
        return false;
    }
};

static int run() {
    const int before = fails;
    std::printf("R081-G1 stutter: one-door studio, Motion on, 8000 rays, 512-sample blocks, white noise, Solo Tail, door open\n");
    VerbProcessor p;
    p.setTailSettings({8000, false});
    p.setPlayConfigDetails(2, 2, 48000, block);
    p.prepareToPlay(48000, block);
    p.setKeepRoutingEnabled(false);
    p.setMotionTailEnabled(true);
    if (auto* solo = p.apvts.getParameter("soloTail")) solo->setValueNotifyingHost(1.f);
    p.loadSceneText(verb::test::aperture::studio, "R081G1", true);
    // The door open (key 1, as the owner's scenes): the base key alone renders without key lanes.
    if (auto* door = p.sceneStateParameter(0)) door->setValueNotifyingHost(1.f);
    Stream stream(p);
    const bool loaded = stream.settle(false, 240., 600);
    std::printf("R081-G1 load: ready=%d after %lld blocks; worst %d-block mean correlation %.3f at block %lld, %lld windows >= %.2f\n",
                (int)loaded, stream.blocks, window, stream.phaseWorst, stream.phaseWorstAt, stream.phaseOver, limit);
    check(loaded, "G1 the studio loads with Motion and both door keys ready");
    for (int count : {10, 20}) {
        const auto startBlock = stream.blocks;
        stream.phase();
        const bool edited = p.editScene([count](verb::Scene& s) { s.clutter.count = count; });
        const bool rebuilt = edited && stream.settle(true, 240., 600);
        std::printf("R081-G1 clutter %d: edited=%d rebuilt=%d after %lld blocks; worst %d-block mean correlation %.3f at block %lld, %lld windows >= %.2f\n",
                    count, (int)edited, (int)rebuilt, stream.blocks - startBlock, window, stream.phaseWorst, stream.phaseWorstAt,
                    stream.phaseOver, limit);
        check(rebuilt, "G1 a clutter change rebuilds the room and the keys are ready again");
    }
    std::printf("R081-G1 worst %d-block mean correlation %.3f (limit %.2f), %lld windows over the limit in %lld blocks\n", window,
                stream.worstWindow, limit, stream.over, stream.blocks);
    check(stream.worstWindow < limit,
          "G1 no output block repeats after a Motion handover (consecutive blocks of the noise response stay uncorrelated)");
    return fails == before ? 0 : 1;
}

} // namespace r081g1stutter
