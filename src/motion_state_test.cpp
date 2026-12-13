#include "state_early_fixture.hpp"
#include "state_listener_fixture.hpp"
#include "state_test_support.hpp"

namespace {

Scene fixture(const char* text) {
    std::istringstream input(text);
    return parseScene(input, "Motion state test");
}

EngineConfig motionConfig(bool shared, int rays = 4800) {
    auto cfg = config(shared, rays);
    cfg.motionTail = true;
    return cfg;
}

bool ready(const Engine& engine, unsigned mask) {
    const auto status = engine.stateTailStatus();
    unsigned have = 0;
    for (int k = 0; k < status.keyCount; ++k)
        if (status.keys[(size_t)k].ready) have |= 1u << k;
    return status.phase == StateTailPhase::Ready && !status.tailFixedInMotion && have == mask;
}

double peakDifference(const std::vector<float>& a, const std::vector<float>& b) {
    double peak = 0.;
    for (size_t i = 0; i < a.size(); ++i) peak = std::max(peak, std::abs((double)a[i] - b[i]));
    return peak;
}

double dot(const std::vector<float>& a, const std::vector<float>& b) {
    double sum = 0.;
    for (size_t i = 0; i < a.size(); ++i) sum += (double)a[i] * b[i];
    return sum;
}

void endpointsAndMix(bool shared) {
    auto scene = smallRoom(shared ? 5 : 1);
    auto cfg = motionConfig(shared);
    if (shared) {
        cfg.groups = 2;
        cfg.sourceGroups = {0, 1, 0, 1, 0};
    }
    Engine engine(scene, cfg);
    const auto& axis = scene.stateAxes.front();
    engine.setSceneState(1.);
    drainMotion(engine);
    check(ready(engine, 7), "Motion publishes the three authored key photos");
    std::vector<std::vector<float>> references;
    const int blocks = (int)std::ceil(2.85 * scene.sr / block);
    for (size_t k = 0; k < axis.keys.size(); ++k) {
        const auto& key = axis.keys[k];
        Engine independent(buildStateKeyScene(scene, axis.id, key.index), cfg);
        drainMotion(independent);
        references.push_back(impulse(independent, 4, blocks));
        engine.setSceneState(key.pos);
        engine.resetTailWorkStats();
        const auto actual = impulse(engine, 4, blocks);
        const auto parts = engine.tailWorkStats().totalParts;
        const auto delta = peakDifference(actual, references.back());
        std::printf("shared=%d key=%d x=%.2f peak_error_FS=%.9g parts=%llu/%llu\n", shared, key.index, key.pos,
                    delta, (unsigned long long)parts, (unsigned long long)independent.tailWorkStats().totalParts);
        check(delta < 1e-6 && dot(actual, actual) > 1e-8
              && parts == independent.tailWorkStats().totalParts
              && engine.stateTailStatus().selectedKey == key.index,
              "endpoint matches independent Motion IR and performs one convolution");
    }

    for (size_t k = 0; k + 1 < axis.keys.size(); ++k) {
        engine.setSceneState(std::fma(.5, axis.keys[k + 1].pos - axis.keys[k].pos, axis.keys[k].pos));
        const auto actual = impulse(engine, 4, blocks);
        const auto& a = references[k];
        const auto& b = references[k + 1];
        const double aa = dot(a, a), ab = dot(a, b), bb = dot(b, b);
        const double rho = std::clamp(ab / std::sqrt(aa * bb), 0., 1.);
        const double expectedGain = statePairGains(.5f, (float)rho)[0];
        // Each shared reference includes its own G and window EQ. Recover the
        // DSP's common scalar first, then check both independent responses.
        std::vector<float> sum(a.size());
        for (size_t i = 0; i < sum.size(); ++i) sum[i] = a[i] + b[i];
        const double gain = dot(actual, sum) / dot(sum, sum);
        double residual = 0.;
        for (size_t i = 0; i < sum.size(); ++i)
            residual = std::max(residual, std::abs(actual[i] - gain * sum[i]));
        std::printf("shared=%d pair=%zu/%zu gain=%.7f impulse_rho=%.7f residual_FS=%.9g\n",
                    shared, k, k + 1, gain, rho, residual);
        check(gain >= .49999 && gain <= .70712 && residual < 1e-5
              && (shared || std::abs(gain - expectedGain) < 1e-5)
              && engine.stateTailRender() == StateTailRender::Mix,
              "correlation-weighted Motion mix preserves both spatial corrections after settling");
    }
    Engine offline(scene, cfg);
    offline.setSceneState(1.);
    const bool copied = offline.copyTailForOffline(engine);
    const auto offlineIr = impulse(offline, 4, blocks);
    check(copied && peakDifference(offlineIr, references.back()) < 1e-6,
          "offline copy retains key spectra and uses fresh input histories");
}

void fillTone(Audio& audio, int frame) {
    for (size_t s = 0; s < audio.in.size(); ++s)
        for (size_t j = 0; j < audio.in[s].size(); ++j) {
            const int n = (frame + (int)j) % 240;
            audio.in[s][j] = (float)(.06 * std::sin(6. * kPi * n / 240. + .1 * s)
                + .03 * std::sin(20. * kPi * n / 240.) + .04 * std::sin(70. * kPi * n / 240.));
        }
}

void sweep() {
    auto scene = fixture(verb::test::stateWallRoom);
    auto& keys = scene.stateAxes.front().keys;
    keys.erase(keys.begin() + 1);
    Engine e(scene, motionConfig(false, 16000));
    Audio a(e, 128);
    e.setSoloMask(4);
    drainMotion(e);
    constexpr int blocksPerSecond = 375;
    constexpr int start = 4 * blocksPerSecond, duration = blocksPerSecond;
    std::vector<float> transition;
    transition.reserve((size_t)(duration + 4) * 128);
    std::array<double, 5> energy{};
    double before = 0., after = 0.;
    int silent = 0;
    for (int b = 0; b < 10 * blocksPerSecond; ++b) {
        const double x = std::clamp((b - start) / (double)duration, 0., 1.);
        e.setSceneState(x);
        fillTone(a, b * 128);
        a.tick(e);
        double square = 0.;
        for (const auto& channel : a.out)
            for (float v : channel) square += (double)v * v;
        if (b >= 1 * blocksPerSecond && b < start) before += square;
        if (b >= 7 * blocksPerSecond) after += square;
        if (b >= start && b < start + duration)
            energy[(size_t)(5 * (b - start) / duration)] += square;
        if (b >= start - 2 && b < start + duration + 2)
            transition.insert(transition.end(), a.out[0].begin(), a.out[0].end());
        if (b >= start && square < 1e-12) ++silent;
    }
    double worst = 1.;
    for (int n = 240; n + 480 <= (int)transition.size(); n += 120)
        worst = std::max(worst, bandEnergy(transition, n) /
            std::max({1e-28, bandEnergy(transition, n - 240), bandEnergy(transition, n + 240)}));
    const double hfDb = 10. * std::log10(worst);
    std::printf("sweep x=0..1 1s energy=%.9g %.9g %.9g %.9g %.9g E[1,4)=%.9g E[7,10)=%.9g HF_dB=%.4f silent=%d\n",
               energy[0], energy[1], energy[2], energy[3], energy[4], before, after, hfDb, silent);
    check(std::is_sorted(energy.rbegin(), energy.rend()) && after < .7 * before,
          "one-second sweep gives monotone late-energy windows and a different late endpoint");
    check(hfDb <= 6.02 && silent == 0, "Motion sweep has neither a 5 ms high-frequency spike nor a silent block");
}

double rotatingEnergy(const Scene& scene, double x) {
    Engine e(scene, motionConfig(false, 24000));
    e.setSoloMask(4);
    e.setSceneState(x);
    drainMotion(e);
    Audio a(e, 128);
    double total = 0.;
    constexpr int rate = 375;
    for (int b = 0; b < 10 * rate; ++b) {
        const auto p = scene.listenerPos;
        const double angle = 2. * kPi * b / (rate * 1.35);
        e.setListener(p.x + .9 * (std::cos(angle) - 1.), p.y + .9 * std::sin(angle), p.z, scene.listenerYaw);
        if (b == 7 * rate) e.notifyJump();
        fillTone(a, b * 128);
        a.tick(e);
        if (b >= 7 * rate)
            for (const auto& ch : a.out)
                for (float v : ch) total += (double)v * v;
    }
    return total;
}

void circle() {
    for (const auto* source : {verb::test::stateWallRoom, verb::test::stateDoorRoom}) {
        const auto scene = fixture(source);
        const double a = rotatingEnergy(scene, 0.), b = rotatingEnergy(scene, 1.);
        const double db = 10. * std::log10(b / a);
        std::printf("circle %s E[7,10)=%.9g/%.9g delta_dB=%.6f\n", scene.stateAxes.front().name.c_str(), a, b, db);
        check(std::isfinite(db) && std::abs(db) > 1.,
              "wall and aperture states are audible in the tail during a continuous listener circle");
    }
}

void rebuildAndRouting() {
    auto scene = smallRoom(5);
    auto cfg = motionConfig(true);
    Engine e(scene, cfg);
    e.setSceneState(1.);
    e.setSoloMask(4);
    drainMotion(e);
    Audio a(e);
    const auto before = impulse(e, 4, 180);
    e.setTailQuality(7200, true);
    a.tick(e);
    e.runWorkerStep();
    auto status = e.stateTailStatus();
    const bool stale = status.phase == StateTailPhase::Stale && std::strcmp(status.reasonCode, "state-rebuilding") == 0
        && status.selectedKey == 7 && status.keys[1].ready && status.keys[2].ready;
    const double peakBytes = status.extraMemoryMB;
    drainMotion(e);
    const auto quality = impulse(e, 4, 180);
    check(stale && ready(e, 7) && peakBytes <= 256. && peakDifference(before, quality) > 1e-4,
          "quality rebuild retains the old keys through ACK and then installs the new photos");

    auto changed = scene;
    changed.mats.back().alpha.fill(.68);
    const bool edited = e.setScene(changed);
    a.tick(e, 2);
    e.runWorkerStep();
    fillTone(a, 0);
    a.tick(e, 20);
    const bool retaining = e.stateTailStatus().selectedKey == 7;
    drainMotion(e);
    const auto material = impulse(e, 4, 180);
    std::printf("refresh quality_delta_FS=%.9g material_delta_FS=%.9g two_banks_MiB=%.6f\n",
                peakDifference(before, quality), peakDifference(quality, material), peakBytes);
    check(edited && retaining && ready(e, 7) && peakDifference(quality, material) > 1e-4,
          "material rebuild keeps the old key audible and changes the tail after handover");

    const std::array<int, EngineConfig::maxGroups> buses{{0, 1, 2, 3}};
    auto update = e.prepareGroupRouting(2, {0, 1, 0, 1, 0}, buses, buses);
    e.commitGroupRouting(update, [](const auto& apply) {
        audioThread = true;
        apply();
        audioThread = false;
    });
    const auto stems = impulse(e, 4, 180);
    double peak = 0., stem1 = 0.;
    for (size_t i = 0; i < material.size(); ++i) {
        const size_t packed = 4u * block * (i / (2u * block)) + i % (2u * block);
        peak = std::max(peak, std::abs((double)material[i] - (stems[packed] + stems[packed + 2u * block])));
        stem1 = std::max(stem1, std::abs((double)stems[packed + 2u * block]));
    }
    std::printf("live stem split: sum_delta_FS=%.9g second_peak_FS=%.9g\n", peak, stem1);
    check(ready(e, 7) && peak < 1e-5 && stem1 > 1e-4,
          "live stem split retains the keyed convolver and sums to the master");
}

void replacements() {
    auto scene = fixture(verb::test::stateWallRoom);
    scene.stateAxes.front().keys.erase(scene.stateAxes.front().keys.begin() + 1);
    auto changed = scene;
    changed.mats.back().alpha.fill(.84);
    Engine e(scene, motionConfig(false, 1000));
    e.setSceneState(1.);
    drainMotion(e);
    Audio silence(e);
    double peak = 0.;
    bool complete = ready(e, 3);
    std::array<double, 2> warmed{};
    for (int i = 0; i < 50; ++i) {
        const size_t variant = (size_t)i % 2;
        complete &= e.setScene(variant ? scene : changed);
        silence.tick(e);
        e.runWorkerStep();
        const auto pending = e.stateTailStatus();
        peak = std::max(peak, pending.extraMemoryMB);
        complete &= pending.phase == StateTailPhase::Stale && pending.selectedKey == 7;
        drainMotion(e);
        const auto active = e.stateTailStatus();
        if (i < 2) warmed[variant] = active.extraMemoryMB;
        complete &= ready(e, 3) && active.extraMemoryMB == warmed[variant] && active.selectedKey == 7;
    }
    std::printf("50 Motion replacements: peak_banks_MiB=%.6f steady_MiB=%.6f/%.6f\n", peak, warmed[0], warmed[1]);
    check(complete && peak > 0. && peak <= 256.,
          "50 replacements keep ready photos, bounded pending memory and stable resident size");
}

void budget() {
    auto scene = smallRoom(5, 16);
    scene.sr = 96000.;
    scene.length = 5.;
    scene.stateAxes.front().keys.erase(scene.stateAxes.front().keys.begin() + 1);
    auto cfg = motionConfig(true, 1500);
    cfg.adaptiveTail = false;
    cfg.tailBlock = 128;
    {
        Engine e(scene, cfg);
        e.setSceneState(1.);
        drainMotion(e);
        const auto status = e.stateTailStatus();
        const auto audio = impulse(e, 4, 80);
        const auto early = impulse(e, 2, 12);
        e.setSceneState(0.);
        const auto baseEarly = impulse(e, 2, 12);
        const double earlyError = peakDifference(early, baseEarly);
        std::printf("96k/B128 %.2fs rejection: phase=%d reason=%s selected=%d ready=%d/%d memory_MiB=%.6f energy=%.9g early_delta_FS=%.9g\n",
                    scene.length, (int)status.phase, status.reasonCode, status.selectedKey,
                    status.keys[0].ready, status.keys[1].ready, status.extraMemoryMB, dot(audio, audio), earlyError);
        check(status.phase == StateTailPhase::Unavailable && std::strcmp(status.reasonCode, "state-memory-budget") == 0
              && status.keys[0].ready && !status.keys[1].ready && status.selectedKey == 0
              && status.extraMemoryMB <= 256. && dot(audio, audio) > 1e-7 && earlyError > 1e-5,
              "oversized AmbiX3 bank uses key zero for the tail and retains keyed early reflections");
    }

    auto shortScene = scene;
    shortScene.length = .6;
    Engine e(shortScene, cfg);
    e.setSceneState(1.);
    drainMotion(e);
    const auto before = impulse(e, 4, 260);
    Audio silence(e);
    const auto replacements = e.motionStats().transitionsStarted;
    const bool edited = e.setScene(scene);
    silence.tick(e, 16);
    e.runWorkerStep();
    const auto rejected = e.stateTailStatus();
    const auto after = impulse(e, 4, 260);
    const double delta = peakDifference(before, after);
    std::printf("96k/B128 old bank after refusal: phase=%d reason=%s selected=%d ready=%d/%d memory_MiB=%.6f delta_FS=%.9g\n",
                (int)rejected.phase, rejected.reasonCode, rejected.selectedKey, rejected.keys[0].ready,
                rejected.keys[1].ready, rejected.extraMemoryMB, delta);
    check(edited && rejected.phase == StateTailPhase::Unavailable
          && std::strcmp(rejected.reasonCode, "state-memory-budget") == 0
          && rejected.keys[0].ready && rejected.keys[1].ready && rejected.selectedKey == 7
          && e.motionStats().transitionsStarted == replacements && delta < 1e-6,
          "oversized replacement keeps the previous keyed photo audible");
}

void equivalentPhotos() {
    auto scene = smallRoom();
    for (auto& key : scene.stateAxes.front().keys) key.overrides.clear();
    Engine e(scene, motionConfig(false));
    e.setSceneState(.72);
    drainMotion(e);
    Audio a(e);
    a.tick(e, 30);
    check(ready(e, 7) && e.stateTailRender() == StateTailRender::Collapsed,
          "equivalent photos collapse to a single transfer after the hold");
}

} // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1) {
        const std::string which(argv[1]);
        if (which == "mix") { endpointsAndMix(false); endpointsAndMix(true); }
        if (which == "sweep") { sweep(); circle(); }
        if (which == "rebuild") rebuildAndRouting();
        if (which == "lifetime") replacements();
        if (which == "budget") budget();
    } else {
        endpointsAndMix(false);
        endpointsAndMix(true);
        sweep();
        circle();
        rebuildAndRouting();
        replacements();
        budget();
        equivalentPhotos();
    }
    std::printf("Motion state callback allocations=%zu\n", audioAllocations);
    check(audioAllocations == 0, "Motion key processing and live routing allocate zero times on audio");
    std::printf("D3 Motion states: %d/%d passed\n", checks - failures, checks);
    return failures != 0;
}
