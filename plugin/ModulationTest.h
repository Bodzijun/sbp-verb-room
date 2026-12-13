#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <sstream>
#include <tuple>
#include <vector>
#include "Modulation.h"
#include "MovementPath.h"
#include "P4Test.h"

namespace g4test {

static const char* kBoxScene =
    "sr 48000\nlength 1.0\nheight 4.0\n"
    "material plaster 0.05 0.05 0.06 0.07 0.08 0.09 0.10 0.05 0.30\n"
    "floor plaster\nceiling plaster\n"
    "wall 0 0 12 0 plaster\nwall 12 0 12 10 plaster\n"
    "wall 12 10 0 10 plaster\nwall 0 10 0 0 plaster\n"
    "listener 2.0 5.0 1.5 0\n"
    "source S1 3.5 5.0 1.5 0 0 0 0\n"
    "receiver L 2.0 5.0 1.5 55 0.1\n"
    "receiver R 2.0 5.0 1.5 -55 0.1\n";

struct PlayHeadMock final : juce::AudioPlayHead {
    bool playing = false;
    int64_t samples = 0;
    double sr = 48000.0;
    juce::Optional<PositionInfo> getPosition() const override {
        PositionInfo info;
        info.setIsPlaying(playing);
        info.setTimeInSamples(samples);
        info.setTimeInSeconds((double)samples / sr);
        return info;
    }
};

static verbp::ModulationRoute makeRoute(
    int obj, verbp::ModDriver drv, double inMin, double inMax,
    verbp::ModTarget tgt, double outMin, double outMax,
    double attMs = 0.0, double relMs = 0.0, int tgtObj = -1)
{
    verbp::ModulationRoute r;
    r.enabled = true;
    r.object = obj;
    r.driver = drv;
    r.targetObject = tgtObj;
    r.target = tgt;
    r.attackMs = attMs;
    r.releaseMs = relMs;
    r.curve.inputMin = inMin;
    r.curve.inputMax = inMax;
    r.curve.outputMin = outMin;
    r.curve.outputMax = outMax;
    r.curve.invert = false;
    r.curve.clamp = true;
    r.curve.nodeCount = 2;
    r.curve.nodes[0] = {0.0, 0.0, false};
    r.curve.nodes[1] = {1.0, 1.0, false};
    return r;
}

static double goertzelMag(const std::vector<float>& x, double sr, double freqHz) {
    const double w = 2.0 * verb::kPi * freqHz / sr;
    const double cosw = std::cos(w), sinw = std::sin(w);
    const double coeff = 2.0 * cosw;
    double q0 = 0.0, q1 = 0.0, q2 = 0.0;
    for (float s : x) {
        q0 = coeff * q1 - q2 + (double)s;
        q2 = q1;
        q1 = q0;
    }
    const double re = q1 - q2 * cosw;
    const double im = q2 * sinw;
    return std::sqrt(re * re + im * im);
}

static double butterworthLpfMagDb(double f, double fc) {
    const double r = f / fc;
    return -10.0 * std::log10(1.0 + r * r * r * r);
}

static double rbjLpfMagDb(double f, double fc, double sr) {
    double b0, b1, b2, a1, a2;
    verbp::BiquadFilter::makeLowPass(sr, fc, b0, b1, b2, a1, a2);
    const double w = 2.0 * verb::kPi * f / sr;
    const std::complex<double> z(std::cos(-w), std::sin(-w));
    const std::complex<double> num = b0 + b1 * z + b2 * z * z;
    const std::complex<double> den = 1.0 + a1 * z + a2 * z * z;
    return 20.0 * std::log10(std::max(1e-12, std::abs(num / den)));
}

static std::vector<float> captureImpulseCh0(VerbProcessor& p, int totalBlocks = 16, int warmupBlocks = 0, double amp = 1.0f) {
    const int n = 128;
    const int inCh = std::max(2, p.getTotalNumInputChannels());
    juce::AudioBuffer<float> buf(inCh, n);
    juce::MidiBuffer midi;
    for (int i = 0; i < warmupBlocks; ++i) {
        buf.clear();
        stage2Process(p, buf, midi);
    }
    std::vector<float> out;
    out.reserve((size_t)(totalBlocks * n));
    for (int b = 0; b < totalBlocks; ++b) {
        buf.clear();
        if (b == 0) {
            for (int c = 0; c < inCh; ++c) buf.setSample(c, 0, (float)amp);
        }
        stage2Process(p, buf, midi);
        for (int i = 0; i < n; ++i) out.push_back(buf.getSample(0, i));
    }
    return out;
}

static void drainTail(VerbProcessor& p, int blocks = 128) {
    const int inCh = std::max(2, p.getTotalNumInputChannels());
    juce::AudioBuffer<float> buf(inCh, 128);
    juce::MidiBuffer midi;
    auto eng = E9bAccess::engine(p);
    const auto until = juce::Time::getMillisecondCounterHiRes() + 5000.0;
    while (eng && !eng->tailIsCurrent() && juce::Time::getMillisecondCounterHiRes() < until) {
        buf.clear();
        stage2Process(p, buf, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
    }
    for (int i = 0; i < blocks; ++i) {
        buf.clear();
        stage2Process(p, buf, midi);
    }
}

static void primeCreativeAndSettle(VerbProcessor& p, int blocks = 12) {
    juce::AudioBuffer<float> buf(std::max(2, p.getTotalNumInputChannels()), 128);
    juce::MidiBuffer midi;
    for (int i = 0; i < blocks; ++i) {
        buf.clear();
        stage2Process(p, buf, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(1);
    }
}

static double peakAbs(const std::vector<float>& v) {
    double m = 0.0;
    for (float x : v) m = std::max(m, (double)std::abs(x));
    return m;
}

static double rmsEnergy(const std::vector<float>& v, size_t start = 0, size_t end = 0) {
    if (end == 0 || end > v.size()) end = v.size();
    double e = 0.0;
    for (size_t i = start; i < end; ++i) e += (double)v[i] * (double)v[i];
    return std::sqrt(e / std::max<size_t>(1, end - start));
}

}  // namespace g4test

static int testR060SpatialDrivers() {
    using namespace verbp;
    using g4test::makeRoute;

    {
        ModulationProcessor mod;
        mod.reset();
        ModRouteSet set{};
        set.count = 2;
        set.routes[0] = makeRoute(0, ModDriver::HeightAboveFloor, 0, 3, ModTarget::None, 0, 1);
        set.routes[1] = set.routes[0];
        set.routes[1].object = kModListenerObject;
        WallSnapshot walls{};
        ZoneSnapshotPoly plate{};
        plate.vertCount = 4;
        plate.vx = {0, 2, 2, 0};
        plate.vy = {0, 0, 2, 2};
        walls.floorZoneCount = 3;
        const double floorHeights[] = {-1.0, 1.0, 2.0};
        for (int i = 0; i < 3; ++i) {
            plate.z = floorHeights[i];
            walls.floorZones[(size_t)i] = plate;
        }
        walls.ceilZoneCount = 1;
        plate.z = 2.5;
        walls.ceilZones[0] = plate;

        double poses[kModMaxSources + 1][4]{};
        std::array<SourceModState, kModMaxSources> sources{};
        GlobalModState global{};
        float raw[kMaxModRoutes]{};
        uint8_t active[kMaxModRoutes]{};
        double host[kMaxModHostOuts]{};
        auto eval = [&](int count = 3) {
            mod.evaluateSegment(set, count, poses, nullptr, nullptr, walls, true, 1, 128, 48000,
                                sources, global, raw, nullptr, active, host);
            return active[0] != 0;
        };
        poses[0][0] = poses[0][1] = 1;
        poses[kModListenerObject][2] = 3;
        check(eval() && raw[0] == 0 && raw[1] == 1, "A2 Height at Z=0 and listener over the highest floor");
        poses[0][2] = 0.5;
        check(eval() && raw[0] == 0.5f, "A2 Height below plates uses Z=0 (including material zones)");
        poses[0][2] = 1.25;
        check(eval() && raw[0] == 0.25f, "A2 Height between overlapping plates");
        poses[0][0] = 2; poses[0][2] = 3;
        check(eval() && raw[0] == 1.0f, "A2 Height includes the edge and ignores a raised ceiling");
        poses[0][0] = 2.01;
        check(eval() && raw[0] == 3.0f, "A2 Height outside plates uses the ground");

        set.count = 1;
        auto& route = set.routes[0];
        route.driver = ModDriver::AngleOffAxis;
        std::fill_n(poses[0], 4, 0.0);
        auto* listener = poses[kModListenerObject];
        listener[0] = 3; listener[2] = 0; listener[3] = 78;
        check(eval() && raw[0] == 0, "A2 Angle ahead is 0 degrees regardless of listener yaw");
        poses[0][3] = 90;
        check(eval() && raw[0] == 90, "A2 Angle to the side is 90 degrees");
        poses[0][3] = 180;
        check(eval() && raw[0] == 180, "A2 Angle behind is 180 degrees");
        listener[0] = 0; listener[2] = 3;
        check(eval() && raw[0] == 90, "A2 Angle directly above the source is 90 degrees");
        listener[2] = 0;
        check(eval() && raw[0] == 0, "A2 Angle at coincident centres is 0 degrees");
        route.object = kModListenerObject;
        check(!validModRoute(route) && !eval(), "A2 Angle cannot use Listener as driver object");

        route.object = 0;
        route.driver = ModDriver::SourceToSourceDistance;
        poses[1][0] = 3; poses[1][1] = 4; poses[1][2] = 12;
        check(!eval() && raw[0] == 0, "A2 missing reference is inactive");
        route.refObject = 1;
        route.curve.inputMax = 13;
        route.hostOut = 1;
        check(eval() && raw[0] == 13 && host[0] == 1, "A2 distance 3-4-12 = 13 m and drives Mod Out");
        check(!eval(1) && raw[0] == 0, "A2 reference outside the live source list is inactive");
        route.refObject = 0;
        check(!eval(), "A2 self reference is inactive");
        route.refObject = 2;
        check(eval() && raw[0] == 0, "A2 different sources at coincident centres are valid");

        route.refObject = 1;
        eval();
        mod.snapped = false;
        route.refObject = 2;
        route.releaseMs = 1000;
        const double expected = 0.5 * std::exp(-128.0 / 48000.0);
        check(eval() && std::abs(host[0] - expected) < 1e-12, "A2 replacing reference resets normalized smoothing to neutral");
        poses[2][0] = std::numeric_limits<double>::quiet_NaN();
        check(!eval() && raw[0] == 0, "A2 nonfinite reference pose is inactive");

        ModMidiGenerator<kMaxModRoutes> generator;
        route.midi.mode = ModMidiMode::Gate;
        ModMidiRouteInput in{&route.midi, true, 1.0, 13.0, modRouteMidiIdentity(route)};
        std::vector<int> events;
        const auto record = [&](const ModMidiEvent& event) { events.push_back(event.status); };
        generator.process(&in, 1, 0, 128, 48000, record);
        route.refObject = 1;
        in.norm = 0;
        in.identity = modRouteMidiIdentity(route);
        generator.process(&in, 1, 128, 128, 48000, record);
        check(events == std::vector<int>{0x90, 0x80}, "A2 changing reference releases a held MIDI Gate note");
    }

    // The driven source and listener are stationary. Only the silent driver/reference moves.
    auto processor = std::make_unique<VerbProcessor>();
    auto& p = *processor;
    p.setTailSettings({4000, false});
    p.setPlayConfigDetails(2, 2, 48000, 128);
    p.prepareToPlay(48000, 128);
    check(waitReady(p, 90), "A2 processor ready");
    const auto room = juce::String(g4test::kBoxScene) +
        "source S2 6 5 1.5 0 0 0 0\n"
        "zone floor plaster 5 4 9 4 9 6 5 6\n"
        "zone floor plaster at 1 5 4 9 4 9 6 5 6\n"
        "zone floor plaster at 2 5 4 9 4 9 6 5 6\n"
        "zone ceiling plaster at 3 5 4 9 4 9 6 5 6\n";
    p.loadSceneText(room, "R060 spatial drivers", true);
    if (!waitReady(p, 90)) { check(false, "A2 test room loads"); return 1; }
    auto configs = p.getSources();
    configs.resize(2);
    configs[0].format = configs[1].format = 0;
    configs[0].firstIn = 0; configs[1].firstIn = 1;
    p.setSources(configs);
    check(waitReady(p, 90), "A2 test room has two mono source inputs and stereo output");
    setP(p, "mode", 1);
    setP(p, "soloDirect", 1);
    setP(p, "spatialDry", 1);
    setP(p, "s2x", 6); setP(p, "s2y", 5); setP(p, "s2z", 1.5);
    setP(p, "s1x", 3.5); setP(p, "s1y", 5); setP(p, "s1z", 1.5);
    setP(p, "lx", 2); setP(p, "ly", 5); setP(p, "lz", 1.5);

    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer midi;
    midi.ensureSize(4096);
    auto telemetry = [&] {
        for (int i = 0; i < 48; ++i) {
            audio.clear();
            stage2Process(p, audio, midi);
        }
        VerbProcessor::ModLiveSample sample{};
        int count = 0;
        p.webModTelemetry(&sample, 1, count);
        return sample;
    };
    auto impulse = [&] {
        g4test::drainTail(p, 128);
        double peak = 0;
        for (int b = 0; b < 16; ++b) {
            audio.clear();
            if (b == 0) audio.setSample(0, 0, 1.0f);
            stage2Process(p, audio, midi);
            peak = std::max(peak, (double)audio.getMagnitude(0, 0, audio.getNumSamples()));
        }
        return peak;
    };

    auto height = makeRoute(1, ModDriver::HeightAboveFloor, 0, 1, ModTarget::SourceGain, 0, -12, 0, 0, 0);
    auto angle = makeRoute(1, ModDriver::AngleOffAxis, 0, 180, ModTarget::SourceGain, 0, -12, 0, 0, 0);
    auto distance = makeRoute(0, ModDriver::SourceToSourceDistance, 2.5, 6.5, ModTarget::SourceGain, 0, -12);
    distance.refObject = 1;
    struct PoseCase {
        const char* name;
        ModulationRoute route;
        const char* param;
        double lo, hi, rawLo, rawHi;
    };
    const std::array<PoseCase, 3> cases{{
        {"Height", height, "s2z", 1, 1.9, 0, 0.9},
        {"Angle", angle, "s2az", 180, 0, 0, 180},
        {"S2S", distance, "s2x", 6, 10, 2.5, 6.5}
    }};
    for (auto c : cases) {
        c.route.hostOut = 1;
        c.route.midi.mode = ModMidiMode::CC;
        // Reset the other source coordinates before measuring this case.
        setP(p, "s2x", 6); setP(p, "s2z", 1.5); setP(p, "s2az", 180);
        check(p.setModulationRoutes({c.route}), "A2 accepts gain + host + MIDI route");
        setP(p, c.param, c.lo);
        const auto xml = p4test::stateXml(p);
        const auto preset = p.getRoomPresetText();
        auto render = [&] {
            setP(p, c.param, c.lo);
            const auto lo = impulse();
            setP(p, c.param, c.hi);
            const auto hi = impulse();
            return std::array<double, 2>{lo, hi};
        };
        const auto baseline = render();
        const double ratio = baseline[1] / baseline[0];
        const double expected = std::pow(10.0, c.route.curve.evaluate(c.rawHi) / 20.0);
        std::printf("A2 %s impulse low %.8f high %.8f ratio %.6f expected %.6f\n",
                    c.name, baseline[0], baseline[1], ratio, expected);
        check(baseline[0] > 1e-5 && std::abs(ratio - expected) < 0.01, "A2 measured gain change matches the route curve");
        auto sameRender = [&] {
            if (!waitReady(p, 90) || p.getModulationRoutes() != std::vector<ModulationRoute>{c.route}) return false;
            const auto reloaded = render();
            const double errorDb = std::max(std::abs(20 * std::log10(reloaded[0] / baseline[0])),
                                            std::abs(20 * std::log10(reloaded[1] / baseline[1])));
            std::printf("A2 %s impulse reload maximum error %.6g dB\n", c.name, errorDb);
            return std::isfinite(errorDb) && errorDb < 0.01;
        };
        check(p4test::loadStateXml(p, xml) && sameRender(), "A2 XML state reload preserves route and both impulses");
        juce::String error;
        p.setKeepRoutingEnabled(false);
        check(p.loadRoomPresetText(preset, error) && sameRender(), "A2 format-2 preset reload preserves route and both impulses");
        p.setKeepRoutingEnabled(true);
        check(p.loadRoomPresetText(preset, error) && sameRender(), "A2 Keep I/O reload preserves local route and both impulses");
        p.setKeepRoutingEnabled(false);

        setP(p, c.param, c.lo);
        const auto audible = telemetry();
        const auto host = p.modOutParameter(0)->getValue();
        const auto midiValue = p.webMidiLastMessage(0);
        auto external = c.route;
        external.target = ModTarget::None;
        external.targetObject = -1;
        external.curve.outputMin = 0;
        external.curve.outputMax = 1;
        p.setModulationRoutes({external});
        const auto externalOnly = telemetry();
        check(audible.active && externalOnly.active && std::abs(audible.raw - c.rawLo) < 2e-5 &&
              audible.raw == externalOnly.raw && host == p.modOutParameter(0)->getValue() &&
              midiValue != 0 && midiValue == p.webMidiLastMessage(0),
              "A2 DSP and external-only branches agree on raw driver, Mod Out and MIDI CC");
    }

    // Height reads unscaled poses and unscaled floor plates.
    setP(p, "s2x", 6); setP(p, "s2z", 1.5);
    height.target = ModTarget::None;
    height.targetObject = -1;
    height.curve.outputMin = 0; height.curve.outputMax = 1;
    p.setModulationRoutes({height});
    const auto at100 = telemetry();
    setP(p, "size", 150);
    const auto sizeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!p.isWebSceneCurrent() && std::chrono::steady_clock::now() < sizeDeadline) {
        audio.clear();
        stage2Process(p, audio, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(10);
    }
    check(p.isWebSceneCurrent(), "A2 Size rebuild completes");
    const auto at150 = telemetry();
    check(at100.active && at150.active && std::abs(at100.raw - 0.5f) < 2e-5f && at150.raw == at100.raw,
          "A2 Height remains 0.5 m with Size at 150 percent");

    std::printf("A2 Height raw with Size 100/150: %.7f / %.7f m\n", at100.raw, at150.raw);

    setP(p, "size", 100);
    MovementPath path;
    path.points = {{3.5, 5, 1.25}, {4.5, 5, 1.25}};
    path.enabled = true;
    path.wander.enabled = true;
    path.wander.ampVertM = 0.12;
    path.wander.rateHz = 0.9;
    path.wander.pinEnds = false;
    setP(p, "s1path", 0.5);
    MovementPath follower;
    follower.enabled = true;
    follower.follow.target = 0;
    follower.follow.offset[2] = 0.25;
    check(p.setMovementPath(0, path) && p.setMovementPath(1, follower) && waitReady(p, 90),
          "A2 follower path with vertical Wander configured");
    const auto followerHeight = telemetry();
    const auto live = p.livePosition(1);
    std::printf("A2 follower Height %.7f at live Z %.7f\n", followerHeight.raw, live[2]);
    check(followerHeight.active && std::abs(followerHeight.raw - live[2]) < 2e-5 &&
          std::abs(followerHeight.raw - 1.5) > 1e-4, "A2 Height uses the follower's Wander-displaced centre");

    check(p.setMovementPath(0, {}) && p.setMovementPath(1, {}), "A2 clears follower and driver paths");
    setP(p, "s2x", 6); setP(p, "s2z", 1.5); setP(p, "s2az", 0); setP(p, "s2path", 0);
    angle.target = ModTarget::None; angle.targetObject = -1;
    angle.curve.outputMin = 0; angle.curve.outputMax = 1;
    p.setModulationRoutes({angle});
    path = MovementPath{};
    path.enabled = true;
    path.points = {{6, 5, 1.5}, {5, 5, 1.5}};
    path.orient = true;
    path.orientOffset = 90;
    p.setMovementPath(1, path);
    const auto tangent = telemetry();
    path.orient = false;
    path.lookAt = true;
    path.lookTarget = kModListenerObject;
    path.orientOffset = 0;
    p.setMovementPath(1, path);
    const auto looking = telemetry();
    path.lookTarget = 31;
    p.setMovementPath(1, path);
    const auto fallback = telemetry();
    std::printf("A2 Angle tangent/look-at/fallback %.6f / %.6f / %.6f\n", tangent.raw, looking.raw, fallback.raw);
    // The pose is read after APVTS quantization and segment interpolation.
    check(tangent.active && std::abs(tangent.raw - 90) < 1e-3 && looking.active && looking.raw < 1e-3 &&
          fallback.active && std::abs(fallback.raw - 180) < 1e-3, "A2 Angle tracks Along path with offset, Look at and manual fallback");
    p.setSourceDirectivity(1, "th_koeln_voice_sentence", 0.8, {}, {}, {}, 90.0, 35.0, 20.0);
    const auto aimed = telemetry();
    check(aimed.active && std::abs(aimed.raw - fallback.raw) < 1e-3, "A2 Angle ignores instrument profile Aim");
    p.setSourceDirectivity(1, "none", 1.0);

    p.setMovementPath(1, {});
    p.setModulationRoutes({distance});
    auto saved = juce::parseXML(p4test::stateXml(p));
    if (saved) {
        if (auto* mod = saved->getChildByName("Modulation"))
            if (auto* route = mod->getChildByName("Route")) route->removeAttribute("refObject");
    }
    check(saved && p4test::loadStateXml(p, saved->toString()) && waitReady(p, 90) &&
          p.getModulationRoutes().size() == 1 && p.getModulationRoutes()[0].refObject == -1 &&
          !telemetry().active, "A2 state with missing reference retains the inactive route for repair");

    auto globalDistance = distance;
    globalDistance.target = ModTarget::Mix;
    globalDistance.curve.outputMin = 0; globalDistance.curve.outputMax = -25;
    p.setModulationRoutes({distance, globalDistance});
    const auto pairedPreset = p.getRoomPresetText();
    configs.resize(1);
    p.setSources(configs);
    p.setKeepRoutingEnabled(true);
    juce::String error;
    check(p.loadRoomPresetText(pairedPreset, error) && waitReady(p, 90) &&
          p.getSources().size() == 1 && p.getModulationRoutes().empty(),
          "A2 Keep I/O checks local indices for both local and imported routes");
    std::printf("A2 spatial drivers: %d failures\n", fails);
    return fails ? 1 : 0;
}

static int testR060DirectOcclusion() {
    using namespace verbp;
    const std::string base = std::string(g4test::kBoxScene) +
        "material screen 0.1 0.1 0.1 0.1 0.1 0.1 0.1 0 0\n"
        "transmit screen 6.020599913 6.020599913 6.020599913 6.020599913 6.020599913 6.020599913 6.020599913\n";
    const std::string partial = "wall 2.75 2 2.75 8 screen 0.5 2.5\n";
    const std::string opaque = "wall 2.75 4 2.75 6 plaster 0 4\n";
    auto parse = [&](const std::string& suffix) {
        std::istringstream stream(base + suffix);
        return verb::parseScene(stream, "A3 occlusion");
    };
    verb::EngineConfig cfg;
    cfg.tailThread = false;
    cfg.manualWorker = true;
    cfg.sharedTail = true;
    cfg.tailRays = 1000;
    cfg.erOrder = 1;
    auto run = [&](const std::string& suffix, double z = 1.5, bool ambix = false, bool splitReceivers = false) {
        auto scene = parse(suffix);
        if (ambix)
            scene.receivers = verb::makeReceiverArray(verb::Layout::AmbiX3, scene.listenerPos, 0.1, 16);
        else
            scene.receivers.resize(splitReceivers ? 2 : 1);
        if (splitReceivers) scene.receivers[1].pos.y = 8;
        if (z > 0) {
            scene.listenerPos.z = z;
            for (auto& receiver : scene.receivers) receiver.pos.z = z;
            scene.sources[0].pos.z = z;
        } else {
            scene.listenerPos.z = scene.receivers[0].pos.z = 1.1;
            scene.sources[0].pos.z = 1.9;
        }
        auto engine = std::make_unique<verb::Engine>(scene, cfg);
        engine->setSoloMask(1);
        float in[128]{}, out[16][128]{};
        const float* ip[] = {in};
        float* op[16]{};
        for (int i = 0; i < engine->numReceivers(); ++i) op[i] = out[i];
        // Activate after the regular source solve has settled and gone idle.
        for (int i = 0; i < 420; ++i) engine->process(ip, op, 128);
        check(!engine->directOcclusionSnapshot(), "A3 no snapshot without a request");
        engine->requestDirectOcclusion(1);
        const auto* snap = engine->directOcclusionSnapshot();
        check(snap && !(*snap)[0].valid, "A3 first request waits for a control solve");
        engine->process(ip, op, 128);
        const auto initial = (*engine->directOcclusionSnapshot())[0];
        const double percent = initial.valid ? 100 * (1 - initial.sumT2 / initial.receiverCount) : -1;
        std::vector<float> response;
        for (int i = 0; i < 12; ++i) {
            in[0] = i == 0 ? 1.f : 0.f;
            engine->process(ip, op, 128);
            response.insert(response.end(), out[0], out[0] + 128);
        }
        const auto held = (*engine->directOcclusionSnapshot())[0];
        check(held.valid && held.sumT2 == initial.sumT2, "A3 stationary point keeps its last measurement");
        engine->notifyJump();
        check(!engine->directOcclusionSnapshot(), "A3 jump immediately masks the previous measurement");
        engine->process(ip, op, 128);
        check(engine->directOcclusionSnapshot() && (*engine->directOcclusionSnapshot())[0].valid,
              "A3 jump is followed by a fresh solve");
        engine->requestDirectOcclusion(0);
        engine->requestDirectOcclusion(1);
        check(!(*engine->directOcclusionSnapshot())[0].valid, "A3 re-enabled point cannot reuse a stale measurement");
        if (suffix.empty() && !ambix) {
            engine->process(ip, op, 128);
            check(engine->setScene(parse(opaque)) && !engine->directOcclusionSnapshot(),
                  "A3 pending world invalidates the previous snapshot");
            engine->process(ip, op, 128);
            const auto* fresh = engine->directOcclusionSnapshot();
            check(fresh && (*fresh)[0].valid && (*fresh)[0].sumT2 == 0, "A3 new world publishes its own geometry");
        }
        std::printf("A3 direct %.6f %% (%d independent receivers)\n", percent, initial.receiverCount);
        return std::make_tuple(percent, initial.receiverCount, std::move(response));
    };
    const auto [clear, monoCount, openIr] = run("");
    const auto [wall, wallCount, blockedIr] = run(opaque + "diffraction 0\n");
    const auto [through, throughCount, screenIr] = run(partial + "diffraction 0\n");
    check(clear == 0 && monoCount == 1 && wall == 100 && wallCount == 1 &&
          std::abs(through - 75) < 1e-4 && throughCount == 1, "A3 open, opaque and 0.25 energy transmission");
    check(std::abs(std::get<0>(run(partial + "wall 3 2 3 8 screen 0.5 2.5\ndiffraction 0\n")) - 93.75) < 1e-4,
          "A3 successive 0.25 energy transmissions give 93.75 percent loss");
    check(std::get<0>(run(partial, 3)) == 0 && std::get<0>(run(partial, 0.25)) == 0, "A3 legs over and under the wall are clear");
    check(std::get<0>(run("zone floor plaster at 1.5 2.4 4 3.1 4 3.1 6 2.4 6\n", -1)) == 100,
          "A3 a direct leg crossing a raised floor plate is blocked");
    const auto [wide, independent, wideIr] = run(partial + "diffraction 0\n", 1.5, true);
    check(std::abs(wide - 75) < 1e-4 && independent == 1 && !wideIr.empty(), "A3 coincident AmbiX3 channels count once");
    const auto [split, splitCount, splitIr] = run(opaque + "diffraction 0\n", 1.5, false, true);
    check(split == 50 && splitCount == 2 && !splitIr.empty(), "A3 independent receivers contribute equal weight");
    const auto [diffracted, diffCount, diffIr] = run(opaque + "diffraction 1\n");
    const auto peak = [](const std::vector<float>& ir) {
        float p = 0;
        for (float x : ir) p = std::max(p, std::abs(x));
        return p;
    };
    check(diffracted == 100 && diffCount == 1 && peak(diffIr) > 1e-5f && peak(blockedIr) < 1e-6f,
          "A3 diffraction is audible at 100 percent direct loss");
    const std::string edge = "wall 2.75 5.08 2.75 7 plaster 0 4\n";
    const double edgeOff = std::get<0>(run(edge + "diffraction 0\n"));
    const double edgeOn = std::get<0>(run(edge + "diffraction 1\n"));
    check(edgeOff == 0 && edgeOn > 1 && edgeOn < 100, "A3 clear near-edge leg is trimmed only with diffraction on");
    const double measured = g4test::goertzelMag(screenIr, 48000, 1000) / g4test::goertzelMag(openIr, 48000, 1000);
    std::printf("A3 direct 1 kHz amplitude ratio %.8f, expected %.8f\n", measured, std::sqrt(1 - through / 100));
    check(std::abs(measured - std::sqrt(1 - through / 100)) < 1e-4,
          "A3 measured direct impulse at 1 kHz agrees with the geometry");

    // The driver is silent. A separate, unobstructed input makes its modulation gain measurable.
    auto processor = std::make_unique<VerbProcessor>();
    auto& p = *processor;
    E9bAccess::useManualTailWorker(p);
    p.setTailSettings({4000, false});
    p.setPlayConfigDetails(2, 2, 48000, 128);
    p.prepareToPlay(48000, 128);
    const auto load = [&](const std::string& wallText) {
        p.loadSceneText(juce::String(base + wallText + "source S2 2 3 1.5 0 0 0 0\ndiffraction 0\n"),
                        "A3 modulation", true);
        return waitReady(p, 90);
    };
    if (!load(partial)) { check(false, "A3 modulation room ready"); return 1; }
    auto sources = p.getSources();
    sources.resize(2);
    sources[0].format = sources[1].format = 0;
    sources[0].firstIn = 0;
    sources[1].firstIn = 1;
    p.setSources(sources);
    if (!waitReady(p, 90)) { check(false, "A3 mono sources ready"); return 1; }
    setP(p, "mode", 1);
    setP(p, "soloDirect", 1);
    setP(p, "spatialDry", 1);
    setP(p, "lx", 2); setP(p, "ly", 5); setP(p, "lz", 1.5);
    setP(p, "s1x", 3.5); setP(p, "s1y", 5); setP(p, "s1z", 1.5);
    setP(p, "s2x", 2); setP(p, "s2y", 3); setP(p, "s2z", 1.5);

    auto route = g4test::makeRoute(0, ModDriver::DirectOcclusion, 0, 100, ModTarget::SourceGain, 0, -12, 0, 0, 1);
    route.hostOut = 1;
    route.midi.mode = ModMidiMode::Gate;
    auto listenerRoute = route;
    listenerRoute.object = kModListenerObject;
    check(!validModRoute(listenerRoute) && p.setModulationRoutes({route}), "A3 accepts source routes and rejects Listener");

    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer midi;
    midi.ensureSize(8192);
    g4test::PlayHeadMock head;
    head.playing = true;
    p.setPlayHead(&head);
    auto process = [&](float sample = 0.f) {
        audio.clear();
        midi.clear();
        audio.setSample(1, 0, sample);
        stage2Process(p, audio, midi);
        head.samples += 128;
    };
    auto telemetry = [&] {
        VerbProcessor::ModLiveSample sample{};
        int count = 0;
        p.webModTelemetry(&sample, 1, count);
        return sample;
    };
    auto warm = [&] { for (int i = 0; i < 64; ++i) process(); };
    auto impulse = [&] {
        warm();
        float peakValue = 0.f;
        for (int i = 0; i < 16; ++i) {
            process(i == 0 ? 1.f : 0.f);
            peakValue = std::max(peakValue, audio.getMagnitude(0, 0, 128));
        }
        return peakValue;
    };
    process();
    check(!telemetry().active, "A3 route is inactive before a new Bundle publishes its first solve");
    warm();
    check(telemetry().active && std::abs(telemetry().raw - 75) < 1e-4 &&
          std::abs(p.modOutParameter(0)->getValue() - 0.75f) < 1e-5f &&
          (p.webMidiLastMessage(0) & 0xf0) == 0x90, "A3 source drives raw telemetry, Mod Out and MIDI Gate");
    head.samples += 96000;
    process();
    bool releasedOnSeek = false, retriggeredOnSeek = false;
    for (const auto event : midi) {
        const auto message = event.getMessage();
        releasedOnSeek |= message.isNoteOff() && message.getNoteNumber() == route.midi.number;
        retriggeredOnSeek |= message.isNoteOn();
    }
    check(!telemetry().active && releasedOnSeek && !retriggeredOnSeek,
          "A3 stationary seek invalidates driver and releases MIDI Gate");
    warm();
    check(telemetry().active && std::abs(telemetry().raw - 75) < 1e-4, "A3 new control solve reactivates driver after seek");
    auto external = route;
    external.target = ModTarget::None;
    external.targetObject = -1;
    external.curve.outputMax = 1;
    check(p.setModulationRoutes({external}), "A3 route supports the external-only branch");
    const float basePeak = impulse();
    check(telemetry().active && std::abs(telemetry().raw - 75) < 1e-4, "A3 external-only branch reads the same snapshot");
    p.setModulationRoutes({route});
    const float modPeak = impulse();
    const double expected = std::pow(10., route.curve.evaluate(75) / 20.);
    std::printf("A3 modulation impulse ratio %.8f expected %.8f\n", modPeak / basePeak, expected);
    check(basePeak > 1e-5 && std::abs(modPeak / basePeak - expected) < 1e-4, "A3 route gain matches the measured impulse");

    const auto xml = p4test::stateXml(p);
    const auto preset = p.getRoomPresetText();
    const auto sameRender = [&] {
        return waitReady(p, 90) && p.getModulationRoutes() == std::vector<ModulationRoute>{route} &&
               std::abs(impulse() - modPeak) < 1e-5 && telemetry().active && std::abs(telemetry().raw - 75) < 1e-4 &&
               (p.webMidiLastMessage(0) & 0xf0) == 0x90;
    };
    check(p4test::loadStateXml(p, xml) && sameRender(), "A3 XML reload preserves route, impulse and Gate");
    for (bool keep : {false, true}) {
        juce::String error;
        p.setKeepRoutingEnabled(keep);
        check(p.loadRoomPresetText(preset, error) && sameRender(),
              keep ? "A3 Keep I/O reload preserves local route, impulse and Gate" : "A3 .verbroom reload preserves route, impulse and Gate");
    }
    p.setKeepRoutingEnabled(false);

    // One stereo source with independent points on either side of the wall's projection.
    auto pair = sources[0];
    pair.format = 1;
    pair.channels = 2;
    pair.sum = false;
    pair.freePoints = true;
    pair.ox = {0, 0}; pair.oy = {0, 3}; pair.oz = {0, 0};
    if (load(opaque)) {
        p.setSources({pair});
        if (waitReady(p, 90)) {
            setP(p, "s1x", 3.5); setP(p, "s1y", 5); setP(p, "s1z", 1.5); setP(p, "s1az", 0);
            setP(p, "lx", 2); setP(p, "ly", 5); setP(p, "lz", 1.5);
            p.setModulationRoutes({external});
            warm();
            check(telemetry().active && std::abs(telemetry().raw - 50) < 1e-4,
                  "A3 two points with one blocked leg average to 50 percent");
        } else check(false, "A3 two-point source ready");
    } else check(false, "A3 replacement scene ready");
    p.setPlayHead(nullptr);
    return fails ? 1 : 0;
}

namespace a4test {
using namespace verbp;
using stembustest::Signal;
using stembustest::Layout;

static ModulationRoute level(ModTarget target, double db, int address) {
    auto route = g4test::makeRoute(kModListenerObject, ModDriver::Y, 0, 6, target, db, db);
    if (target == ModTarget::PortalLevel) route.portalId = address;
    else route.outBus = address;
    return route;
}

static verb::Portal echo(int id, double delay) {
    verb::Portal portal;
    portal.id = id;
    portal.name = "Stage echo";
    portal.pos = {4.0, 7.0, 1.8};
    portal.azimuthDeg = -90;
    portal.widthM = 8;
    portal.levelDb = 0;
    portal.echo.delayMode = verb::EchoDelayMode::Time;
    portal.echo.delayMs = delay;
    portal.echo.taps = 1;
    portal.echo.feedback = 0.16;
    portal.echo.spread = portal.echo.modDepth = 0;
    return portal;
}

static bool weighted(const Signal& base, const Signal& actual, float gainRoom, float gainAux) {
    if (actual.empty() || actual.size() != base.size()) return false;
    const size_t width = actual.size() / 2;
    double peak = 0, error = 0, sumError = 0, auxPeak = 0;
    for (size_t ch = 0; ch < actual.size(); ++ch) {
        if (actual[ch].size() != base[ch].size()) return false;
        const float scale = ch < width ? gainRoom : gainAux;
        for (size_t i = 0; i < base[ch].size(); ++i) {
            const double ref = base[ch][i];
            peak = std::max(peak, std::abs(ref));
            if (ch >= width) auxPeak = std::max(auxPeak, std::abs(ref));
            error = std::max(error, std::abs(actual[ch][i] - ref * scale));
            if (ch < width) {
                const double refSum = ref * scale + base[ch + width][i] * gainAux;
                sumError = std::max(sumError, std::abs(actual[ch][i] + actual[ch + width][i] - refSum));
            }
        }
    }
    std::printf("A4 weighted peak %.8g aux %.8g error %.8g sum error %.8g\n", peak, auxPeak, error, sumError);
    return peak > 1e-7 && auxPeak > 1e-7 && error <= peak * 2e-5 && sumError <= peak * 3e-5;
}

static void outWetPaths() {
    using Mode = stembustest::Mode;
    const auto cut = level(ModTarget::OutBusLevel, -6, 4);
    const float gain = (float)std::pow(10., -6. / 20.);
    constexpr int freezeStepBlock = 320;
    const auto captureWet = [&](Mode mode, bool modulated, float& duckDb) {
        auto p = stembustest::processor(Layout::stereo(), 9, 4);
        if (!p || !stembustest::setup(*p, verb::Layout::StereoORTF, 4, mode, true)) return Signal{};
        if (modulated && mode != Mode::Freeze) p->setModulationRoutes({cut});
        auto engine = E9bAccess::engine(*p);
        if (!engine) return Signal{};
        int blocks = 0;
        const auto process = [&](VerbProcessor& proc, juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) {
            if (modulated && mode == Mode::Freeze && blocks == 512 + freezeStepBlock)
                proc.setModulationRoutes({cut});
            ++blocks;
            stage2Process(proc, audio, midi);
            duckDb = std::max(duckDb, std::abs(proc.webDuckReductionDb()));
        };
        return stemimpulse::capture(*p, *engine, mode, 4, -1, process);
    };
    for (const auto mode : {Mode::Duck, Mode::Freeze}) {
        float baseDuck = 0.f, modDuck = 0.f;
        const auto base = captureWet(mode, false, baseDuck);
        const auto mod = captureWet(mode, true, modDuck);
        if (mode == Mode::Freeze) {
            double frozenEnergy = 0;
            if (base.size() == 4)
                for (int i = 350 * 128; i < 420 * 128; ++i) frozenEnergy += (double)base[2][(size_t)i] * base[2][(size_t)i];
            auto expected = base;
            if (expected.size() == 4) {
                juce::SmoothedValue<float> envelope(1.f);
                envelope.reset(48000.0, 0.020);
                envelope.setTargetValue(gain);
                for (size_t i = freezeStepBlock * 128; i < expected[2].size(); ++i) {
                    const float g = envelope.getNextValue();
                    expected[2][i] *= g;
                    expected[3][i] *= g;
                }
            }
            check(frozenEnergy > 1e-8 && weighted(expected, mod, 1, 1),
                  "A4 an Out level change during held Freeze preserves the internal waveform");
        } else {
            check(baseDuck > 0.f && baseDuck == modDuck && weighted(base, mod, 1, gain),
                  "A4 Out scales wet audio with the same internal Duck reduction");
        }
    }

    auto lfe = stembustest::processor(Layout::create5point1(), 9, 12);
    if (!lfe) { check(false, "A4 5.1 processor ready"); return; }
    auto output = lfe->getOutputCfg();
    output.layout = (int)verb::Layout::Surround51;
    lfe->setOutputCfg(output);
    std::vector<SourceCfg> sources(2);
    sources[0].format = sources[1].format = 5;
    sources[1].firstIn = 6;
    sources[1].stem = 3;
    lfe->setSources(sources);
    setP(*lfe, "mix", 100);
    setP(*lfe, "spatialDry", 1);
    setP(*lfe, "mode", 1);
    if (!waitReady(*lfe, 90)) { check(false, "A4 5.1 LFE layout ready"); return; }
    juce::AudioBuffer<float> audio(12, 193);
    juce::MidiBuffer midi;
    const auto impulse = [&](bool modulated) {
        lfe->setModulationRoutes(modulated ? std::vector<ModulationRoute>{cut} : std::vector<ModulationRoute>{});
        for (int i = 0; i < 40; ++i) { audio.clear(); stage2Process(*lfe, audio, midi); }
        audio.clear();
        audio.setSample(3, 0, 0.25f);
        audio.setSample(9, 0, 0.125f);
        stage2Process(*lfe, audio, midi);
        std::array<float, 12> outputSamples{};
        for (int ch = 0; ch < 12; ++ch) outputSamples[(size_t)ch] = audio.getSample(ch, 0);
        return outputSamples;
    };
    const auto base = impulse(false);
    const auto mod = impulse(true);
    const auto lfeIndex = (size_t)Layout::create5point1().getChannelIndexForType(Layout::LFE);
    check(base[lfeIndex] != 0.f && base[6 + lfeIndex] != 0.f &&
          base[lfeIndex] == mod[lfeIndex] && std::abs(base[6 + lfeIndex] * gain - mod[6 + lfeIndex]) < 1e-7f,
          "A4 Out scales the packed auxiliary LFE after the LFE mix");
}

static void outTransitions() {
    auto p = stembustest::processor(Layout::stereo(), 9, 2);
    if (!p || !stembustest::setup(*p, verb::Layout::StereoORTF, 2, stembustest::Mode::PassThrough, true)) {
        check(false, "A4 Out transition processor ready");
        return;
    }
    auto sources = p->getSources();
    sources[1].stem = 3;
    p->setSources(sources);
    dryfoldtest::mode(*p, false);
    setP(*p, "mix", 0); setP(*p, "spatialDry", 0); setP(*p, "mode", 1);
    if (!waitReady(*p, 90)) { check(false, "A4 transition fixture ready"); return; }
    auto out = level(ModTarget::OutBusLevel, -6, 4);
    const float cut = (float)std::pow(10., -6. / 20.);
    g4test::PlayHeadMock head;
    head.playing = true;
    p->setPlayHead(&head);
    const auto tone = [](int64_t sample) { return 0.13f + 0.05f * std::sin((float)(sample % 48000) * 0.03f); };
    juce::AudioBuffer<float> audio(4, 193);
    juce::MidiBuffer midi;
    auto pump = [&] {
        audio.clear();
        for (int i = 0; i < audio.getNumSamples(); ++i) {
            audio.setSample(0, i, 0.15f);
            audio.setSample(1, i, tone(head.samples + i));
        }
        stage2Process(*p, audio, midi);
        head.samples += audio.getNumSamples();
    };
    for (int i = 0; i < 10; ++i) pump();
    p->setModulationRoutes({out});
    pump();
    const float first = audio.getSample(3, 0) / tone(head.samples - audio.getNumSamples());
    const float expected = 1.f + (cut - 1.f) / 960.f;
    check(std::abs(first - expected) < 2e-6, "A4 Out step starts with a sample gain ramp on a continuous tone");
    for (int i = 0; i < 10; ++i) pump();
    auto room = out;
    room.outBus = 1;
    p->setModulationRoutes({room});
    pump();
    const float returning = audio.getSample(3, 0) / tone(head.samples - audio.getNumSamples());
    check(std::abs(returning - (cut + (1.f - cut) / 960.f)) < 2e-6 &&
          std::abs(audio.getSample(0, 0) / 0.15f - expected) < 2e-6,
          "A4 changing the address returns the previous Out to unity and ramps the new one");
    p->setModulationRoutes({out});
    for (int i = 0; i < 10; ++i) pump();
    head.samples += 48000;
    pump();
    check(std::abs(audio.getSample(3, 0) / tone(head.samples - audio.getNumSamples()) - expected) < 2e-6,
          "A4 Out seek restarts the ramp from unity");
    for (int i = 0; i < 10; ++i) pump();
    const float previous = audio.getSample(3, audio.getNumSamples() - 1);
    sources[1].stem = 0;
    p->setSources(sources);
    if (waitReady(*p, 90)) {
        pump();
        check(std::abs(audio.getSample(3, 0) - previous) < 2e-6,
              "A4 same-mask source reassignment starts from the last scaled sample");
    } else check(false, "A4 same-mask reassignment ready");
    p->setPlayHead(nullptr);
}

static int outLevel() {
    auto ptr = stembustest::processor(Layout::stereo(), 9, 4);
    if (!ptr || !stembustest::setup(*ptr, verb::Layout::StereoORTF, 4, stembustest::Mode::PassThrough, true)) {
        check(false, "A4 sparse Out 1 and Out 4 ready");
        return 1;
    }
    auto& p = *ptr;
    auto sources = p.getSources();
    sources[1].firstIn = 0;
    sources[3].firstIn = 1; // Pass-through only sees the two main output positions.
    p.setSources(sources);
    if (!waitReady(p, 90)) { check(false, "A4 dry fixtures ready"); return 1; }
    setP(p, "mode", 1);
    setP(p, "mix", 0);
    juce::AudioBuffer<float> block(4, 512);
    juce::MidiBuffer midi;
    midi.ensureSize(16384);
    auto tick = [&](int size, bool impulse = false, bool bypass = false) {
        block.setSize(4, size, false, false, true);
        block.clear();
        midi.clear();
        if (impulse) for (int i = 0; i < 4; ++i) block.setSample(i, 0, 0.125f);
        if (bypass) p.processBlockBypassed(block, midi);
        else stage2Process(p, block, midi);
    };
    const int sizes[] = {128, 193, 447, 512};
    const auto render = [&] {
        auto engine = E9bAccess::engine(p);
        for (int i = 0; i < 300; ++i) {
            tick(sizes[i % 4]);
            if (i % 4 == 0 && engine && !engine->tailIsCurrent()) engine->runWorkerStep();
        }
        Signal result((size_t)p.getTotalNumOutputChannels());
        for (int i = 0; i < 96; ++i) {
            tick(sizes[i % 4], i == 0);
            for (int ch = 0; ch < p.getTotalNumOutputChannels(); ++ch)
                result[(size_t)ch].insert(result[(size_t)ch].end(), block.getReadPointer(ch), block.getReadPointer(ch) + block.getNumSamples());
        }
        return result;
    };
    auto out = level(ModTarget::OutBusLevel, -6, 4);
    auto zero = level(ModTarget::OutBusLevel, 0, 4);
    auto missing = level(ModTarget::OutBusLevel, -30, 0);
    auto disabled = level(ModTarget::OutBusLevel, -30, 3);
    disabled.hostOut = 1;
    disabled.midi.mode = ModMidiMode::CC;
    const float cut = (float)std::pow(10., -6. / 20.);
    const float boost = (float)std::pow(10., 6. / 20.);
    for (int dry = 0; dry <= 2; ++dry) {
        dryfoldtest::mode(p, dry != 0);
        setP(p, "spatialDry", dry == 2 ? 1 : 0);
        p.setModulationRoutes({});
        const auto base = render();
        p.setModulationRoutes({zero, missing});
        const auto neutral = render();
        check(dry == 2 ? weighted(base, neutral, 1, 1) : base == neutral,
              "A4 zero and unassigned Out targets preserve the dry impulse");
        p.setModulationRoutes({out, disabled});
        check(weighted(base, render(), 1, cut),
              dry == 0 ? "A4 Pass-through dry and sparse Out 4" : dry == 1 ? "A4 Fold-down dry and sparse Out 4" : "A4 Positioned dry and sparse Out 4");
        VerbProcessor::ModLiveSample samples[2]{};
        int count = 0;
        check(p.webModTelemetry(samples, 2, count) && samples[0].audioTargetAvailable &&
              !samples[1].audioTargetAvailable && samples[1].active && p.webMidiSendCount(1) > 0,
              "A4 disabled physical address remains an active external route");
        auto plus = level(ModTarget::OutBusLevel, 12, 4);
        p.setModulationRoutes({out, plus});
        check(weighted(base, render(), 1, boost), "A4 sums two route deltas before multiplying Out 4");
        if (dry == 0) {
            auto extrapolated = out;
            extrapolated.curve.inputMax = 1;
            extrapolated.curve.outputMin = 0;
            extrapolated.curve.outputMax = 12;
            extrapolated.curve.clamp = false;
            p.setModulationRoutes({extrapolated, level(ModTarget::OutBusLevel, -18, 4)});
            const auto extrapolatedAudio = render();
            const bool hasTelemetry = p.webModTelemetry(samples, 2, count);
            const double sumDb = extrapolated.curve.evaluate(samples[0].raw) - 18;
            check(hasTelemetry && samples[0].value > 12 && weighted(base, extrapolatedAudio, 1, (float)std::pow(10., sumDb / 20.)),
                  "A4 clamps the Out sum after including an unclamped curve contribution");
            p.setModulationRoutes({plus, plus});
            check(weighted(base, render(), 1, (float)std::pow(10., 12. / 20.)), "A4 clamps the sum at +12 dB");
            auto minus = level(ModTarget::OutBusLevel, -48, 4);
            p.setModulationRoutes({minus, minus});
            check(weighted(base, render(), 1, 0.001f), "A4 clamps the sum at -60 dB");
            p.setModulationRoutes({out});
            render();
            tick(128, true, true);
            check(block.getSample(0, 0) == 0.125f && block.getSample(3, 0) == 0.f, "A4 host Bypass keeps the direct main path");
            auto off = out;
            off.enabled = false;
            p.setModulationRoutes({off});
            check(base == render(), "A4 disabling an Out route settles at exact unity");
            p.setModulationRoutes({out});
            render();
            setP(p, "mode", 0);
            check(base == render(), "A4 Physical returns Out to exact unity");
            setP(p, "mode", 1);
        }
    }
    dryfoldtest::mode(p, true);
    setP(p, "spatialDry", 0);
    check(p.setBusesLayout(stembustest::layout(4, Layout::stereo(), 1)) && waitReady(p, 90), "A4 disables Out 4 in host");
    p.setModulationRoutes({});
    const auto folded = render();
    p.setModulationRoutes({out});
    check(folded == render(), "A4 disabled Out's sources fold to Room without being scaled by the disabled address");
    check(p.setBusesLayout(stembustest::layout(4, Layout::stereo(), 9)) && waitReady(p, 90), "A4 sparse Out 4 re-enabled");
    const auto actual = render();
    const auto xml = p4test::stateXml(p);
    const auto preset = p.getRoomPresetText();
    const auto same = [&] { return waitReady(p, 90) && p.getModulationRoutes() == std::vector<ModulationRoute>{out} && render() == actual; };
    check(p4test::loadStateXml(p, xml) && same(), "A4 Out XML impulse round trip");
    juce::String error;
    check(p.loadRoomPresetText(preset, error) && same(), "A4 Out .verbroom impulse round trip");
    outWetPaths();
    outTransitions();
    return fails ? 1 : 0;
}

static void portalStep() {
    std::istringstream text(g4test::kBoxScene);
    auto scene = verb::parseScene(text, "A4 Portal step");
    verb::EngineConfig cfg;
    cfg.erOrder = 1;
    cfg.tailThread = false;
    cfg.tailRays = 2000;
    verb::Engine noEcho(scene, cfg);
    scene.portals = {echo(3, 80)};
    verb::Engine reference(scene, cfg), modulated(scene, cfg);
    for (auto* engine : {&noEcho, &reference, &modulated}) engine->setSoloMask(2);
    struct Window {
        double cross = 0.0, power = 0.0;
        double gain() const { return power > 0.0 ? cross / power : 0.0; }
    } initial, first, cut, release, restored;
    const int blockLengths[] = {128, 193, 447, 512};
    const verb::PortalLevelDelta delta{3, -6};
    int stamp = 0;
    for (int i = 0; i < 210; ++i) {
        const int n = blockLengths[i % 4];
        float input[512], dry[2][512], plain[2][512], effected[2][512];
        for (int j = 0; j < n; ++j) input[j] = (float)(0.125 * std::sin(2.0 * verb::kPi * 733 * (stamp + j) / 48000.0));
        const float* in[] = {input};
        float* dryOut[] = {dry[0], dry[1]};
        float* plainOut[] = {plain[0], plain[1]};
        float* effectOut[] = {effected[0], effected[1]};
        noEcho.process(in, dryOut, n);
        reference.process(in, plainOut, n);
        const bool down = i >= 80 && i < 140;
        modulated.process(in, effectOut, n, nullptr, 0.0, &delta, down ? 1 : 0);
        Window* window = i == 80 ? &first : i == 140 ? &release
            : i >= 65 && i < 80 ? &initial : i >= 132 && i < 140 ? &cut : i >= 195 ? &restored : nullptr;
        if (window) for (int j = 0; j < n; ++j) {
            const double r = plain[0][j] - dry[0][j], m = effected[0][j] - dry[0][j];
            window->cross += r * m;
            window->power += r * r;
        }
        stamp += n;
    }
    const double gain = std::pow(10., -6. / 20.);
    std::printf("A4 Portal sine gains %.7f %.7f %.7f %.7f %.7f\n",
                initial.gain(), first.gain(), cut.gain(), release.gain(), restored.gain());
    check(std::abs(initial.gain() - 1.0) < 1e-7 && first.gain() > .90 && first.gain() < 1.0 &&
          std::abs(cut.gain() - gain) < 1e-4 && release.gain() > gain && release.gain() < gain + .07 &&
          std::abs(restored.gain() - 1.0) < 1e-4, "A4 Portal step and removal glide on a continuous sine");
}

static int portalLevel() {
    portalStep();
    auto ptr = stembustest::processor(Layout::stereo(), 9, 4);
    if (!ptr || !stembustest::setup(*ptr, verb::Layout::StereoORTF, 4, stembustest::Mode::PassThrough, true)) {
        check(false, "A4 portal test processor ready");
        return 1;
    }
    auto& p = *ptr;
    setP(p, "mode", 1);
    setP(p, "mix", 100);
    auto first = echo(3, 80), second = echo(7, 130);
    first.pos = {4.0, 4.65, 1.8};
    second.pos = {2.0, 4.65, 1.8};
    first.widthM = second.widthM = 2.0;
    auto off = first; off.enabled = false;
    const auto capture = [&] { return stembustest::capture(p, stembustest::Mode::PassThrough, 4); };
    const auto diff = [](Signal a, const Signal& b) {
        if (a.empty() || a.size() != b.size()) return Signal{};
        for (size_t ch = 0; ch < a.size(); ++ch)
            for (size_t i = 0; i < a[ch].size(); ++i) a[ch][i] -= b[ch][i];
        return a;
    };
    p.editScenePortals({off});
    const auto dry = capture();
    p.editScenePortals({first});
    const auto base = capture();
    const auto wet = diff(base, dry);
    const auto engine = E9bAccess::engine(p);
    const auto cut = level(ModTarget::PortalLevel, -6, 3);
    const float gain = (float)std::pow(10., -6. / 20.);
    p.setModulationRoutes({cut});
    const auto cutSignal = capture();
    const auto cutWet = diff(cutSignal, dry);
    check(weighted(wet, cutWet, gain, gain), "A4 Portal -6 dB scales isolated return in both stem groups");
    if (!wet.empty() && !cutWet.empty()) {
        const auto onset = [](const auto& v) {
            double peak = 0;
            for (float x : v) peak = std::max(peak, std::abs((double)x));
            return std::find_if(v.begin(), v.end(), [&](float x) { return std::abs(x) > peak * 0.01; }) - v.begin();
        };
        std::printf("A4 first portal onset %td / %td samples\n", onset(wet[0]), onset(cutWet[0]));
        check(onset(wet[0]) == onset(cutWet[0]), "A4 portal gain preserves the start of the first tap");
    }
    check(engine == E9bAccess::engine(p) && p.getPortals() == std::vector<verb::Portal>{first},
          "A4 portal modulation keeps the running engine and base portal");
    p.setModulationRoutes({level(ModTarget::PortalLevel, 0, 0)});
    check(weighted(base, capture(), 1, 1), "A4 zero portal delta restores the baseline impulse");
    p.editScenePortals({second});
    p.setModulationRoutes({});
    const auto secondWet = diff(capture(), dry);
    p.editScenePortals({first, second});
    p.setModulationRoutes({cut, level(ModTarget::PortalLevel, -6, 0)});
    const auto combined = diff(capture(), dry);
    if (!wet.empty() && !secondWet.empty()) {
        auto expected = wet;
        for (size_t ch = 0; ch < expected.size(); ++ch)
            for (size_t i = 0; i < expected[ch].size(); ++i)
                expected[ch][i] = expected[ch][i] * gain * gain + secondWet[ch][i] * gain;
        check(weighted(expected, combined, 1, 1), "A4 All plus stable ID sums independently for two equally named portals");
    }
    p.editScenePortals({first});
    for (const double limit : {-36., 12.}) {
        const auto extreme = level(ModTarget::PortalLevel, limit < 0 ? -48 : 48, 3);
        p.setModulationRoutes({extreme, extreme});
        const auto actual = diff(capture(), dry);
        const auto amplitude = (float)std::pow(10., limit / 20.);
        check(weighted(wet, actual, amplitude, amplitude), "A4 clamps the effective Portal level after adding deltas");
    }
    auto external = cut;
    external.midi.mode = ModMidiMode::CC;
    external.hostOut = 1;
    p.setModulationRoutes({external});
    for (const auto& list : {std::vector<verb::Portal>{off, second}, std::vector<verb::Portal>{second}, std::vector<verb::Portal>{}}) {
        p.editScenePortals(list);
        const auto actual = diff(capture(), dry);
        if (list.empty()) {
            float peak = 0;
            for (const auto& channel : actual)
                for (const float sample : channel) peak = std::max(peak, std::abs(sample));
            check(!actual.empty() && peak < 1e-7f, "A4 empty portal set produces no contribution");
        }
        else check(weighted(secondWet, actual, 1, 1), "A4 disabled or missing Portal ID does not retarget an enabled portal");
        VerbProcessor::ModLiveSample sample{};
        int count = 0;
        const bool fresh = p.webModTelemetry(&sample, 1, count);
        const double hostValue = p.modOutParameter(0)->getValue();
        const double expected = external.curve.evaluateNormalized(sample.raw);
        std::printf("A4 missing portal raw %.5f host %.5f expected %.5f MIDI messages %u\n",
                    sample.raw, hostValue, expected, p.webMidiSendCount(0));
        check(fresh && count == 1 && !sample.audioTargetAvailable && sample.active &&
              p.webMidiSendCount(0) > 0 && std::abs(hostValue - expected) < 1e-4,
              "A4 missing portal reports unavailable while Host and MIDI remain active");
    }
    p.editScenePortals({first});
    const auto out = level(ModTarget::OutBusLevel, -6, 4);
    p.setModulationRoutes({cut, out});
    const auto both = capture();
    check(weighted(cutSignal, both, 1, gain), "A4 Out scales the combined wet and Portal return");
    const auto xml = p4test::stateXml(p), preset = p.getRoomPresetText();
    const auto same = [&] {
        return waitReady(p, 90) && p.getModulationRoutes() == std::vector<ModulationRoute>{cut, out} &&
               p.getPortals() == std::vector<verb::Portal>{first} && weighted(both, capture(), 1, 1);
    };
    check(p4test::loadStateXml(p, xml) && same(), "A4 XML reload restores Portal/Out addresses and impulse");
    juce::String error;
    check(p.loadRoomPresetText(preset, error) && same(), "A4 .verbroom reload restores both audio targets");
    p.setKeepRoutingEnabled(true);
    const auto localOut = level(ModTarget::OutBusLevel, 6, 4);
    p.setModulationRoutes({localOut, level(ModTarget::PortalLevel, -30, 7)});
    p.editScenePortals({second});
    check(p.loadRoomPresetText(preset, error) && waitReady(p, 90) &&
          p.getPortals() == std::vector<verb::Portal>{first} &&
          p.getModulationRoutes() == std::vector<ModulationRoute>{localOut, cut} &&
          weighted(cutSignal, capture(), 1, 1.f / gain), "A4 Keep I/O imports Portal and keeps local Out with matching audio");
    return fails ? 1 : 0;
}
} // namespace a4test

static int testR060DirectivityAmount() {
    using namespace verbp;
    const auto instrument = verb::findBuiltinDirectivity("brass_trumpet_bell_model");
    if (!instrument) return 1;
    auto ptr = stembustest::processor(stembustest::Layout::stereo(), 3, 4);
    if (!ptr) return 1;
    auto& p = *ptr;
    p.setKeepRoutingEnabled(false);
    p.setMotionTailEnabled(false);
    p.setTailSettings({8000, false});
    auto output = p.getOutputCfg();
    output.layout = (int)verb::Layout::StereoORTF;
    p.setOutputCfg(output);
    p.loadSceneText(juce::String(g4test::kBoxScene) +
        "wall 3.5 3.35 3.5 4.1 plaster 0 4\ndiffraction 1\n",
        "A6 screened room", true);
    if (!waitReady(p, 90)) return 1;
    auto pair = p.getSources().front();
    pair.name = "Profile stereo";
    pair.format = 1;
    pair.channels = 2;
    pair.sum = false;
    pair.freePoints = true;
    pair.ox = {0, 0};
    pair.oy = {0, 2};
    pair.oz = {0, 0};
    pair.instrument = instrument->id;
    pair.instrumentAmount = .35;
    pair.directivity = instrument;
    auto aux = p.getSources().front();
    aux.name = "Analytic mono";
    aux.firstIn = 2;
    aux.stem = 1;
    aux.pattern = .8;
    setP(p, "s1x", 2); setP(p, "s1y", 3.2); setP(p, "s1z", 1.5); setP(p, "s1az", 10);
    setP(p, "s2x", 2); setP(p, "s2y", 6); setP(p, "s2z", 1.5);
    setP(p, "lx", 6); setP(p, "ly", 4); setP(p, "lz", 1.5);
    p.setSources({pair, aux});
    if (!waitReady(p, 90)) return 1;
    std::printf("A6 fixture channels %d in %d out, %d points\n",
                p.getTotalNumInputChannels(), p.getTotalNumOutputChannels(), p.numPoints());
    check(p.getTotalNumOutputChannels() == 4 && p.numPoints() == 3, "A6 three spatial points in Room and Out 2");
    setP(p, "mode", 1);
    setP(p, "mix", 100);
    setP(p, "predelay", 0);
    auto half = g4test::makeRoute(kModListenerObject, ModDriver::Z, 0, 6, ModTarget::DirectivityAmount, -25, -25);
    half.targetObject = 0;
    half.hostOut = 1;
    half.midi.mode = ModMidiMode::CC;
    half.midi.number = 27;
    auto otherHalf = half;
    otherHalf.hostOut = 0;
    otherHalf.midi = {};
    auto unavailable = half;
    unavailable.targetObject = 1;
    unavailable.hostOut = 2;
    unavailable.midi.number = 28;
    auto unity = half;
    unity.curve.outputMin = unity.curve.outputMax = 0;
    const std::vector<ModulationRoute> active{half, otherHalf, unavailable};
    auto render = [&](int solo, int input = -1) {
        setP(p, "soloDirect", solo == 1);
        setP(p, "soloEarly", solo == 2);
        setP(p, "soloTail", solo == 4);
        const auto captured = stembustest::capture(p, stembustest::Mode::PassThrough, 3, input);
        if (captured.empty()) std::printf("A6 capture empty, tail current=%d\n", p.isTailCurrent());
        return captured;
    };
    auto diff = [](const auto& a, const auto& b, int first, int end) {
        if (a.size() != 4 || b.size() != 4) return 1.;
        double result = 0;
        for (int ch = first; ch < end; ++ch)
            for (size_t i = 0; i < a[(size_t)ch].size(); ++i)
                result = std::max(result, std::abs((double)a[(size_t)ch][i] - b[(size_t)ch][i]));
        return result;
    };
    auto telemetry = [&](int index) {
        VerbProcessor::ModLiveSample samples[kMaxModRoutes]{};
        int count = 0;
        p.webModTelemetry(samples, kMaxModRoutes, count);
        return samples[index];
    };
    setP(p, "soloDirect", 1);
    const auto initialState = p4test::stateXml(p);
    const auto freshRender = [&](const std::vector<ModulationRoute>& routes) {
        auto fresh = stembustest::processor(stembustest::Layout::stereo(), 3, 4);
        if (!fresh || !p4test::loadStateXml(*fresh, initialState) || !waitReady(*fresh, 90))
            return stembustest::Signal{};
        fresh->setModulationRoutes(routes);
        return stembustest::capture(*fresh, stembustest::Mode::PassThrough, 3);
    };
    const auto direct = freshRender({});
    const auto neutral = freshRender({unity});
    const auto builtin = freshRender(active);
    std::printf("A6 builtin fresh unity difference %.8g, active difference Room %.8g Aux %.8g\n",
                diff(direct, neutral, 0, 4), diff(direct, builtin, 0, 2), diff(direct, builtin, 2, 4));
    check(!direct.empty() && direct == neutral && stemimpulse::hash(direct) == stemimpulse::hash(neutral),
          "A6 fresh processor keeps exact bytes with a unity route from the first block");
    check(!builtin.empty() && !direct.empty() && diff(direct, builtin, 0, 2) > 1e-6 &&
          diff(direct, builtin, 2, 4) < 2e-7,
          "A6 builtin route changes the selected stem only");
    p.setModulationRoutes(active);
    render(1);
    check(telemetry(0).active && telemetry(0).audioTargetAvailable && telemetry(0).value == -25 &&
          telemetry(2).active && !telemetry(2).audioTargetAvailable &&
          p.webMidiLastMessage(2) != 0 &&
          std::abs(p.modOutParameter(1)->getValue() - .25f) < .01f,
          "A6 Listener drives a profile and unavailable analytic target keeps its external outputs");

    auto custom = *instrument;
    custom.id = "a6_custom_trumpet";
    pair.instrument = "custom";
    pair.customDirectivityData = verb::writeVerbdir(custom);
    pair.customDirectivityName = "A6 Trumpet";
    verbp::resolveSourceDirectivity(pair);
    p.setSources({pair, aux});
    if (!waitReady(p, 90)) return 1;
    check(p.getSources()[0].directivity != nullptr && p.getSources()[0].instrument == "custom",
          "A6 custom profile loads");
    p.setModulationRoutes({});
    const std::array<std::pair<int, int>, 4> splits{{{1,0}, {1,1}, {2,-1}, {4,-1}}};
    std::array<stembustest::Signal, 4> original, amount;
    for (size_t i = 0; i < splits.size(); ++i) original[i] = render(splits[i].first, splits[i].second);
    const auto bundle = p.getLoadSerial();
    p.setModulationRoutes(active);
    for (size_t i = 0; i < splits.size(); ++i) {
        amount[i] = render(splits[i].first, splits[i].second);
        const double error = diff(original[i], amount[i], 0, 2);
        std::printf("A6 .verbroom component %zu impulse max difference %.8g\n", i, error);
        check(!original[i].empty() && !amount[i].empty() && (i == 3 ? error < 2e-7 : error > 1e-6),
              "A6 direct, diffracted and early change, late remains constant");
    }
    check(bundle == p.getLoadSerial(), "A6 route publication does not replace the Bundle");
    setP(p, "soloTail", 0);
    const auto xml = p4test::stateXml(p);
    const auto preset = p.getRoomPresetText();
    const auto sameRender = [&](const std::vector<ModulationRoute>& routes) {
        if (!waitReady(p, 90) || p.getModulationRoutes() != routes || p.getSources()[0].instrumentAmount != .35)
            return false;
        bool same = true;
        for (size_t i = 0; i < splits.size(); ++i)
            same &= diff(amount[i], render(splits[i].first, splits[i].second), 0, 4) < 2e-6;
        return same;
    };
    check(p4test::loadStateXml(p, xml) && sameRender(active), "A6 XML reload preserves the four impulse components");
    juce::String error;
    p.setModulationRoutes({});
    check(p.loadRoomPresetText(preset, error) && sameRender(active), "A6 format 2 reload restores the custom profile, route and split impulses");
    p.setKeepRoutingEnabled(true);
    auto local = active;
    local[0].curve.outputMin = local[0].curve.outputMax = -50;
    local.erase(local.begin() + 1);
    p.setModulationRoutes(local);
    check(p.loadRoomPresetText(preset, error) && sameRender(local), "A6 Keep I/O uses a different local route with the same summed impulse response");

    // Returning to the base must finish on a stationary source even after the last route has gone.
    p.setModulationRoutes({});
    check(diff(original[0], render(1, 0), 0, 4) < 2e-7, "A6 removing routes restores stationary direct audio");
    p.setModulationRoutes(active);
    render(1, 0);
    setP(p, "mode", 0);
    check(diff(original[0], render(1, 0), 0, 4) < 2e-7, "A6 Physical returns to base Amount");
    return fails ? 1 : 0;
}


static int testR060SpatialDriverRt(bool directOcclusion = false, bool addressed = false, bool profileAmounts = false, bool wide = true) {
    using namespace verbp;
    const auto width = wide ? juce::AudioChannelSet::ambisonic(3) : juce::AudioChannelSet::stereo();
    const auto layout = [&](unsigned mask) { return stembustest::layout(64, width, mask); };
    auto processor = std::make_unique<VerbProcessor>();
    auto& p = *processor;
    E9bAccess::useManualTailWorker(p);
    if (!p.setBusesLayout(layout(15))) {
        check(false, "A2 RT four 16-channel stems and 64 input channels");
        return 1;
    }
    p.setTailSettings({4000, false});
    auto output = p.getOutputCfg();
    output.layout = (int)(wide ? verb::Layout::AmbiX3 : verb::Layout::StereoORTF);
    p.setOutputCfg(output);
    std::string scene = g4test::kBoxScene;
    for (int plate = 0; plate < 8; ++plate) {
        scene += "zone floor plaster at " + std::to_string(0.2 + 0.12 * plate);
        for (int vertex = 0; vertex < 64; ++vertex) {
            const double theta = 2 * kModPi * vertex / 64;
            scene += " " + std::to_string(6 + 4 * std::cos(theta)) +
                     " " + std::to_string(5 + 4 * std::sin(theta));
        }
        scene += '\n';
    }
    p.prepareToPlay(48000, 512);
    p.loadSceneText(juce::String(scene), "A2 RT geometry", true);
    if (!waitReady(p, 90)) { check(false, "A2 RT scene loads"); return 1; }
    std::vector<SourceCfg> configs(kModMaxSources);
    std::vector<ModulationRoute> routes;
    const auto instrument = profileAmounts ? verb::findBuiltinDirectivity("brass_trumpet_bell_model") : nullptr;
    if (profileAmounts && !instrument) return 1;
    for (int i = 0; i < kModMaxSources; ++i) {
        configs[(size_t)i].name = "S" + std::to_string(i + 1);
        configs[(size_t)i].format = 1;
        configs[(size_t)i].firstIn = 2 * i;
        configs[(size_t)i].stem = i % 4;
        auto height = g4test::makeRoute(i, ModDriver::HeightAboveFloor, 0, 3, ModTarget::None, 0, 1);
        height.hostOut = i % kMaxModHostOuts + 1;
        auto spatial = g4test::makeRoute(i, i % 2 ? ModDriver::AngleOffAxis : ModDriver::SourceToSourceDistance,
                                        0, i % 2 ? 180 : 15, ModTarget::SourceGain, 0, -3);
        if (i % 2 == 0) spatial.refObject = i + 1;
        spatial.midi.mode = ModMidiMode::CC;
        spatial.midi.number = i;
        if (directOcclusion) {
            for (auto* route : {&height, &spatial}) {
                route->driver = ModDriver::DirectOcclusion;
                route->refObject = -1;
                route->curve.inputMax = 100;
            }
        }
        if (profileAmounts) {
            auto& source = configs[(size_t)i];
            source.instrument = instrument->id;
            source.directivity = instrument;
            source.instrumentAmount = .35;
            height = g4test::makeRoute(0, ModDriver::X, 5.8, 6.2, ModTarget::DirectivityAmount, 0, -50);
            height.targetObject = i;
            height.hostOut = i % kMaxModHostOuts + 1;
            spatial = height;
            spatial.hostOut = 0;
            spatial.midi.mode = ModMidiMode::CC;
            spatial.midi.number = i;
        }
        routes.push_back(height);
        routes.push_back(spatial);
    }
    p.setSources(configs);
    if (!waitReady(p, 90)) { check(false, "A2 RT 32 stereo logical sources load"); return 1; }
    if (addressed || profileAmounts) {
        std::vector<verb::Portal> portals;
        for (int i = 1; i <= verb::kMaxPortals; ++i) {
            auto portal = a4test::echo(i, 65 + 7 * i);
            portal.pos.x = 1 + i;
            portals.push_back(portal);
        }
        check(p.editScenePortals(portals), "A4 RT publishes eight portals");
        for (int i = 0; addressed && i < kModMaxSources; ++i) {
            auto portal = a4test::level(ModTarget::PortalLevel, -1, i % 9);
            auto out = a4test::level(ModTarget::OutBusLevel, -1, i % 4 + 1);
            portal.object = out.object = i;
            portal.driver = out.driver = ModDriver::Z;
            portal.hostOut = i % kMaxModHostOuts + 1;
            out.midi.mode = ModMidiMode::CC;
            out.midi.number = i;
            routes[(size_t)i * 2] = portal;
            routes[(size_t)i * 2 + 1] = out;
        }
    }
    setP(p, "mode", 1);
    for (int i = 1; i <= kModMaxSources; ++i) {
        const auto pre = "s" + juce::String(i);
        setP(p, pre + "x", 6);
        setP(p, pre + "y", 5);
        setP(p, pre + "z", 1.5);
    }

    juce::AudioBuffer<float> audio(64, 512);
    juce::MidiBuffer midi;
    midi.ensureSize(16384);
    const auto allocations = stage2AudioAllocations;
    auto block = [&](int n) {
        audio.setSize(64, n, false, false, true);
        audio.clear();
        for (int ch = 0; ch < 64; ++ch) audio.setSample(ch, 0, 0.001f);
        midi.clear();
        stage2Process(p, audio, midi);
    };
    auto measure = [&](double rate, const char* stage) {
        constexpr int lengths[] = {128, 512, 193, 377};
        std::array<double, 100> times{};
        double total = 0;
        for (size_t i = 0; i < times.size(); ++i) {
            if (profileAmounts) setP(p, "s1x", 6 + 0.18 * std::sin(i * .17));
            const auto from = std::chrono::steady_clock::now();
            block(lengths[i % 4]);
            times[i] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
            total += times[i];
        }
        std::sort(times.begin(), times.end());
        std::printf("%s RT %s %.0f Hz %s mean %.4f ms p99 %.4f ms max %.4f ms\n",
                    profileAmounts ? "A6" : addressed ? "A4" : "A2", wide ? "wide" : "narrow",
                    rate, stage, total / times.size(), times[98], times.back());
    };

    for (double rate : {48000.0, 96000.0}) {
        check(p.setBusesLayout(layout(15)), "A2 RT enables all four stems");
        p.prepareToPlay(rate, 512);
        check(waitReady(p, 90), "A2 RT prepared at the test sample rate");
        p.setModulationRoutes({});
        measure(rate, "empty");
        const auto loadBefore = p.getLoadSerial();
        check(p.setModulationRoutes(routes), "RT publishes 64 routes");
        measure(rate, "active");
        if (addressed || profileAmounts) {
            VerbProcessor::ModLiveSample samples[kMaxModRoutes]{};
            int count = 0;
            check(p.webModTelemetry(samples, kMaxModRoutes, count) && count == kMaxModRoutes &&
                  std::all_of(std::begin(samples), std::end(samples), [](auto s) { return s.active && s.audioTargetAvailable; }),
                  "RT all 64 routes have available audio targets");
            check(loadBefore == p.getLoadSerial(), "RT applying overlays does not rebuild the Bundle");
        }
        if (directOcclusion) {
            VerbProcessor::ModLiveSample samples[kMaxModRoutes]{};
            int count = 0;
            check(p.webModTelemetry(samples, kMaxModRoutes, count) && count == kMaxModRoutes &&
                  std::all_of(std::begin(samples), std::end(samples), [](auto s) { return s.active && s.raw >= 0 && s.raw <= 100; }),
                  "A3 RT all 64 routes have valid snapshots");
        }
        check(p.setBusesLayout(layout(9)), "A2 RT changes to sparse live stem layout");
        for (int i = 0; i < 24; ++i) block(i % 2 ? 128 : 193);
        if (profileAmounts) measure(rate, "active after layout switch");
        auto disabled = routes;
        for (auto& route : disabled) route.enabled = false;
        p.setModulationRoutes(disabled);
        measure(rate, "disabled");
    }
    const auto allocated = stage2AudioAllocations - allocations;
    std::printf("A2 RT allocations: %lld\n", (long long)allocated);
    check(allocated == 0, "A2 processBlock has zero C++ allocations with MIDI, Mod Out and live layout changes");
    return fails ? 1 : 0;
}

static int testG4ModulationFast() {
    const int before = fails;
    using namespace verbp;
    std::printf("G4 fast: curve/LFO math, zero routes bit-identity, legacy compat & XML/KeepIO\n");

    // 1. Curve & LFO unit math and validation
    {
        ModCurve c;
        c.inputMin = 2.0; c.inputMax = 10.0;
        c.outputMin = -24.0; c.outputMax = 0.0;
        c.invert = false; c.clamp = true;
        c.nodeCount = 3;
        c.nodes[0] = {0.0, 0.0, false};
        c.nodes[1] = {0.5, 0.25, true};
        c.nodes[2] = {1.0, 1.0, false};
        check(std::abs(c.evaluate(0.0) - (-24.0)) < 1e-12, "G4 ModCurve clamps below inputMin");
        check(std::abs(c.evaluate(6.0) - (-18.0)) < 1e-12, "G4 ModCurve evaluates interior multi-node accurately");
        check(std::abs(c.evaluate(12.0) - 0.0) < 1e-12, "G4 ModCurve clamps above inputMax");

        c.invert = true;
        check(std::abs(c.evaluate(2.0) - 0.0) < 1e-12 && std::abs(c.evaluate(10.0) - (-24.0)) < 1e-12,
              "G4 ModCurve invert flips mapping endpoints");

        c.invert = false; c.clamp = false; c.nodeCount = 2;
        c.nodes[0] = {0.0, 0.0, false}; c.nodes[1] = {1.0, 1.0, false};
        check(std::abs(c.evaluate(14.0) - 12.0) < 1e-12, "G4 ModCurve unclamped extrapolates linearly above inputMax");

        c.nodes[1] = {0.5, 0.5, true};
        c.nodes[2] = {1.0, 1.0, false};
        c.nodeCount = 3;
        c.clamp = true;
        check(std::abs(c.evaluate(8.0) - (-6.0)) < 1e-12, "G4 ModCurve smoothstep midpoint stays symmetric");

        // Validation guards
        ModulationRoute r = g4test::makeRoute(0, ModDriver::DistanceToListener, 0, 10, ModTarget::SourceGain, -12, 0);
        check(validModRoute(r), "G4 validModRoute accepts nominal route");
        auto bad = r; bad.curve.nodeCount = 1; check(!validModRoute(bad), "G4 validModRoute rejects < 2 nodes");
        bad = r; bad.curve.nodeCount = 9; check(!validModRoute(bad), "G4 validModRoute rejects > 8 nodes");
        bad = r; bad.curve.nodes[1].x = 0.2; bad.curve.nodes[2].x = 0.1; bad.curve.nodeCount = 3; check(!validModRoute(bad), "G4 rejects decreasing node x");
        bad = r; bad.object = kModListenerObject; bad.targetObject = -1; bad.target = ModTarget::SourceGain;
        check(!validModRoute(bad), "G4 rejects listener self target for sourceGain");
        bad = r; bad.target = ModTarget::Mix; bad.targetObject = 0;
        check(!validModRoute(bad), "G4 rejects explicit source targetObject for global mix");
        bad = r; bad.attackMs = 2001.0; check(!validModRoute(bad), "G4 rejects attackMs > 2000");

        // PathLfo evaluation & wrap/clamp
        PathLfo lfo;
        lfo.enabled = true; lfo.rateHz = 2.0; lfo.depth = 0.25; lfo.phaseDeg = 0.0; lfo.seed = 42;
        lfo.shape = LfoShape::Sine;
        check(std::abs(lfo.evaluate(0.125) - 1.0) < 1e-12 && std::abs(lfo.evaluate(0.375) - (-1.0)) < 1e-12,
              "G4 PathLfo sine hits +1 and -1 at quarter periods");
        lfo.shape = LfoShape::Triangle;
        check(std::abs(lfo.evaluate(0.125) - 1.0) < 1e-12 && std::abs(lfo.evaluate(0.25)) < 1e-12,
              "G4 PathLfo triangle shape exact");
        lfo.shape = LfoShape::Saw;
        check(std::abs(lfo.evaluate(0.0) - (-1.0)) < 1e-12 && lfo.evaluate(0.49) > 0.9,
              "G4 PathLfo saw wave spans [-1, 1]");
        lfo.shape = LfoShape::Square;
        check(lfo.evaluate(0.1) == 1.0 && lfo.evaluate(0.3) == -1.0,
              "G4 PathLfo square flips at half period");
        lfo.shape = LfoShape::SmoothRandom;
        check(lfo.evaluate(0.33) == lfo.evaluate(0.33) && std::abs(lfo.evaluate(0.33)) <= 1.0,
              "G4 PathLfo smoothRandom is deterministic from time + seed and bounded [-1, 1]");

        lfo.shape = LfoShape::Sine;
        check(std::abs(lfo.applyToU(0.1, 0.375, false) - 0.0) < 1e-12, "G4 open path clamps u - depth to 0");
        const double wrapped = lfo.applyToU(0.1, 0.375, true); // 0.1 - 0.25 = -0.15 -> 0.85
        check(std::abs(wrapped - 0.85) < 1e-12, "G4 closed path wraps negative u into [0, 1)");

        MovementPath mp;
        check(!validPathLfo(PathLfo{true, LfoShape::Sine, 8.5, 0.2, 0.0, 1}), "G4 validPathLfo rejects rateHz > 8 Hz");
        mp.lfo.enabled = true; mp.lfo.depth = 0.2;
        check(!validPath(mp), "G4 validPath rejects non-default LFO when points.empty()");
        mp.points = {{1, 1, 1.5}, {4, 1, 1.5}};
        check(validPath(mp), "G4 validPath accepts LFO on >= 2-point path");
    }

    // 2. Zero routes XML omission, bit-exact audio vs no routes, and legacy compatibility
    {
        auto procA = std::make_unique<VerbProcessor>();
        auto& pA = *procA;
        pA.setTailSettings({8000, false});
        pA.setPlayConfigDetails(2, 2, 48000, 128);
        pA.prepareToPlay(48000, 128);
        check(waitReady(pA, 90), "G4 fast proc A ready");
        pA.loadSceneText(g4test::kBoxScene, "G4Fast", true);
        check(waitReady(pA, 90), "G4 fast room loads");

        const juce::String xmlClean = p4test::stateXml(pA);
        check(!xmlClean.contains("<Modulation") && !xmlClean.contains("<Lfo"),
              "G4 XML omits <Modulation> and <Lfo> when empty/default");

        setP(pA, "mode", 1); // Creative
        auto procB = std::make_unique<VerbProcessor>();
        auto& pB = *procB;
        pB.setTailSettings({8000, false});
        pB.setPlayConfigDetails(2, 2, 48000, 128);
        pB.prepareToPlay(48000, 128);
        waitReady(pB, 90);
        p4test::loadStateXml(pB, p4test::stateXml(pA));
        check(waitReady(pB, 90), "G4 fast proc B ready from clean XML");

        auto renderClean = [](VerbProcessor& vp) {
            vp.prepareToPlay(48000, 128);
            setP(vp, "soloDirect", 1);
            return g4test::captureImpulseCh0(vp, 8, 2);
        };
        const auto irA = renderClean(pA);
        const auto irB = renderClean(pB);
        check(irA.size() == irB.size() && std::memcmp(irA.data(), irB.data(), irA.size() * sizeof(float)) == 0,
              "G4 zero routes & default LFO processBlock is bit-identical across reload");

        // Legacy 0.2.x .verbroom fixture loads cleanly
        const auto legacyFile = repoFile("plugin/fixtures/stage2/legacy.verbroom");
        if (legacyFile.existsAsFile()) {
            juce::String err;
            check(pB.loadRoomPresetText(legacyFile.loadFileAsString(), err) && waitReady(pB, 90),
                  "G4 stage2/legacy.verbroom loads cleanly");
            check(pB.getModulationRoutes().empty(), "G4 legacy.verbroom has 0 modulation routes");
        }
    }

    // 3. State & Keep I/O round-trip
    {
        auto proc = std::make_unique<VerbProcessor>();
        auto& p = *proc;
        p.setTailSettings({8000, false});
        p.setPlayConfigDetails(4, 2, 48000, 128);
        p.prepareToPlay(48000, 128);
        check(waitReady(p, 90), "G4 state proc ready");
        p.loadSceneText(g4test::kBoxScene, "G4Persist", true);
        waitReady(p, 90);

        auto cfgs = p.getSources();
        cfgs.resize(2);
        cfgs[0].name = "LocalVoice"; cfgs[0].firstIn = 0;
        cfgs[1].name = "LocalKeys"; cfgs[1].firstIn = 1;
        p.setSources(cfgs);
        waitReady(p, 90);

        MovementPath mp;
        mp.points = {{2, 2, 1.5}, {6, 2, 1.5}};
        mp.closed = false;
        mp.lfo = {true, LfoShape::Triangle, 3.0, 0.25, 90.0, 77};
        check(p.setMovementPath(0, mp), "G4 LFO path set on source 0");

        auto r0 = g4test::makeRoute(0, ModDriver::DistanceToListener, 1.0, 8.0, ModTarget::SourceLowPass, 20000.0, 800.0, 20.0, 90.0);
        r0.curve.nodeCount = 3;
        r0.curve.nodes[0] = {0.0, 0.0, false};
        r0.curve.nodes[1] = {0.4, 0.7, true};
        r0.curve.nodes[2] = {1.0, 1.0, false};
        auto r1 = g4test::makeRoute(kModListenerObject, ModDriver::X, 0.0, 12.0, ModTarget::Mix, 0.0, -30.0, 5.0, 50.0);
        auto r2 = g4test::makeRoute(1, ModDriver::DistanceToPoint, 0.0, 5.0, ModTarget::SourceGain, -12.0, 3.0);
        r2.pointX = 4.0; r2.pointY = 5.0; r2.pointZ = 1.5;
        check(p.setModulationRoutes({r0, r1, r2}), "G4 setModulationRoutes accepted");

        const juce::String xmlSaved = p4test::stateXml(p);
        check(xmlSaved.contains("<Modulation") && xmlSaved.contains("<Lfo"), "G4 XML includes <Modulation> and <Lfo>");

        // Build preset containing global tail route and local source route
        p.setModulationRoutes({r0, g4test::makeRoute(kModListenerObject, ModDriver::X, 0.0, 12.0, ModTarget::TailLevel, -6.0, 0.0)});
        const juce::String presetXml = p.getRoomPresetText();

        // Reload saved state into fresh processor
        auto qProc = std::make_unique<VerbProcessor>();
        auto& q = *qProc;
        q.setTailSettings({8000, false});
        q.setPlayConfigDetails(4, 2, 48000, 128);
        q.prepareToPlay(48000, 128);
        waitReady(q, 90);
        check(p4test::loadStateXml(q, xmlSaved) && waitReady(q, 90), "G4 state XML with routes + LFO reloads");
        check(q.getMovementPath(0).lfo == mp.lfo, "G4 PathLfo round-trips identically through state XML");
        const auto qr = q.getModulationRoutes();
        check(qr.size() == 3 && qr[0] == r0 && qr[1] == r1 && qr[2] == r2,
              "G4 all ModulationRoutes (point, multi-node, smooth, global) round-trip identically");

        // Unknown child inside <Modulation> / <Path> ignored safely
        {
            auto parsed = juce::parseXML(xmlSaved);
            if (parsed) {
                if (auto* mt = parsed->getChildByName("Modulation")) {
                    auto* extra = new juce::XmlElement("FutureField");
                    extra->setAttribute("x", 1);
                    mt->addChildElement(extra);
                }
            }
            check(parsed && p4test::loadStateXml(q, parsed->toString()) && waitReady(q, 90) && q.getModulationRoutes().size() == 3,
                  "G4 unknown child element inside <Modulation> is ignored safely");
        }

        // Keep I/O test: q keeps its local r0/r2 source routes, drops its mix route, imports preset's tailLevel route
        q.setKeepRoutingEnabled(true);
        juce::String err;
        check(q.loadRoomPresetText(presetXml, err) && waitReady(q, 90), "G4 Keep I/O loads .verbroom preset cleanly");
        const auto keepR = q.getModulationRoutes();
        check(keepR.size() == 3 && keepR[0] == r0 && keepR[1] == r2 && keepR[2].target == ModTarget::TailLevel,
              "G4 Keep I/O retains local source routes and imports global preset route");
    }

    return fails == before ? 0 : 1;
}

static int testG4Modulation() {
    const int before = fails;
    using namespace verbp;
    if (testG4ModulationFast() != 0) {}

    std::printf("G4 full: audio spectrum (LPF/HPF/Shelves), dB curves, 11 drivers, zero-alloc, clicks, LFO+PlayHead+Bake, perf\n");

    // 4. Audio DSP verification: LPF spectrum vs curve at 3 distances, Gain <= 0.1 dB, additive + clamp, HPF/Shelves/Early/Tail/Mix
    {
        auto proc = std::make_unique<VerbProcessor>();
        auto& p = *proc;
        p.setTailSettings({8000, false});
        p.setPlayConfigDetails(4, 2, 48000, 128);
        p.prepareToPlay(48000, 128);
        check(waitReady(p, 90), "G4 DSP proc ready");
        p.loadSceneText(g4test::kBoxScene, "G4DSP", true);
        check(waitReady(p, 90), "G4 DSP scene ready");

        setP(p, "mode", 1); // Creative
        setP(p, "spatialDry", 1);
        setP(p, "soloDirect", 1);
        setP(p, "lx", 2.0); setP(p, "ly", 5.0); setP(p, "lz", 1.5);
        g4test::primeCreativeAndSettle(p, 16);

        // 4A. distanceToListener -> sourceLowPass across 3 distances
        // Capture 16 blocks (2048 samples = 42.67 ms > 9m / 343.2m/s = 26.2ms direct delay) after 48 warmup blocks (128ms)
        auto lpfRoute = g4test::makeRoute(0, ModDriver::DistanceToListener, 1.0, 9.0, ModTarget::SourceLowPass, 12000.0, 1000.0, 0.0, 0.0);
        for (double dist : {1.0, 5.0, 9.0}) {
            const double expectedFc = 12000.0 + ((dist - 1.0) / 8.0) * (1000.0 - 12000.0); // 12000, 6500, 1000 Hz
            p.setModulationRoutes({});
            setP(p, "s1x", 2.0 + dist); setP(p, "s1y", 5.0); setP(p, "s1z", 1.5);
            g4test::drainTail(p, 48);
            const auto irBase = g4test::captureImpulseCh0(p, 16, 0);

            p.setModulationRoutes({lpfRoute});
            g4test::drainTail(p, 48);
            const auto irLpf = g4test::captureImpulseCh0(p, 16, 0);

            const double lowBase = g4test::goertzelMag(irBase, 48000.0, 200.0);
            const double lowLpf = g4test::goertzelMag(irLpf, 48000.0, 200.0);
            const double lfErrDb = 20.0 * std::log10((lowLpf + 1e-12) / (lowBase + 1e-12));

            const double testFreq = 5000.0;
            const double hfBase = g4test::goertzelMag(irBase, 48000.0, testFreq);
            const double hfLpf = g4test::goertzelMag(irLpf, 48000.0, testFreq);
            const double measDb = 20.0 * std::log10((hfLpf + 1e-12) / (hfBase + 1e-12));
            const double wantDb = g4test::rbjLpfMagDb(testFreq, expectedFc, 48000.0);
            std::printf("  [G4 LPF d=%.1fm fc=%.0fHz] LF=%.3fdB, 5kHz meas=%.2fdB vs rbj=%.2fdB\n",
                        dist, expectedFc, lfErrDb, measDb, wantDb);
            check(std::abs(lfErrDb) < 0.25 && std::abs(measDb - wantDb) < 0.4,
                  "G4 LPF transfer at 200Hz and 5kHz matches 2nd-order Butterworth/RBJ curve");
        }

        // 4B. sourceGain curve accuracy <= 0.1 dB + additive clamping + Physical mode bit-exact
        {
            setP(p, "s1x", 3.5); setP(p, "s1y", 5.0); setP(p, "s1z", 1.5);
            setP(p, "s1g", 0.0);
            p.setModulationRoutes({});
            g4test::drainTail(p, 48);
            const auto irFlat = g4test::captureImpulseCh0(p, 8, 0);
            const double basePk = g4test::peakAbs(irFlat);

            // Distance = 1.5m: route maps [0, 3] -> [0, -24] dB => -12.0 dB
            auto gRoute = g4test::makeRoute(0, ModDriver::DistanceToListener, 0.0, 3.0, ModTarget::SourceGain, 0.0, -24.0);
            p.setModulationRoutes({gRoute});
            g4test::drainTail(p, 48);
            const double measDb = 20.0 * std::log10((g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0)) + 1e-12) / (basePk + 1e-12));
            std::printf("  [G4 Gain -12dB curve] measured=%.4f dB\n", measDb);
            check(std::abs(measDb - (-12.0)) <= 0.1, "G4 sourceGain route matches curve within 0.1 dB");

            // Two additive gain routes: -12 dB + -6 dB = -18 dB
            auto gRoute2 = g4test::makeRoute(0, ModDriver::Z, 0.0, 3.0, ModTarget::SourceGain, 0.0, -12.0); // z=1.5 -> -6 dB
            p.setModulationRoutes({gRoute, gRoute2});
            g4test::drainTail(p, 48);
            const double addDb = 20.0 * std::log10((g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0)) + 1e-12) / (basePk + 1e-12));
            std::printf("  [G4 Additive Gain -12+-6] measured=%.4f dB\n", addDb);
            check(std::abs(addDb - (-18.0)) <= 0.1, "G4 multiple sourceGain routes sum in dB accurately");

