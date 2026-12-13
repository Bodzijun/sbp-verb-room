#include "state_early_fixture.hpp"
#include "state_test_support.hpp"

namespace {

double peakError(const std::vector<float>& a, const std::vector<float>& b) {
    double peak = 0.;
    for (size_t i = 0; i < a.size(); ++i) peak = std::max(peak, std::abs(double(a[i]) - b[i]));
    return peak;
}

double energy(const std::vector<float>& samples) {
    double sum = 0.;
    for (float a : samples) sum += double(a) * a;
    return sum;
}

float correlation(const std::vector<float>& a, const std::vector<float>& b) {
    double ab = 0.;
    for (size_t i = 0; i < a.size(); ++i) ab += double(a[i]) * b[i];
    const double denom = std::sqrt(energy(a) * energy(b));
    return denom > 0. ? (float)std::clamp(ab / denom, 0., 1.) : 1.f;
}

double tailRt60(const std::vector<float>& impulse, int channelCount) {
    std::vector<double> edc(impulse.size() / channelCount);
    double remaining = 0.;
    for (size_t i = edc.size(); i-- > 0;) {
        const auto off = (i / block) * block * channelCount + i % block;
        for (int r = 0; r < channelCount; ++r)
            remaining += double(impulse[off + r * block]) * impulse[off + r * block];
        edc[i] = remaining;
    }
    size_t at5 = 0, at35 = 0;
    const double e5 = edc[0] * std::pow(10., -.5), e35 = edc[0] * std::pow(10., -3.5);
    while (at5 < edc.size() && edc[at5] > e5) ++at5;
    at35 = at5;
    while (at35 < edc.size() && edc[at35] > e35) ++at35;
    return 2. * (at35 - at5) / 48000.;
}

Scene doorScene() {
    std::istringstream input(test::stateDoorRoom);
    return parseScene(input, "C2 door room");
}

void endpoints(const Scene& scene, const std::vector<Scene>& refs, const std::string& name, bool baseOnly) {
    const auto cfg = config(false, scene.rays);
    Engine e(scene, cfg);
    drain(e);
    check(e.stateTailStatus().phase == StateTailPhase::Ready, "state keys are ready");
    const auto& axis = scene.stateAxes.front();
    std::vector<std::vector<float>> earlyGold, lateGold;
    const auto c0 = computeStateSurfaceMask(scene);
    int lateBlocks = 0;
    for (size_t k = 0; k < (baseOnly ? 1 : refs.size()); ++k) {
        Engine ref(refs[k], cfg);
        if (!baseOnly) {
            const auto length = (int)std::ceil((ref.tailSeconds() + .3) * scene.sr / block);
            lateBlocks = std::max(lateBlocks, length);
            lateGold.push_back(impulse(ref, 4, length));
            std::printf("%s x=%.2f tail_RT60=%.4fs\n", name.c_str(), axis.keys[k].pos, tailRt60(lateGold.back(), 2));
        }
        e.setSceneState(axis.keys[k].pos);
        for (int mask : {1, 2, 3}) {
            const auto reference = impulse(ref, mask, 16);
            const auto actual = impulse(e, mask, 16);
            const double delta = peakError(actual, reference);
            const Geo keyed(refs[k], &c0), legacy(refs[k]);
            std::printf("%s x=%.2f mask=%d equal=%d delta=%.9g energy=%.9g static_energy=%.9g hash=%016llx welds=%zu/%zu shells=%zu/%zu\n",
                        name.c_str(), axis.keys[k].pos, mask, byteEqual(actual, reference), delta,
                        energy(actual), energy(reference), (unsigned long long)impulseHash(actual),
                        keyed.legWelds.size(), legacy.legWelds.size(), keyed.shells.size(), legacy.shells.size());
            if (!baseOnly) check(delta <= 1e-6, "direct and early match the static endpoint");
            if (mask == 3) earlyGold.push_back(actual);
        }
    }
    if (baseOnly) return;
    for (auto& late : lateGold) late.resize((size_t)lateBlocks * block * 2);
    if (name == "S4") {
        e.setSceneState(0.);
        const double closed = energy(impulse(e, 2, 16));
        e.setSceneState(1.);
        const double open = energy(impulse(e, 2, 16));
        std::printf("S4 early energy B->A closed=%.9g open=%.9g change_dB=%.4f\n", closed, open, 10. * std::log10(open / closed));
        check(open > closed, "hall B sends more early energy to A with both doors open");
    }
    for (size_t i = 0; i + 1 < earlyGold.size(); ++i) {
        const float rho = correlation(lateGold[i], lateGold[i + 1]);
        for (double t : {.25, .5, .75}) {
            const double x = axis.keys[i].pos + t * (axis.keys[i + 1].pos - axis.keys[i].pos);
            e.setSceneState(x);
            const auto actual = impulse(e, 3, 16);
            const auto weights = mixStateWeights(axis, x, (1u << refs.size()) - 1);
            const auto g = statePairGains(weights.w[i + 1], rho);
            auto expected = earlyGold[i];
            for (size_t n = 0; n < expected.size(); ++n)
                expected[n] = g[0] * expected[n] + g[1] * earlyGold[i + 1][n];
            Audio silence(e);
            silence.tick(e, lateBlocks);
            const auto tail = impulse(e, 4, lateBlocks);
            const double delta = peakError(actual, expected);
            std::printf("%s x=%.3f rho=%.6f ER_weight_error_FS=%.9g ER_energy=%.9g tail_RT60=%.4fs\n",
                        name.c_str(), x, rho, delta, energy(actual), tailRt60(tail, 2));
            check(delta <= 2e-6, "ER uses the same correlation-corrected weights as the tail");
        }
    }
    const double x = (axis.keys[0].pos + axis.keys[1].pos) * .5;
    e.setSceneState(x);
    const auto before = impulse(e, 3, 24);
    e.runWorkerStep();
    const auto collapsed = impulse(e, 3, 24);
    const double collapseError = peakError(before, collapsed);
    const bool folded = e.stateTailRender() == StateTailRender::Collapsed;
    std::printf("%s ER_collapse fold=%d peak_error_FS=%.9g\n", name.c_str(), folded, collapseError);
    check(folded && collapseError <= 1e-6,
          "collapsing the tail preserves the mixed ER");
}

double band1k(const std::vector<float>& samples, size_t start, int length) {
    double a = 0., b = 0.;
    for (int i = 0; i < length; ++i) {
        a += samples[start + i] * std::sin(2. * kPi * i / 48.);
        b += samples[start + i] * std::cos(2. * kPi * i / 48.);
    }
    return (a * a + b * b) / (length * (double)length);
}

double highBurstDb(const std::vector<float>& samples) {
    double worst = 1.;
    double earlier = bandEnergy(samples, 0), previous = bandEnergy(samples, 240);
    for (int i = 480; i + 240 <= (int)samples.size(); i += 240) {
        const double next = bandEnergy(samples, i);
        worst = std::max(worst, previous / std::max({earlier, next, 1e-28}));
        earlier = previous;
        previous = next;
    }
    return 10. * std::log10(worst);
}

void automation(const Scene& scene) {
    auto cfg = config(false);
    Engine e(scene, cfg);
    drain(e);
    constexpr int n = 128, window = 480;
    Audio a(e, n);
    uint64_t sample = 0;
    const auto process = [&](bool highBand) {
        for (int j = 0; j < n; ++j, ++sample)
            a.in[0][(size_t)j] = (float)(.08 * std::sin(2. * kPi * (sample % 48) / 48.)
                + (highBand ? .012 * std::sin(2. * kPi * (sample % 8) / 8.) : 0.));
        a.tick(e);
    };
    for (int mask : {1, 2}) {
        e.setSoloMask(mask);
        e.setSceneState(0.);
        for (int i = 0; i < 100; ++i) process(false);
        std::vector<float> output;
        for (int i = 0; i <= 375; ++i) {
            e.setSceneState((double)i / 375);
            process(false);
            output.insert(output.end(), a.out[0].begin(), a.out[0].end());
        }
        double prior = band1k(output, 0, window), first = prior, maxDrop = 0.;
        for (size_t i = window; i + window <= output.size(); i += window) {
            const double value = band1k(output, i, window);
            maxDrop = std::max(maxDrop, 10. * std::log10(prior / std::max(value, 1e-28)));
            prior = value;
        }
        std::printf("S1 sweep mask=%d first_1k=%.9g final_1k=%.9g max_adjacent_drop_dB=%.6f\n",
                    mask, first, prior, maxDrop);
        check(first > 1e-12 && prior > first && maxDrop <= .15, "S1 1-kHz sweep stays audible and grows monotonically");
    }
    e.setSoloMask(3);
    for (int i = 0; i < 100; ++i) process(true);
    const auto mib = e.stateTailStatus().extraMemoryMB;
    for (bool lfo : {false, true}) {
        std::vector<float> output;
        int silent = 0;
        const int blocks = lfo ? 750 : 2400;
        for (int i = 0; i < blocks; ++i) {
            e.setSceneState(lfo ? .5 + .48 * std::sin(2. * kPi * i * n * 8 / 48000.) : (double)((i / 24) % 2));
            process(true);
            double peak = 0.;
            for (float f : a.out[0]) peak = std::max(peak, (double)std::abs(f));
            silent += peak < 1e-8;
            output.insert(output.end(), a.out[0].begin(), a.out[0].end());
        }
        const double hf = highBurstDb(output);
        std::printf("S1 %s HF_4_8k_dB=%.6f silent=%d alloc=%zu bank_MiB=%.6f\n",
                    lfo ? "8Hz" : "50_cycles", hf, silent, audioAllocations, e.stateTailStatus().extraMemoryMB);
        check(silent == 0 && hf <= 4.827 && e.stateTailStatus().extraMemoryMB == mib,
              "S1 automation has no silence, HF bursts or bank growth");
    }
}

void lifecycleAndMotion(const Scene& scene) {
    auto cfg = config(true);
    cfg.motionTail = true;
    Engine e(scene, cfg);
    Audio silence(e);
    drainMotion(e);
    e.setSceneState(0.);
    const auto closed = impulse(e, 3, 20);
    const auto tail0 = impulse(e, 4, 230);
    e.setSceneState(1.);
    const auto open = impulse(e, 3, 20);
    const auto tail1 = impulse(e, 4, 230);
    std::printf("Motion ready=%d ER_gain_dB=%.6f tail_delta=%.9g\n",
                e.motionTailState() == Engine::MotionTailState::Ready,
                10. * std::log10(energy(open) / energy(closed)), peakError(tail0, tail1));
    check(e.motionTailState() == Engine::MotionTailState::Ready && !e.stateTailStatus().tailFixedInMotion
          && energy(open) > 2. * energy(closed) && peakError(tail0, tail1) > 1e-4,
          "Motion follows x for both the ER and the tail");

    auto staticRoom = buildStateKeyScene(scene, 1, 0);
    check(e.setScene(staticRoom), "scene edit removes the axis during Motion");
    for (int i = 0; i < 12; ++i) {
        e.runWorkerStep();
        silence.tick(e, 2);
    }
    check(e.stateTailStatus().keyCount == 0 && peakError(closed, impulse(e, 3, 20)) <= 1e-6,
          "axis removal restores the base early paths");
    check(e.setScene(scene), "scene edit reinstates the axis");
    silence.tick(e);
    e.runWorkerStep();
    check(e.setScene(staticRoom), "pending early world is superseded by a scene edit");

    cfg.motionTail = false;
    cfg.tailThread = true;
    cfg.manualWorker = false;
    cfg.tailRays = 24000;
    {
        Engine asynchronous(scene, cfg);
        const auto start = Clock::now();
        Audio a(asynchronous);
        while (!asynchronous.stateTailStatus().keys[0].ready
               && Clock::now() - start < std::chrono::seconds(3)) {
            a.tick(asynchronous);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        check(asynchronous.stateTailStatus().keys[0].ready, "live worker starts a state publication before destruction");
    }
}

} // namespace

int main(int argc, char** argv) try {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--t0" || mode == "--baseline-x0") {
        for (const std::string name : {"S1", "S2", "S4"}) {
            std::vector<Scene> refs;
            const auto scene = loadT0States(name, refs);
            endpoints(scene, refs, name, mode == "--baseline-x0");
            if (name == "S1" && mode == "--t0") automation(scene);
        }
    } else {
        const auto scene = doorScene();
        endpoints(scene, {buildStateKeyScene(scene, 1, 0), buildStateKeyScene(scene, 1, 1)}, "door", false);
        automation(scene);
        lifecycleAndMotion(scene);
    }
    check(audioAllocations == 0, "zero real-time allocations");
    std::printf("state_early %d/%d passed\n", checks - failures, checks);
    return failures != 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "state_early: %s\n", e.what());
    return 1;
}