            // Additive LPF in octaves: two routes each targeting 10000 Hz (-1 oct from 20k) -> sum = -2 oct = 5000 Hz
            auto lpfOct = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::SourceLowPass, 10000.0, 10000.0);
            p.setModulationRoutes({lpfOct, lpfOct});
            g4test::drainTail(p, 48);
            const auto irAddLpf = g4test::captureImpulseCh0(p, 8, 0);
            const double db5k = 20.0 * std::log10((g4test::goertzelMag(irAddLpf, 48000.0, 5000.0) + 1e-12) / (g4test::goertzelMag(irFlat, 48000.0, 5000.0) + 1e-12));
            std::printf("  [G4 Additive LPF 10k+10k oct->5k] 5kHz=%.2f dB (expect -3.01 dB)\n", db5k);
            check(std::abs(db5k - (-3.01)) < 0.5, "G4 two LPF routes combine additively in log2 octaves");

            // Physical mode must be bit-identical (memcmp == 0) to zero routes even with routes & LFO present!
            auto mkPhys = [&](bool withRoutes, bool withPath, bool withLfo) {
                auto pp = std::make_unique<VerbProcessor>();
                pp->setTailSettings({8000, false});
                pp->setPlayConfigDetails(2, 2, 48000, 128);
                pp->prepareToPlay(48000, 128);
                waitReady(*pp, 90);
                pp->loadSceneText(g4test::kBoxScene, "G4PhysBit", true);
                waitReady(*pp, 90);
                setP(*pp, "mode", 0);
                setP(*pp, "soloDirect", 1);
                if (withPath) {
                    MovementPath lp; lp.points = {{3.5, 5.0, 1.5}, {6.0, 5.0, 1.5}};
                    if (withLfo) lp.lfo = {true, LfoShape::Sine, 4.0, 0.5, 0.0, 1};
                    pp->setMovementPath(0, lp);
                }
                if (withRoutes) pp->setModulationRoutes({gRoute, lpfRoute});
                pp->prepareToPlay(48000, 128);
                return g4test::captureImpulseCh0(*pp, 6, 0);
            };
            const auto physCleanA = mkPhys(false, false, false);
            const auto physRoutesOnly = mkPhys(true, false, false);
            const auto physPathNoLfo = mkPhys(false, true, false);
            const auto physWithRoutes = mkPhys(true, true, true);
            check(std::memcmp(physCleanA.data(), physRoutesOnly.data(), physCleanA.size() * sizeof(float)) == 0
                  && std::memcmp(physPathNoLfo.data(), physWithRoutes.data(), physPathNoLfo.size() * sizeof(float)) == 0,
                  "G4 Physical mode with routes + LFO renders bit-identically (memcmp==0) to no routes");
            setP(p, "mode", 1); // back to Creative
        }

        // 4C. HPF, LowShelf, HighShelf & Sum/Free-points stereo source
        {
            setP(p, "mode", 1);
            setP(p, "soloDirect", 1);
            setP(p, "s1x", 3.5); setP(p, "s1y", 5.0); setP(p, "s1z", 1.5);
            p.setModulationRoutes({});
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 48);
            const auto irBase = g4test::captureImpulseCh0(p, 12, 0);

            auto hpf = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::SourceHighPass, 2000.0, 2000.0);
            p.setModulationRoutes({hpf});
            g4test::drainTail(p, 48);
            const auto irHpf = g4test::captureImpulseCh0(p, 12, 0);
            const double hpf500 = 20.0 * std::log10((g4test::goertzelMag(irHpf, 48000.0, 500.0) + 1e-12) / (g4test::goertzelMag(irBase, 48000.0, 500.0) + 1e-12));
            const double hpf8k = 20.0 * std::log10((g4test::goertzelMag(irHpf, 48000.0, 8000.0) + 1e-12) / (g4test::goertzelMag(irBase, 48000.0, 8000.0) + 1e-12));
            check(hpf500 < -20.0 && std::abs(hpf8k) < 0.3, "G4 sourceHighPass @ 2kHz cuts 500Hz deeply and passes 8kHz");

            auto ls = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::SourceLowShelf, -9.0, -9.0);
            p.setModulationRoutes({ls});
            g4test::drainTail(p, 48);
            const auto irLs = g4test::captureImpulseCh0(p, 12, 0);
            const double ls60 = 20.0 * std::log10((g4test::goertzelMag(irLs, 48000.0, 60.0) + 1e-12) / (g4test::goertzelMag(irBase, 48000.0, 60.0) + 1e-12));
            const double ls8k = 20.0 * std::log10((g4test::goertzelMag(irLs, 48000.0, 8000.0) + 1e-12) / (g4test::goertzelMag(irBase, 48000.0, 8000.0) + 1e-12));
            check(std::abs(ls60 - (-9.0)) < 0.8 && std::abs(ls8k) < 0.3, "G4 sourceLowShelf -9dB lowers 60Hz cleanly without affecting 8kHz");

            auto hs = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::SourceHighShelf, -9.0, -9.0);
            p.setModulationRoutes({hs});
            g4test::drainTail(p, 48);
            const auto irHs = g4test::captureImpulseCh0(p, 12, 0);
            const double hs100 = 20.0 * std::log10((g4test::goertzelMag(irHs, 48000.0, 100.0) + 1e-12) / (g4test::goertzelMag(irBase, 48000.0, 100.0) + 1e-12));
            const double hs12k = 20.0 * std::log10((g4test::goertzelMag(irHs, 48000.0, 12000.0) + 1e-12) / (g4test::goertzelMag(irBase, 48000.0, 12000.0) + 1e-12));
            check(std::abs(hs100) < 0.3 && std::abs(hs12k - (-9.0)) < 1.0, "G4 sourceHighShelf -9dB lowers 12kHz cleanly without affecting 100Hz");

            // Global Early / Tail / Mix targets (drain tail fully between impulses!)
            setP(p, "soloDirect", 0); setP(p, "soloEarly", 1); setP(p, "early", 0.0);
            p.setModulationRoutes({});
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 120);
            const double earlyBaseRms = g4test::rmsEnergy(g4test::captureImpulseCh0(p, 32, 0));
            p.setModulationRoutes({g4test::makeRoute(kModListenerObject, ModDriver::X, 0, 10, ModTarget::EarlyLevel, -12.0, -12.0)});
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 120);
            const double earlyModRms = g4test::rmsEnergy(g4test::captureImpulseCh0(p, 32, 0));
            const double earlyDiffDb = 20.0 * std::log10((earlyModRms + 1e-12) / (earlyBaseRms + 1e-12));
            std::printf("  [G4 EarlyLevel -12dB] measured=%.2f dB\n", earlyDiffDb);
            check(std::abs(earlyDiffDb - (-12.0)) < 0.6, "G4 earlyLevel live modulation scales early reflections");

            setP(p, "soloEarly", 0); setP(p, "soloTail", 1); setP(p, "tail", 0.0);
            p.setModulationRoutes({});
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 420);
            const double tailBaseRms = g4test::rmsEnergy(g4test::captureImpulseCh0(p, 64, 0));
            p.setModulationRoutes({g4test::makeRoute(kModListenerObject, ModDriver::X, 0, 10, ModTarget::TailLevel, -12.0, -12.0)});
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 420);
            const double tailModRms = g4test::rmsEnergy(g4test::captureImpulseCh0(p, 64, 0));
            const double tailDiffDb = 20.0 * std::log10((tailModRms + 1e-12) / (tailBaseRms + 1e-12));
            std::printf("  [G4 TailLevel -12dB] measured=%.2f dB\n", tailDiffDb);
            check(std::abs(tailDiffDb - (-12.0)) < 1.0, "G4 tailLevel live modulation scales late tail");

            const auto originalOutput = p.getOutputCfg();
            auto legacyOutput = originalOutput;
            legacyOutput.dryFoldDown = false;
            p.setOutputCfg(legacyOutput);
            setP(p, "soloTail", 0); setP(p, "spatialDry", 0); setP(p, "mix", 100.0);
            p.setModulationRoutes({});
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 420);
            const float dry0 = g4test::captureImpulseCh0(p, 1, 0)[0];
            p.setModulationRoutes({g4test::makeRoute(kModListenerObject, ModDriver::X, 0, 10, ModTarget::Mix, -100.0, -100.0)});
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 16);
            const float dryMod = g4test::captureImpulseCh0(p, 1, 0)[0];
            check(std::abs(dry0) < 1e-4f && std::abs(dryMod - 1.0f) < 0.02f, "G4 mix modulation -100% passes pure unspatialized dry");
            p.setOutputCfg(originalOutput);
            setP(p, "spatialDry", 1); setP(p, "soloDirect", 1);

            // Stereo source Sum and Free-points
            auto cfgs = p.getSources();
            cfgs[0].format = 1; // Stereo
            cfgs[0].sum = true;
            p.setSources(cfgs); waitReady(p, 90);
            p.setModulationRoutes({g4test::makeRoute(0, ModDriver::X, 0, 10, ModTarget::SourceGain, -12.0, -12.0)});
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 32);
            const double pkSum = g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0));
            cfgs[0].sum = false; cfgs[0].freePoints = true;
            cfgs[0].ox = {0.5f, -0.5f}; cfgs[0].oy = {0.f, 0.f}; cfgs[0].oz = {0.f, 0.f};
            p.setSources(cfgs); waitReady(p, 90);
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 32);
            const double pkFree = g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0));
            check(pkSum > 1e-4 && pkFree > 1e-4, "G4 modulation operates cleanly on both Sum and Free-points stereo sources");
            cfgs[0].format = 0; cfgs[0].sum = false; cfgs[0].freePoints = false;
            p.setSources(cfgs); waitReady(p, 90);
        }

        // 4D. Remaining Phase 1 drivers (distanceToPoint, azimuthToListener, elevation, y, speed, radialSpeed, pathPosition, distanceToNearestWall)
        {
            setP(p, "mode", 1);
            setP(p, "soloDirect", 1);
            setP(p, "lx", 4.0); setP(p, "ly", 5.0); setP(p, "lz", 1.5); setP(p, "laz", 0.0);
            setP(p, "s1x", 6.0); setP(p, "s1y", 5.0); setP(p, "s1z", 1.5); setP(p, "s1g", 0.0);
            p.setModulationRoutes({});
            g4test::drainTail(p, 64);
            const double basePk = g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0));

            auto checkGainRoute = [&](verbp::ModulationRoute r, double expectDb, const char* msg) {
                p.setModulationRoutes({r});
                g4test::drainTail(p, 48);
                const double db = 20.0 * std::log10((g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0)) + 1e-12) / (basePk + 1e-12));
                check(std::abs(db - expectDb) <= 0.2, msg);
            };

            auto rPt = g4test::makeRoute(0, ModDriver::DistanceToPoint, 0.0, 4.0, ModTarget::SourceGain, 0.0, -24.0);
            rPt.pointX = 6.0; rPt.pointY = 3.0; rPt.pointZ = 1.5; // dist = 2.0m -> -12 dB
            checkGainRoute(rPt, -12.0, "G4 driver distanceToPoint exact");

            // s1 is at (6, 5) relative to listener (4, 5, laz=0) -> azimuthToListener = 0 deg
            checkGainRoute(g4test::makeRoute(0, ModDriver::AzimuthToListener, -90.0, 90.0, ModTarget::SourceGain, -24.0, 0.0), -12.0,
                           "G4 driver azimuthToListener 0 deg in front of listener");
            setP(p, "laz", 90.0); // listener faces +Y -> source at +X is -90 deg (right) -> -24 dB relative to laz=90 baseline
            p.setModulationRoutes({});
            g4test::drainTail(p, 48);
            const double az90Base = g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0));
            p.setModulationRoutes({g4test::makeRoute(0, ModDriver::AzimuthToListener, -90.0, 90.0, ModTarget::SourceGain, -24.0, 0.0)});
            g4test::drainTail(p, 48);
            const double az90Db = 20.0 * std::log10((g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0)) + 1e-12) / (az90Base + 1e-12));
            check(std::abs(az90Db - (-24.0)) <= 0.2, "G4 driver azimuthToListener responds to listener yaw rotation");
            setP(p, "laz", 0.0);

            setP(p, "s1z", 3.5); // dz=2, dxy=2 -> elev = +45 deg
            p.setModulationRoutes({});
            g4test::drainTail(p, 48);
            const double elevBase = g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0));
            p.setModulationRoutes({g4test::makeRoute(0, ModDriver::Elevation, 0.0, 90.0, ModTarget::SourceGain, 0.0, -24.0)});
            g4test::drainTail(p, 48);
            const double elevDb = 20.0 * std::log10((g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0)) + 1e-12) / (elevBase + 1e-12));
            check(std::abs(elevDb - (-12.0)) <= 0.2, "G4 driver elevation 45 deg exact");
            setP(p, "s1z", 1.5);
            g4test::drainTail(p, 48);

            checkGainRoute(g4test::makeRoute(0, ModDriver::Y, 0.0, 10.0, ModTarget::SourceGain, 0.0, -24.0), -12.0,
                           "G4 driver y coordinate exact");

            // distanceToNearestWall: room y=0..10, x=0..12. Move to (6, 1) -> dist = 1.0m
            setP(p, "s1x", 6.0); setP(p, "s1y", 1.0);
            p.setModulationRoutes({});
            g4test::drainTail(p, 48);
            const double wallBase = g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0));
            p.setModulationRoutes({g4test::makeRoute(0, ModDriver::DistanceToNearestWall, 0.0, 4.0, ModTarget::SourceGain, 0.0, -24.0)});
            g4test::drainTail(p, 48);
            const double wallDb = 20.0 * std::log10((g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0)) + 1e-12) / (wallBase + 1e-12));
            check(std::abs(wallDb - (-6.0)) <= 0.2, "G4 driver distanceToNearestWall 1.0m exact");

            // pathPosition
            MovementPath mp; mp.points = {{5.0, 5.0, 1.5}, {9.0, 5.0, 1.5}};
            p.setMovementPath(0, mp);
            setP(p, "s1path", 0.5);
            p.setModulationRoutes({});
            g4test::drainTail(p, 48);
            const double pathBase = g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0));
            p.setModulationRoutes({g4test::makeRoute(0, ModDriver::PathPosition, 0.0, 1.0, ModTarget::SourceGain, 0.0, -24.0)});
            g4test::drainTail(p, 48);
            const double pathDb = 20.0 * std::log10((g4test::peakAbs(g4test::captureImpulseCh0(p, 8, 0)) + 1e-12) / (pathBase + 1e-12));
            check(std::abs(pathDb - (-12.0)) <= 0.2, "G4 driver pathPosition u=0.5 exact");
            p.setMovementPath(0, {});

            // speed & radialSpeed while moving source away (+x) from (5,5) vs approaching from (8,5)
            // Note: direct sound arrives after ~14 ms (~5 blocks), so send continuous unit tone on sample 0 of each block or keep impulse ringing while measuring block energy!
            setP(p, "lx", 2.0); setP(p, "ly", 5.0);
            setP(p, "s1x", 5.0); setP(p, "s1y", 5.0);
            auto rSpd = g4test::makeRoute(0, ModDriver::Speed, 0.0, 40.0, ModTarget::SourceGain, -24.0, 0.0);
            p.setModulationRoutes({rSpd});
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 32);
            juce::AudioBuffer<float> buf(4, 128); juce::MidiBuffer midi;
            float pkStill = 0.f;
            for (int b = 0; b < 12; ++b) {
                buf.clear();
                for (int i = 0; i < 128; ++i) buf.setSample(0, i, 0.5f * (float)std::sin(2.0 * verb::kPi * 500.0 * (b * 128 + i) / 48000.0));
                stage2Process(p, buf, midi);
                if (b >= 8) pkStill = std::max(pkStill, buf.getMagnitude(0, 0, 128));
            }
            float pkMoving = 0.f;
            for (int step = 1; step <= 20; ++step) {
                setP(p, "s1x", 5.0 + 0.1 * step); // ~37.5 m/s
                buf.clear();
                for (int i = 0; i < 128; ++i) buf.setSample(0, i, 0.5f * (float)std::sin(2.0 * verb::kPi * 500.0 * (step * 128 + i) / 48000.0));
                stage2Process(p, buf, midi);
                if (step >= 12) pkMoving = std::max(pkMoving, buf.getMagnitude(0, 0, 128));
            }
            check(pkMoving > pkStill * 1.5f, "G4 driver speed boosts gain while source moves vs stationary");

            setP(p, "s1x", 5.0);
            auto rRad = g4test::makeRoute(0, ModDriver::RadialSpeed, -40.0, 40.0, ModTarget::SourceGain, -24.0, 0.0);
            p.setModulationRoutes({rRad});
            p.prepareToPlay(48000, 128);
            g4test::drainTail(p, 32);
            float pkRecede = 0.f;
            for (int step = 1; step <= 20; ++step) {
                setP(p, "s1x", 5.0 + 0.1 * step); // receding (+radialSpeed -> ~0 dB)
                buf.clear();
                for (int i = 0; i < 128; ++i) buf.setSample(0, i, 0.5f * (float)std::sin(2.0 * verb::kPi * 500.0 * (step * 128 + i) / 48000.0));
                stage2Process(p, buf, midi);
                if (step >= 14) pkRecede = std::max(pkRecede, buf.getMagnitude(0, 0, 128));
            }
            setP(p, "s1x", 8.0); p.prepareToPlay(48000, 128); g4test::drainTail(p, 32);
            float pkApproach = 0.f;
            for (int step = 1; step <= 20; ++step) {
                setP(p, "s1x", 8.0 - 0.1 * step); // approaching (-radialSpeed -> ~-24 dB)
                buf.clear();
                for (int i = 0; i < 128; ++i) buf.setSample(0, i, 0.5f * (float)std::sin(2.0 * verb::kPi * 500.0 * (step * 128 + i) / 48000.0));
                stage2Process(p, buf, midi);
                if (step >= 14) pkApproach = std::max(pkApproach, buf.getMagnitude(0, 0, 128));
            }
            check(pkRecede > pkApproach * 2.0f, "G4 driver radialSpeed distinguishes receding vs approaching");
        }
    }

    // 5. Determinism (two offline renders bit-identical), zero audio-thread allocations, click-free fast motion & Physical<->Creative transitions
    {
        auto renderRun = [](bool measureAllocsAndClicks) {
            auto proc = std::make_unique<VerbProcessor>();
            auto& p = *proc;
            p.setTailSettings({8000, false});
            p.setPlayConfigDetails(2, 2, 48000, 128);
            p.prepareToPlay(48000, 128);
            waitReady(p, 90);
            p.loadSceneText(g4test::kBoxScene, "G4Det", true);
            waitReady(p, 90);
            setP(p, "mode", 1);
            setP(p, "soloDirect", 1);

            MovementPath mp;
            mp.points = {{3.0, 3.0, 1.5}, {9.0, 7.0, 1.5}};
            mp.lfo = {true, LfoShape::SmoothRandom, 5.0, 0.35, 30.0, 19};
            p.setMovementPath(0, mp);
            auto r1 = g4test::makeRoute(0, ModDriver::DistanceToListener, 1.0, 10.0, ModTarget::SourceLowPass, 18000.0, 800.0, 15.0, 60.0);
            auto r2 = g4test::makeRoute(0, ModDriver::PathPosition, 0.0, 1.0, ModTarget::SourceGain, 0.0, -12.0, 10.0, 40.0);
            p.setModulationRoutes({r1, r2});
            p.prepareToPlay(48000, 128);

            juce::AudioBuffer<float> buf(2, 128);
            juce::MidiBuffer midi;
            std::vector<float> all;
            all.reserve(60 * 128);
            if (measureAllocsAndClicks) stage2AudioAllocations = 0;
            size_t sampleIdx = 0;
            float maxDelta = 0.f, prevOut = 0.f;
            for (int b = 0; b < 60; ++b) {
                if (measureAllocsAndClicks && b == 20) setP(p, "s1path", 0.9); // rapid driver jump
                if (measureAllocsAndClicks && b == 35) setP(p, "mode", 0);     // Creative -> Physical live switch
                if (measureAllocsAndClicks && b == 50) setP(p, "mode", 1);     // Physical -> Creative live switch
                buf.clear();
                for (int i = 0; i < 128; ++i) {
                    const float s = 0.25f * (float)std::sin(2.0 * verb::kPi * 440.0 * (double)sampleIdx++ / 48000.0);
                    buf.setSample(0, i, s);
                }
                stage2Process(p, buf, midi);
                for (int i = 0; i < 128; ++i) {
                    const float y = buf.getSample(0, i);
                    if (b > 2) maxDelta = std::max(maxDelta, std::abs(y - prevOut));
                    prevOut = y;
                    all.push_back(y);
                }
            }
            if (measureAllocsAndClicks) {
                std::printf("  [G4 Audio Safety] allocations=%zu maxSampleDelta=%.4f\n", stage2AudioAllocations, maxDelta);
                check(stage2AudioAllocations == 0, "G4 active routes + filters + LFO allocate 0 C++ bytes in processBlock");
                check(maxDelta < 0.25f, "G4 rapid driver jump & Physical<->Creative switches stay clickless");
            }
            return all;
        };
        const auto run1 = renderRun(false);
        const auto run2 = renderRun(false);
        check(run1.size() == run2.size() && std::memcmp(run1.data(), run2.data(), run1.size() * sizeof(float)) == 0,
              "G4 two offline renders with routes + LFO + smoothRandom are bit-identical");
        (void)renderRun(true);
    }

    // 6. Path LFO M2 + AudioPlayHead + Bake compatibility
    {
        auto proc = std::make_unique<VerbProcessor>();
        auto& p = *proc;
        p.setTailSettings({8000, false});
        p.setPlayConfigDetails(2, 2, 48000, 128);
        p.prepareToPlay(48000, 128);
        waitReady(p, 90);
        p.loadSceneText(p4test::kScene, "G4BakeLfo", true);
        waitReady(p, 90);

        MovementPath mp;
        mp.points = {{1.0, 2.0, 1.5}, {3.0, 6.0, 1.5}};
        mp.orient = true; // AlongPath
        p.setMovementPath(0, mp);
        check(p.startPathBake(0) && p4test::waitBaked(p, 90), "G4 baseline path bakes cleanly");
        auto eng = E9bAccess::engine(p);
        const uint64_t bakedHash = eng->bakeStats().hash;

        // Add LFO -> MUST NOT invalidate Bake!
        mp.lfo = {true, LfoShape::Sine, 4.0, 0.3, 0.0, 1};
        check(p.setMovementPath(0, mp), "G4 add LFO to baked path");
        p4test::pump(p, 4);
        const auto stAfter = eng->bakeStats();
        check(stAfter.state == verb::Engine::BakeState::Baked && stAfter.hash == bakedHash,
              "G4 enabling Path LFO keeps baked table valid (!Outdated, identical hash)");

        // Run active LFO with the already-baked table -> lookups increment cleanly with 0 discontinuities
        setP(p, "mode", 1); // Creative
        setP(p, "s1path", 0.5);
        g4test::primeCreativeAndSettle(p, 16);
        const auto lookupsBefore = eng->bakeStats().lookups;
        g4test::PlayHeadMock phBake; phBake.playing = true;
        p.setPlayHead(&phBake);
        juce::AudioBuffer<float> buf(2, 128); juce::MidiBuffer midi;
        for (int b = 0; b < 24; ++b) {
            phBake.samples = b * 128;
            buf.clear(); stage2Process(p, buf, midi);
        }
        p.setPlayHead(nullptr);
        const auto stRun = eng->bakeStats();
        std::printf("  [G4 LFO+Bake] lookups %llu -> %llu, disc=%d, state=%d\n",
                    (unsigned long long)lookupsBefore, (unsigned long long)stRun.lookups, stRun.discontinuities, (int)stRun.state);
        check(stRun.state == verb::Engine::BakeState::Baked && stRun.lookups > lookupsBefore,
              "G4 Bake table applies continuously during Path LFO oscillation without invalidation");

        // PlayHead test with AzKeys: paused stays at phase 0 (uBase = 0.5 -> AzKey readout), running sweeps at 4 Hz
        mp.orient = false;
        mp.azKeys = {{0.0, -90.0, AzimuthEasing::Linear}, {100.0, 90.0, AzimuthEasing::Linear}};
        mp.lfo = {true, LfoShape::Sine, 4.0, 0.25, 0.0, 1};
        p.setMovementPath(0, mp);
        setP(p, "mode", 1);
        setP(p, "s1path", 0.5);
        g4test::primeCreativeAndSettle(p, 16);

        g4test::PlayHeadMock ph;
        p.setPlayHead(&ph);
        ph.playing = false; ph.samples = 9600;
        buf.clear(); stage2Process(p, buf, midi);
        const float azStopped = p.liveAzimuth(0); // u = 0.5 -> az = 0.0

        // Seek to peak of 4 Hz sine (quarter period = 0.0625 s = 3000 samples): u = 0.5 + 0.25 = 0.75 -> az = +45 deg
        ph.playing = true; ph.samples = 3000;
        buf.clear(); stage2Process(p, buf, midi);
        const float azPeak = p.liveAzimuth(0);

        // Seek to trough of 4 Hz sine (3/4 period = 0.1875 s = 9000 samples): u = 0.5 - 0.25 = 0.25 -> az = -45 deg
        ph.samples = 9000;
        buf.clear(); stage2Process(p, buf, midi);
        const float azTrough = p.liveAzimuth(0);
        p.setPlayHead(nullptr);

        std::printf("  [G4 LFO PlayHead] stopped=%.2f peak=%.2f trough=%.2f (expect 0 / +45 / -45)\n",
                    azStopped, azPeak, azTrough);
        check(std::abs(azStopped) < 0.5f && std::abs(azPeak - 45.0f) < 1.0f && std::abs(azTrough - (-45.0f)) < 1.0f,
              "G4 PathLfo stands at phase 0 when stopped and tracks exact frequency & depth from PlayHead");
    }

    // 7. Performance benchmark: 32 sources x 4 routes (with filters) vs 0 routes
    {
        auto benchProc = std::make_unique<VerbProcessor>();
        auto& p = *benchProc;
        p.setTailSettings({8000, false});
        p.setPlayConfigDetails(32, 2, 48000, 512);
        p.prepareToPlay(48000, 512);
        waitReady(p, 90);
        p.loadSceneText(g4test::kBoxScene, "G4Bench", true);
        waitReady(p, 90);
        std::vector<SourceCfg> srcs(32);
        for (int i = 0; i < 32; ++i) {
            srcs[(size_t)i].name = "S" + std::to_string(i + 1);
            srcs[(size_t)i].firstIn = i;
            srcs[(size_t)i].format = 0;
        }
        p.setSources(srcs);
        check(waitReady(p, 90), "G4 32-source benchmark instance ready");
        setP(p, "mode", 1);
        g4test::primeCreativeAndSettle(p, 8);

        auto measureAvgMs = [&](int blocks) {
            juce::AudioBuffer<float> buf(32, 512);
            juce::MidiBuffer midi;
            for (int w = 0; w < 4; ++w) { buf.clear(); stage2Process(p, buf, midi); }
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < blocks; ++b) {
                buf.clear();
                for (int c = 0; c < 32; ++c) buf.setSample(c, 0, 0.1f);
                stage2Process(p, buf, midi);
            }
            const double totalMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            return totalMs / (double)blocks;
        };

        const double msNoRoutes = measureAvgMs(32);
        std::vector<ModulationRoute> routes64;
        // 64 routes across first 16 sources x 4 routes each (LPF + HPF + LowShelf + Gain) -> exercises max cap + filters on 16 sources (or 32 sources * 2)
        // Wait: brief says "32 sources x 4 routes + filters vs without": note route cap is 64 total, so test 64 active routes across 32 sources (e.g. LPF + Gain across 32 sources) AND verify within cap!
        // Let's also benchmark direct ModulationProcessor 32 sources * 4 routes (128 internal test vs 64 cap) or 64 routes across 32 sources (LPF+HShelf alternating across all 32 sources):
        for (int i = 0; i < 32; ++i) {
            routes64.push_back(g4test::makeRoute(i, ModDriver::DistanceToListener, 0, 12, ModTarget::SourceLowPass, 20000, 1200));
            routes64.push_back(g4test::makeRoute(i, ModDriver::DistanceToNearestWall, 0, 10, ModTarget::SourceGain, 0, -12));
        }
        p.setModulationRoutes(routes64);
        const double msWith64Routes = measureAvgMs(32);

        // Direct DSP cost of 32 sources x 64 active routes + 4 active biquads on all 32 sources (4 segments of 128 @ 48 kHz)
        double dsp32x4Ms = 0.0;
        {
            ModulationProcessor mp;
            mp.reset();
            ModRouteSet mrs;
            mrs.generation = 1;
            mrs.count = 64;
            for (int i = 0; i < 32; ++i) {
                mrs.routes[(size_t)(2 * i)] = g4test::makeRoute(i, ModDriver::DistanceToListener, 0, 12, ModTarget::SourceLowPass, 20000, 1200);
                mrs.routes[(size_t)(2 * i + 1)] = g4test::makeRoute(i, ModDriver::DistanceToNearestWall, 0, 10, ModTarget::SourceGain, 0, -12);
            }
            double poses[kModMaxSources + 1][4] = {};
            for (int s = 0; s < 32; ++s) { poses[s][0] = 3.5 + 0.1 * s; poses[s][1] = 4.0; poses[s][2] = 1.5; }
            poses[kModListenerObject][0] = 2.0; poses[kModListenerObject][1] = 5.0; poses[kModListenerObject][2] = 1.5;
            double uArr[kModMaxSources + 1] = {};
            bool jumped[kModMaxSources + 1] = {};
            WallSnapshot ws;
            ws.count = 4;
            ws.segs[0] = {0, 0, 12, 0, 0.0, 4.0};
            ws.segs[1] = {12, 0, 12, 10, 0.0, 4.0};
            ws.segs[2] = {12, 10, 0, 10, 0.0, 4.0};
            ws.segs[3] = {0, 10, 0, 0, 0.0, 4.0};
            std::vector<std::array<float, 128>> ptBufs(32);
            for (auto& pt : ptBufs) pt.fill(0.05f);
            std::array<SourceModState, kModMaxSources> sm{};
            for (int s = 0; s < 32; ++s) {
                sm[(size_t)s].hasLpf = true; sm[(size_t)s].lpfHz = 2500.0;
                sm[(size_t)s].hasHpf = true; sm[(size_t)s].hpfHz = 120.0;
                sm[(size_t)s].hasLowShelf = true; sm[(size_t)s].lowShelfDb = -4.0;
                sm[(size_t)s].hasHighShelf = true; sm[(size_t)s].highShelfDb = 3.0;
            }
            GlobalModState gm{};
            for (int w = 0; w < 4; ++w)
                for (int seg = 0; seg < 4; ++seg) {
                    std::array<SourceModState, kModMaxSources> tmp{};
                    mp.evaluateSegment(mrs, 32, poses, uArr, jumped, ws, true, 1.0, 128, 48000.0, tmp, gm);
                    for (int s = 0; s < 32; ++s) mp.processPointFilters(s, ptBufs[(size_t)s].data(), 128, 48000.0, sm[(size_t)s], true, false);
                }
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < 64; ++b) {
                for (int seg = 0; seg < 4; ++seg) {
                    std::array<SourceModState, kModMaxSources> tmp{};
                    mp.evaluateSegment(mrs, 32, poses, uArr, jumped, ws, true, 1.0, 128, 48000.0, tmp, gm);
                    for (int s = 0; s < 32; ++s) mp.processPointFilters(s, ptBufs[(size_t)s].data(), 128, 48000.0, sm[(size_t)s], true, false);
                }
            }
            dsp32x4Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 64.0;
        }
        std::printf("  [G4 PERF 512@48kHz budget=10.67ms] 32src 0-routes=%.3f ms/blk; 64-routes+LPF/Gain=%.3f ms/blk (delta=%.3f ms/blk); ModDSP(32src*4biquads)=%.3f ms/blk\n",
                    msNoRoutes, msWith64Routes, msWith64Routes - msNoRoutes, dsp32x4Ms);
        check(msWith64Routes < 10.67 && dsp32x4Ms < 1.0, "G4 32-source 64-route+filter benchmark fits within 512-sample @ 48kHz real-time budget");
    }

    // 8. G5 lock-free live driver/target telemetry (ModulationProcessor + VerbProcessor)
    {
        ModulationProcessor mp;
        mp.reset();
        ModRouteSet mrs;
        mrs.generation = 1;
        mrs.count = 3;
        mrs.routes[0] = g4test::makeRoute(0, ModDriver::DistanceToListener, 0.0, 10.0, ModTarget::SourceLowPass, 20000.0, 2000.0, 0.0, 0.0);
        mrs.routes[1] = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::SourceGain, 0.0, -10.0, 0.0, 0.0);
        mrs.routes[2] = g4test::makeRoute(0, ModDriver::DistanceToPoint, 0.0, 10.0, ModTarget::Mix, 0.0, 50.0, 0.0, 0.0);
        mrs.routes[2].enabled = false;

        double poses[kModMaxSources + 1][4] = {};
        poses[0][0] = 7.0; poses[0][1] = 5.0; poses[0][2] = 1.5; // x=7, dist to listener (2,5,1.5) = 5.0
        poses[kModListenerObject][0] = 2.0; poses[kModListenerObject][1] = 5.0; poses[kModListenerObject][2] = 1.5;
        double uArr[kModMaxSources + 1] = {};
        bool jumped[kModMaxSources + 1] = {};
        WallSnapshot ws;
        std::array<SourceModState, kModMaxSources> sm{};
        GlobalModState gm{};
        float rawOut[kMaxModRoutes] = {};
        float valOut[kMaxModRoutes] = {};
        uint8_t actOut[kMaxModRoutes] = {};

        mp.evaluateSegment(mrs, 1, poses, uArr, jumped, ws, true, 1.0, 128, 48000.0, sm, gm, rawOut, valOut, actOut);
        check(actOut[0] == 1 && std::abs(rawOut[0] - 5.0f) < 1e-3f, "G5 evaluateSegment exports active raw driver");
        check(std::abs(valOut[0] - (float)sm[0].lpfHz) < 1.0f && valOut[0] > 10500.f && valOut[0] < 11500.f,
              "G5 evaluateSegment exports LPF target in Hz matching SourceModState::lpfHz");
        check(actOut[1] == 1 && std::abs(rawOut[1] - 7.0f) < 1e-3f && std::abs(valOut[1] + 7.0f) < 1e-3f,
              "G5 evaluateSegment exports SourceGain target delta in dB");
        check(actOut[2] == 0, "G5 disabled route reports inactive telemetry");

        auto telProc = std::make_unique<VerbProcessor>();
        auto& p = *telProc;
        p.setTailSettings({8000, false});
        p.setPlayConfigDetails(2, 2, 48000, 128);
        p.prepareToPlay(48000, 128);
        waitReady(p, 90);
        p.loadSceneText(g4test::kBoxScene, "G5Tel", true);
        waitReady(p, 90);

        check(p.webConfiguredModRouteCount() == 0, "G5 processor telemetry route count starts at 0");
        auto rt = g4test::makeRoute(0, ModDriver::DistanceToListener, 0.0, 10.0, ModTarget::SourceGain, 0.0, -20.0, 0.0, 0.0);
        p.setModulationRoutes({rt});
        check(p.webConfiguredModRouteCount() == 1, "G5 processor telemetry reflects configured route count");

        setP(p, "mode", 1); // Creative
        g4test::primeCreativeAndSettle(p, 8);
        VerbProcessor::ModLiveSample samples[kMaxModRoutes]{};
        int cnt = 0;
        const bool fresh = p.webModTelemetry(samples, kMaxModRoutes, cnt);
        check(fresh && cnt == 1 && samples[0].active, "G5 VerbProcessor::webModTelemetry active after Creative processBlock");
        check(std::abs(samples[0].raw - 1.5f) < 0.1f && std::abs(samples[0].value + 3.0f) < 0.2f,
              "G5 VerbProcessor::webModTelemetry reports exact raw (1.5m) & gain (-3dB)");

        setP(p, "mode", 0); // Back to Physical; pump until creative fade finishes -> fast path
        juce::AudioBuffer<float> buf(2, 128);
        juce::MidiBuffer midi;
        for (int b = 0; b < 32; ++b) { buf.clear(); stage2Process(p, buf, midi); }
        const bool freshPhys = p.webModTelemetry(samples, kMaxModRoutes, cnt);
        check(!freshPhys && !samples[0].active, "G5 Physical mode returns inactive telemetry without blocking fast path");
    }

    return fails == before ? 0 : 1;
}

static int testG8ModulationHostOutputs() {
    using namespace verbp;
    const int before = fails;

    // 1. Parameter indices, read-only metadata, APVTS/state isolation, host echo immunity
    {
        VerbProcessor p;
        p.setTailSettings({4000, false});
        p.setPlayConfigDetails(2, 2, 48000, 128);
        p.prepareToPlay(48000, 128);
        check(waitReady(p, 90), "G8 processor ready");

        const auto& params = p.getParameters();
        check(params.size() == verbp::kProcessorParamCount, "G8 total processor parameter count is 283 + 16 + 4 = 303");
        check(p.apvts.getParameter("s1x") && p.apvts.getParameter("s1x")->getParameterIndex() == 0
              && p.apvts.getParameter("makeup") && p.apvts.getParameter("makeup")->getParameterIndex() == verbp::kParamIndexMakeup
              && p.apvts.getParameter("s1path") && p.apvts.getParameter("s1path")->getParameterIndex() == verbp::kParamIndexFirstPath
              && p.apvts.getParameter("lpath") && p.apvts.getParameter("lpath")->getParameterIndex() == verbp::kParamIndexLastPath,
              "G8 keeps first 283 APVTS parameter indices completely unchanged");

        bool idsAndFlagsOk = true;
        for (int s = 0; s < kMaxModHostOuts; ++s) {
            auto* prm = p.modOutParameter(s);
            const auto expectedId = VerbProcessor::modOutParamId(s);
            const auto expectedName = "Mod Out " + juce::String(s + 1);
            if (!prm
                || prm->getParameterIndex() != verbp::kModOutParamFirstIndex + s
                || p.getParameterID(verbp::kModOutParamFirstIndex + s) != expectedId
                || prm->getName(128) != expectedName
                || !prm->isAutomatable()
                || prm->getCategory() != juce::AudioProcessorParameter::genericParameter
                || std::abs(prm->getDefaultValue() - 0.5f) > 1e-6f
                || std::abs(prm->getValue() - 0.5f) > 1e-6f
                || p.apvts.getParameter(expectedId) != nullptr) {
                idsAndFlagsOk = false;
                break;
            }
        }
        check(idsAndFlagsOk, "G9 Mod Out 1..16 appended at 283..298, genericParameter, isAutomatable()==true, neutral 0.5, excluded from APVTS");

        struct HostEchoListener final : juce::AudioProcessorParameter::Listener {
            int changes = 0;
            float last = -1.f;
            void parameterValueChanged(int, float v) override { ++changes; last = v; }
            void parameterGestureChanged(int, bool) override {}
        } listener;
        auto* mo0 = p.modOutParameter(0);
        mo0->addListener(&listener);
        mo0->setValue(0.123f);
        mo0->setValue(0.987f);
        check(std::abs(mo0->getValue() - 0.5f) < 1e-6f && listener.changes == 0,
              "G8 Mod Out ignores host/echo setValue without triggering feedback notifications");
        mo0->removeListener(&listener);

        juce::MemoryBlock mb;
        p.getStateInformation(mb);
        const auto xml = juce::AudioProcessor::getXmlFromBinary(mb.getData(), (int)mb.getSize());
        bool stateClean = (xml != nullptr);
        if (xml) {
            for (int s = 0; s < kMaxModHostOuts; ++s) {
                if (xml->getChildByAttribute("id", VerbProcessor::modOutParamId(s)) != nullptr) {
                    stateClean = false;
                    break;
                }
            }
        }
        const auto preset = p.getRoomPresetText();
        check(stateClean && !preset.contains("\"mo1\"") && !preset.contains("\"mo16\""),
              "G8 Mod Out parameters never enter project state or .verbroom preset XML");
    }

    // 2. Accuracy (0-smoothing < 1e-6 & smoothed exponential tracking), clamping [0, 1], ModTarget::None audio bit-identity
    {
        auto procA = std::make_unique<VerbProcessor>();
        auto procB = std::make_unique<VerbProcessor>();
        for (VerbProcessor* pr : {procA.get(), procB.get()}) {
            pr->setTailSettings({4000, false});
            pr->setPlayConfigDetails(2, 2, 48000, 128);
            pr->prepareToPlay(48000, 128);
            waitReady(*pr, 90);
            pr->loadSceneText(g4test::kBoxScene, "G8BitId", true);
            waitReady(*pr, 90);
            setP(*pr, "mode", 1);
            setP(*pr, "soloDirect", 1);
        }

        // Non-monotonic V-shaped curve + clamp=false (extrapolates beyond [0,1]) with ModTarget::None -> Host Out 1
        auto r = g4test::makeRoute(0, ModDriver::X, 2.0, 10.0, ModTarget::None, 0.0, 1.0, 0.0, 0.0);
        r.hostOut = 1;
        r.curve.clamp = false;
        r.curve.nodeCount = 3;
        r.curve.nodes[0] = {0.0, 0.8, false};
        r.curve.nodes[1] = {0.5, 0.1, false};
        r.curve.nodes[2] = {1.0, 0.9, false};
        check(procB->setModulationRoutes({r}), "G8 accepts ModTarget::None route with hostOut=1");

        // Exact core curve precision (< 1e-6) directly on ModulationProcessor::evaluateSegment
        {
            ModulationProcessor exactMp;
            exactMp.reset();
            ModRouteSet mrs;
            mrs.generation = 1;
            mrs.count = 1;
            mrs.routes[0] = r;
            double poses[kModMaxSources + 1][4] = {};
            double uArr[kModMaxSources + 1] = {};
            bool jumped[kModMaxSources + 1] = {};
            WallSnapshot ws;
            std::array<SourceModState, kModMaxSources> sm{};
            GlobalModState gm{};
            double hostOutSlots[kMaxModHostOuts]{};
            double exactErr = 0.0;
            for (double x : {2.0, 4.0, 6.0, 8.0, 10.0, 14.0, 0.5}) {
                poses[0][0] = x;
                exactMp.evaluateSegment(mrs, 1, poses, uArr, jumped, ws, true, 1.0, 128, 48000.0, sm, gm, nullptr, nullptr, nullptr, hostOutSlots);
                const double expN = std::clamp(r.curve.evaluateNormalized(x), 0.0, 1.0);
                exactErr = std::max(exactErr, std::abs(expN - hostOutSlots[0]));
            }
            std::printf("  [G8 Core Math Err] max=%.12f\n", exactErr);
            check(exactErr < 1e-6, "G8 unsmoothed core hostOut matches clamped curve.evaluateNormalized(driver) within 1e-6");
        }

        std::vector<float> audioA, audioB;
        juce::AudioBuffer<float> bufA(2, 128), bufB(2, 128);
        juce::MidiBuffer midi;
        double maxCurveErr = 0.0;
        const double testXs[] = {2.0, 4.0, 6.0, 8.0, 10.0, 14.0, 0.5};
        for (int k = 0; k < 7; ++k) {
            const double x = testXs[k];
            setP(*procA, "s1x", x);
            setP(*procB, "s1x", x);
            bufA.clear(); bufB.clear();
            if (k == 0) { bufA.setSample(0, 0, 0.7f); bufB.setSample(0, 0, 0.7f); }
            for (int i = 0; i < 128 && k > 0; ++i) {
                const float s = 0.2f * (float)std::sin(2.0 * verb::kPi * 330.0 * (k * 128 + i) / 48000.0);
                bufA.setSample(0, i, s);
                bufB.setSample(0, i, s);
            }
            stage2Process(*procA, bufA, midi);
            stage2Process(*procB, bufB, midi);
            for (int i = 0; i < 128; ++i) {
                audioA.push_back(bufA.getSample(0, i));
                audioB.push_back(bufB.getSample(0, i));
            }
            const double expected = std::clamp(r.curve.evaluateNormalized(x), 0.0, 1.0);
            const double got = (double)procB->modOutParameter(0)->getValue();
            maxCurveErr = std::max(maxCurveErr, std::abs(expected - got));
        }
        std::printf("  [G8 Accuracy & BitId] maxCurveErr=%.8f, memcmpAB=%d\n",
                    maxCurveErr, std::memcmp(audioA.data(), audioB.data(), audioA.size() * sizeof(float)));
        check(maxCurveErr <= 1.5e-4, "G8 processor hostOut matches clamped curve.evaluateNormalized within epsilon tolerance (1.5e-4)");
        check(std::memcmp(audioA.data(), audioB.data(), audioA.size() * sizeof(float)) == 0,
              "G8 ModTarget::None leaves Verb audio 100% bit-identical in Creative mode during movement");

        // Verify smoothed envelope matches exponential normalized tracking (first settle low with fast release)
        r.attackMs = 40.0;
        r.releaseMs = 15.0;
        r.curve.clamp = true;
        r.curve.nodeCount = 2;
        r.curve.nodes[0] = {0.0, 0.0, false};
        r.curve.nodes[1] = {1.0, 1.0, false};
        procB->setModulationRoutes({r});
        setP(*procB, "s1x", 2.0); // curve = 0.0 (15ms release settles completely over 80 blocks = 213ms)
        for (int b = 0; b < 80; ++b) { bufB.clear(); stage2Process(*procB, bufB, midi); }
        const float settledLow = procB->modOutParameter(0)->getValue();
        setP(*procB, "s1x", 10.0); // step to 1.0 with 40ms attack
        const double dtBlk = 128.0 / 48000.0;
        double sim = (double)settledLow;
        const double alphaAtt = 1.0 - std::exp(-dtBlk / 0.040);
        double maxSmoothErr = 0.0;
        for (int b = 0; b < 16; ++b) {
            bufB.clear();
            stage2Process(*procB, bufB, midi);
            sim += (1.0 - sim) * alphaAtt;
            maxSmoothErr = std::max(maxSmoothErr, std::abs((double)procB->modOutParameter(0)->getValue() - sim));
        }
        check(settledLow < 0.01f && maxSmoothErr < 0.01, "G8 smoothed hostOut follows exponential normalized attack/release trajectory");
    }

    // 3. Creative-only neutral 0.5f in Physical, smooth clickless transition, epsilon gating & 0 audio-thread allocations
    {
        auto proc = std::make_unique<VerbProcessor>();
        auto& p = *proc;
        p.setTailSettings({4000, false});
        p.setPlayConfigDetails(2, 2, 48000, 128);
        p.prepareToPlay(48000, 128);
        waitReady(p, 90);
        p.loadSceneText(g4test::kBoxScene, "G8Rules", true);
        waitReady(p, 90);

        struct CountListener final : juce::AudioProcessorParameter::Listener {
            int count = 0;
            float lastVal = -1.f;
            void parameterValueChanged(int, float v) override {
                ++count;
                lastVal = v;
            }
            void parameterGestureChanged(int, bool) override {}
        } lst;
        p.modOutParameter(0)->addListener(&lst);

        auto r = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::SourceGain, 0.0, -18.0, 0.0, 0.0);
        r.hostOut = 1;
        p.setModulationRoutes({r});
        setP(p, "mode", 1); // Creative
        setP(p, "s1x", 9.5); // 0.95
        juce::AudioBuffer<float> buf(2, 128); juce::MidiBuffer midi;
        for (int b = 0; b < 12; ++b) { buf.clear(); stage2Process(p, buf, midi); }
        check(std::abs(p.modOutParameter(0)->getValue() - 0.95f) < 1e-4f, "G8 simultaneous SourceGain + hostOut delivers 0.95 in Creative");

        // Static scene -> 0 notifications across 30 blocks; sub-epsilon (<1e-4) step -> 0 notifications
        lst.count = 0;
        for (int b = 0; b < 30; ++b) { buf.clear(); stage2Process(p, buf, midi); }
        check(lst.count == 0, "G8 static position triggers 0 host notifications");

        setP(p, "s1x", 9.5 + 0.0005); // +5e-5 normalized (< 1e-4 epsilon)
        buf.clear(); stage2Process(p, buf, midi);
        check(lst.count == 0, "G8 sub-epsilon (<1e-4) movement triggers 0 host notifications");

        // Large step (> 1e-4) -> exactly 1 block-rate notification
        setP(p, "s1x", 8.5); // 0.85
        buf.clear(); stage2Process(p, buf, midi);
        check(lst.count == 1 && std::abs(lst.lastVal - 0.85f) < 1e-4f, "G8 >epsilon change triggers exactly 1 block-rate host update");

        // Host write-back / automation ignored while modulation output is active (0 feedback notifications)
        lst.count = 0;
        p.modOutParameter(0)->setValue(0.11f);
        p.modOutParameter(0)->setValue(0.99f);
        check(std::abs(p.modOutParameter(0)->getValue() - 0.85f) < 1e-4f && lst.count == 0,
              "G9 active Mod Out ignores host write-back setValue with 0 feedback notifications");

        // 0 audio-thread allocations across 16 active slots with motion
        std::vector<ModulationRoute> sixteen;
        for (int s = 0; s < kMaxModHostOuts; ++s) {
            auto rs = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::None, 0.0, 1.0, 0.0, 0.0);
            rs.hostOut = s + 1;
            sixteen.push_back(rs);
        }
        p.setModulationRoutes(sixteen);
        buf.clear(); stage2Process(p, buf, midi);
        stage2AudioAllocations = 0;
        for (int b = 0; b < 64; ++b) {
            setP(p, "s1x", 1.0 + 8.0 * (b / 63.0));
            buf.clear();
            stage2Process(p, buf, midi);
        }
        check(stage2AudioAllocations == 0, "G8 16 active hostOut routes during motion perform 0 audio-thread allocations");

        // Creative -> Physical smooth ramp back to 0.5 neutral (20ms fade settles <1e-6 in ~280ms = ~105 blocks)
        p.setModulationRoutes({r});
        setP(p, "s1x", 9.5);
        for (int b = 0; b < 16; ++b) { buf.clear(); stage2Process(p, buf, midi); }
        lst.count = 0;
        setP(p, "mode", 0); // Physical
        float maxHostJump = 0.f;
        float prevV = p.modOutParameter(0)->getValue();
        for (int b = 0; b < 128; ++b) {
            buf.clear();
            stage2Process(p, buf, midi);
            const float curV = p.modOutParameter(0)->getValue();
            maxHostJump = std::max(maxHostJump, std::abs(curV - prevV));
            prevV = curV;
        }
        check(maxHostJump < 0.15f && std::abs(p.modOutParameter(0)->getValue() - 0.5f) < 1e-6f,
              "G8 Creative->Physical ramps Mod Out smoothly to exact 0.5 neutral without jumps");
        lst.count = 0;
        for (int b = 0; b < 16; ++b) { buf.clear(); stage2Process(p, buf, midi); }
        check(lst.count == 0, "G8 settled Physical mode emits 0 host notifications");

        // Duplicate hostOut rule: last enabled route wins (let creativeBlend reach 1.0 over 120 blocks = 320ms)
        setP(p, "mode", 1);
        setP(p, "s1x", 2.0);
        auto dupA = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::None, 0.0, 1.0, 0.0, 0.0);
        dupA.hostOut = 1;
        auto dupB = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::None, 0.0, 1.0, 0.0, 0.0);
        dupB.hostOut = 1;
        dupB.curve.invert = true; // 1 - 0.2 = 0.8
        p.setModulationRoutes({dupA, dupB});
        for (int b = 0; b < 120; ++b) { buf.clear(); stage2Process(p, buf, midi); }
        check(std::abs(p.modOutParameter(0)->getValue() - 0.8f) < 1e-4f, "G8 duplicate hostOut rule: last enabled route wins (0.8)");
        dupB.enabled = false;
        p.setModulationRoutes({dupA, dupB});
        for (int b = 0; b < 8; ++b) { buf.clear(); stage2Process(p, buf, midi); }
        check(std::abs(p.modOutParameter(0)->getValue() - 0.2f) < 1e-4f, "G8 duplicate hostOut rule: disabling last falls back to earlier enabled route (0.2)");

        p.modOutParameter(0)->removeListener(&lst);
    }

    // 4. XML / State / .verbroom Keep I/O / old state compat
    {
        auto proc = std::make_unique<VerbProcessor>();
        auto& p = *proc;
        p.setTailSettings({4000, false});
        p.setPlayConfigDetails(2, 2, 48000, 128);
        p.prepareToPlay(48000, 128);
        waitReady(p, 90);
        p.loadSceneText(g4test::kBoxScene, "G8State", true);
        waitReady(p, 90);

        // Route without hostOut omits hostOut attribute from XML
        auto rPlain = g4test::makeRoute(0, ModDriver::DistanceToListener, 1.0, 10.0, ModTarget::SourceGain, 0.0, -12.0, 15.0, 80.0);
        p.setModulationRoutes({rPlain});
        juce::MemoryBlock plainState;
        p.getStateInformation(plainState);
        const auto plainXml = juce::AudioProcessor::getXmlFromBinary(plainState.getData(), (int)plainState.getSize());
        const auto* plainModEl = plainXml ? plainXml->getChildByName("Modulation") : nullptr;
        const auto* plainRtEl = plainModEl ? plainModEl->getChildByName("Route") : nullptr;
        check(plainRtEl != nullptr && !plainRtEl->hasAttribute("hostOut"), "G8 XML omits hostOut attribute when hostOut == 0");

        // Routes with None + hostOut round-trip through state and .verbroom
        auto rSrc = g4test::makeRoute(0, ModDriver::DistanceToListener, 1.0, 10.0, ModTarget::SourceGain, 0.0, -12.0, 15.0, 80.0);
        rSrc.hostOut = 3;
        auto rNone = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::None, 0.0, 1.0, 5.0, 20.0);
        rNone.hostOut = 5;
        auto rRoom = g4test::makeRoute(kListener, ModDriver::X, 0.0, 10.0, ModTarget::Mix, 0.0, -25.0, 15.0, 80.0);
        rRoom.hostOut = 7;

        p.setModulationRoutes({rSrc, rNone, rRoom});
        juce::MemoryBlock g8State;
        p.getStateInformation(g8State);
        const auto g8Preset = p.getRoomPresetText();

        p.setModulationRoutes({});
        p.setStateInformation(g8State.getData(), (int)g8State.getSize());
        waitReady(p, 90);
        check(p.getModulationRoutes() == std::vector<ModulationRoute>({rSrc, rNone, rRoom}),
              "G8 project state round-trip preserves target=none and hostOut slots");

        // Build preset containing room-global earlyLevel(hostOut=9) + sourceLowPass(hostOut=11) + none(hostOut=12)
        auto rPresetGlobal = g4test::makeRoute(kListener, ModDriver::Z, 0.0, 4.0, ModTarget::EarlyLevel, 0.0, -6.0, 15.0, 80.0);
        rPresetGlobal.hostOut = 9;
        auto rPresetSrc = g4test::makeRoute(0, ModDriver::X, 0.0, 10.0, ModTarget::SourceLowPass, 20000.0, 1500.0, 15.0, 80.0);
        rPresetSrc.hostOut = 11;
        auto rPresetNone = g4test::makeRoute(0, ModDriver::Y, 0.0, 10.0, ModTarget::None, 0.0, 1.0, 15.0, 80.0);
        rPresetNone.hostOut = 12;
        p.setModulationRoutes({rPresetGlobal, rPresetSrc, rPresetNone});
        const auto mergePreset = p.getRoomPresetText();

        // Reload local routes with Keep I/O ON -> load mergePreset
        p.setModulationRoutes({rSrc, rNone, rRoom});
        p.setKeepRoutingEnabled(true);
        juce::String err;
        check(p.loadRoomPresetText(mergePreset, err) && waitReady(p, 90), "G8 Keep I/O .verbroom reload succeeds");
        check(p.getModulationRoutes() == std::vector<ModulationRoute>({rSrc, rNone, rPresetGlobal}),
              "G8 Keep I/O preserves local source* + local none routes (with hostOut) and imports preset room-global route (with hostOut)");

        // Loading preset with Keep I/O OFF loads all preset routes including none + hostOut
        p.setKeepRoutingEnabled(false);
        check(p.loadRoomPresetText(mergePreset, err) && waitReady(p, 90), "G8 full .verbroom load without Keep I/O succeeds");
        check(p.getModulationRoutes() == std::vector<ModulationRoute>({rPresetGlobal, rPresetSrc, rPresetNone}),
              "G8 full .verbroom load without Keep I/O restores preset routes including target=none + hostOut");

        // Old state without Modulation / hostOut cleanly resets Mod Out to 0.5
        p.setStateInformation(plainState.getData(), (int)plainState.getSize());
        waitReady(p, 90);
        check(p.getModulationRoutes().size() == 1 && p.getModulationRoutes()[0].hostOut == 0
              && std::abs(p.modOutParameter(0)->getValue() - 0.5f) < 1e-6f,
              "G8 old state without hostOut loads cleanly with neutral Mod Out 0.5");
    }

    return fails == before ? 0 : 1;
}
