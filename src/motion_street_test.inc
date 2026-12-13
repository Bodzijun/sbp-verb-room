constexpr std::array<int, 7> streetFormats{0, 7, 1, 7, 7, 3, 0};
constexpr std::array<int, 7> streetChannels{1, 2, 2, 2, 2, 4, 1};
constexpr std::array<int, 7> streetFirstInput{0, 2, 4, 6, 8, 10, 14};
constexpr std::array<double, 7> streetSpread{.5, .5, .5, 2.245, 2.666, 3.64, .5};
constexpr const char* streetScenePath = "scenes/r070_d8_street.txt";

struct Street {
    Scene scene;
    std::vector<int> group;
    int car = -1;
};

Street loadStreet() {
    std::ifstream input(streetScenePath);
    if (!input) throw std::runtime_error("Street test scene missing");
    Street street;
    street.scene = parseScene(input, "Street Motion");
    const auto sources = street.scene.sources;
    std::vector<verbp::SourceCfg> routing(streetFormats.size());
    for (size_t i = 0; i < routing.size(); ++i) {
        routing[i].format = streetFormats[i];
        routing[i].channels = streetChannels[i];
        routing[i].firstIn = streetFirstInput[i];
        routing[i].spread = streetSpread[i];
    }
    street.scene.sources.clear();
    for (const auto& p : verbp::buildPoints(routing)) {
        auto source = sources.at((size_t)p.source);
        const double az = (source.azimuthDeg + p.angleDeg) * kPi / 180.;
        source.pos = source.pos + Vec3{p.radius * std::cos(az), p.radius * std::sin(az), 0.};
        if (p.source == 6) street.car = (int)street.scene.sources.size();
        street.group.push_back(p.source);
        street.scene.sources.push_back(std::move(source));
    }
    const auto position = street.scene.listenerPos;
    const double yaw = street.scene.listenerYaw;
    street.scene.receivers = makeReceiverArray(Layout::StereoORTF, position, .1, 2);
    for (auto& receiver : street.scene.receivers) {
        const auto delta = receiver.pos - position;
        const double angle = yaw * kPi / 180.;
        receiver.pos = position + Vec3{std::cos(angle) * delta.x - std::sin(angle) * delta.y,
                                       std::sin(angle) * delta.x + std::cos(angle) * delta.y, delta.z};
        receiver.azimuthDeg += yaw;
    }
    return street;
}

EngineConfig streetConfig(bool motion, int frames, int rays = 48000) {
    auto cfg = config(true, rays);
    cfg.motionTail = motion;
    cfg.adaptiveTail = true;
    cfg.tailThread = true;
    cfg.rebuildWorkers = 4;
    cfg.motionCallbackFrames = frames;
    cfg.maxEarlyDelaySec = .4;
    return cfg;
}

double streetImpulse(Engine& engine, const Street& street, int frames, int group, int mask) {
    Audio audio(engine, frames);
    engine.setSoloMask(mask);
    const auto blocks = [&](double seconds) { return (int)std::ceil(seconds * street.scene.sr / 512.) * (512 / frames); };
    audio.tick(engine, blocks(2.));
    for (size_t i = 0; i < street.group.size(); ++i)
        if (street.group[i] == group) audio.in[i][0] = 1.f;
    double energy = 0.;
    const int count = blocks(mask == 4 ? std::max(2.4, engine.tailSeconds() + .2) : .42);
    for (int b = 0; b < count; ++b) {
        audio.tick(engine);
        for (const auto& row : audio.out)
            for (float sample : row) energy += (double)sample * sample;
        for (auto& channel : audio.in) channel[0] = 0.f;
    }
    return energy;
}

void streetNegative(const Street& street) {
    for (int i = 0; i < 3; ++i) {
        auto scene = street.scene;
        scene.length = .25;
        scene.sources.resize(1);
        const char* reason;
        if (i == 0) {
            scene.ceilZones.clear();
            reason = "motion-door-missing-room-roof";
        } else if (i == 1) {
            scene.walls[0].editor.group = "Studio_Door";
            reason = "motion-door-topology-single-anchor";
        } else {
            scene.walls[0].z1 = 1.;
            reason = "motion-door-unsealed-room";
        }
        Engine motion(scene, streetConfig(true, 256, 8000));
        drainMotion(motion);
        const auto status = motion.stateTailStatus();
        std::printf("street-negative,%s,%s,%d\n", reason, status.reasonCode, status.motionAnchorCount);
        check(status.phase == StateTailPhase::Unavailable && std::strcmp(status.reasonCode, reason) == 0 &&
              status.motionAnchorCount == 1, reason);
    }
}

bool streetDoorSweep(Engine& motion, Engine& physics, const Street& street, int frames, int mask) {
    Audio live(motion, frames), fixed(physics, frames);
    motion.setSoloMask(mask);
    physics.setSoloMask(mask);
    motion.setSceneState(0.);
    physics.setSceneState(0.);
    const int warm = 2 * rate / frames;
    live.tick(motion, warm);
    fixed.tick(physics, warm);
    uint32_t noise = 72169u;
    constexpr int bins = 6;
    const int blocks = 3 * rate / frames;
    std::array<std::array<double, bins>, 2> energy{};
    for (int b = 0; b < blocks; ++b) {
        const double x = (double)b / (blocks - 1);
        motion.setSceneState(x);
        physics.setSceneState(x);
        for (int n = 0; n < frames; ++n) {
            noise = noise * 1664525u + 1013904223u;
            live.in[(size_t)street.car][(size_t)n] = fixed.in[(size_t)street.car][(size_t)n] =
                .16f * ((noise >> 8) / 16777216.f - .5f);
        }
        live.tick(motion);
        fixed.tick(physics);
        const size_t bin = (size_t)(b * bins / blocks);
        for (size_t ch = 0; ch < live.out.size(); ++ch)
            for (int n = 0; n < frames; ++n) {
                const double a = live.out[ch][(size_t)n], f = fixed.out[ch][(size_t)n];
                energy[0][bin] += a * a;
                energy[1][bin] += f * f;
            }
    }
    bool close = true;
    for (size_t b = 0; b < bins; ++b) {
        const double delta = db(std::max(1.e-30, energy[0][b]) / std::max(1.e-30, energy[1][b]));
        std::printf("street-door-sweep,%d,%zu,%s,%.6f,%.6f,%+.6f\n",
                    frames, b, mask == 4 ? "Tail" : "Direct+Early", db(energy[0][b]), db(energy[1][b]), delta);
        close &= std::abs(delta) <= (mask == 4 ? 4. : 2.);
    }
    return close;
}

void streetMotion() {
    const auto street = loadStreet();
    const auto layout = findMotionAnchors(street.scene, street.scene.listenerPos);
    check(layout && layout->exterior && layout->zonedRoof && layout->poseCount == 4, "Roof zone identifies the closed room beside the street");
    if (!layout) return;
    streetNegative(street);
    const auto p = street.scene.sources.at((size_t)street.car).pos;
    const std::array<Vec3, 4> stops{p, Vec3{10.723, 7., p.z}, Vec3{10.723, -14., p.z}, Vec3{10.723, -34., p.z}};
    const std::array<const char*, 4> stopNames{"authored", "near", "south", "far"};
    constexpr std::array<int, 3> groups{0, 3, 6};
    constexpr std::array<const char*, 3> names{"Voice", "AMbience_outside", "car"};
    const auto selected = std::getenv("VERB_D8_FRAMES");
    bool prepared = true, timely = true, close = true, sweep = true;
    for (int frames : {128, 256, 512}) {
        if (selected && frames != std::atoi(selected)) continue;
        Engine motion(street.scene, streetConfig(true, frames));
        drainMotion(motion);
        const auto status = motion.stateTailStatus();
        std::printf("street-ready,%d,%s,%d,%.5f,%.5f\n", frames, status.reasonCode,
                    status.motionAnchorCount, status.extraMemoryMB, motion.tailSeconds());
        prepared &= anchorsReady(motion) && status.extraMemoryMB <= 60.;
        const auto before = motion.p7ProfileStats();
        const auto refresh = motion.tailRefreshCount();
        std::array<std::array<double, 2>, 3> closed{}, opened{};
        for (size_t stop = 0; stop < stops.size(); ++stop) {
            const auto pos = stops[stop];
            motion.setSourcePosition(street.car, pos.x, pos.y, pos.z);
            motion.runWorkerStep();
            auto fixed = street.scene;
            fixed.sources[(size_t)street.car].pos = pos;
            Engine physics(fixed, streetConfig(false, frames));
            drain(physics);
            for (double key : {0., .5, 1.}) {
                motion.setSceneState(key);
                physics.setSceneState(key);
                for (size_t s = 0; s < groups.size(); ++s) {
                    if (stop && groups[s] != 6) continue;
                    for (int mask : {3, 4}) {
                        const double a = streetImpulse(motion, street, frames, groups[s], mask);
                        const double b = streetImpulse(physics, street, frames, groups[s], mask);
                        const double delta = db(std::max(1.e-30, a) / std::max(1.e-30, b));
                        std::printf("street-level,%d,%s,%s,%.1f,%s,%.6f,%.6f,%+.6f\n",
                                    frames, stopNames[stop], names[s], key, mask == 4 ? "Tail" : "Direct+Early",
                                    db(a), db(b), delta);
                        close &= std::abs(delta) <= (mask == 4 ? 4. : 2.);
                        if (stop == 0 && mask == 4) {
                            if (key == 0.) closed[s] = {a, b};
                            if (key == 1.) opened[s] = {a, b};
                        }
                    }
                }
            }
            motion.runWorkerStep();
            timely &= anchorsReady(motion);
            if (stop == 1)
                for (int mask : {3, 4}) sweep &= streetDoorSweep(motion, physics, street, frames, mask);
        }
        for (size_t s = 0; s < groups.size(); ++s) {
            const auto drop = [&](size_t i) { return db(std::max(1.e-30, closed[s][i]) / opened[s][i]); };
            close &= drop(0) < -10. && std::abs(drop(0) - drop(1)) <= 4.;
        }
        const auto after = motion.p7ProfileStats();
        const auto builds = after.motionPhotoBuilds - before.motionPhotoBuilds;
        std::printf("street-automation,%d,photos=%llu,anchorBanks=%llu,refreshes=%llu,feedUpdates=%llu\n", frames,
                    (unsigned long long)builds, (unsigned long long)(after.motionAnchorBuilds - before.motionAnchorBuilds),
                    (unsigned long long)(motion.tailRefreshCount() - refresh),
                    (unsigned long long)(after.workerMotionEsts - before.workerMotionEsts));
        timely &= builds == 0 && before.motionAnchorBuilds == after.motionAnchorBuilds &&
                  motion.tailRefreshCount() == refresh;
        if (std::getenv("VERB_P7_PROFILE"))
            timely &= after.workerMotionEsts - before.workerMotionEsts == stops.size() - 1;
    }
    check(prepared, "Street prepares both keys and four poses within 60 MiB");
    check(timely, "Car automation leaves Motion ready and does not invalidate the photos");
    check(close, "Street impulses and closed-door attenuation match Physics");
    check(sweep, "Car response follows the Physics levels as the door opens continuously");
}

void streetCpu(int sampleRate) {
    auto street = loadStreet();
    street.scene.sr = sampleRate;
    bool timely = true;
#ifdef _WIN32
    if (const char* pin = std::getenv("VERB_D8_PIN")) {
        const int cpu = std::atoi(pin);
        if (cpu >= 0 && cpu < (int)(8 * sizeof(DWORD_PTR))) {
            const auto pinned = SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR{1} << cpu);
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
            std::printf("street-pin,%d,%d\n", cpu, pinned != 0);
            timely &= pinned != 0;
        }
    }
#endif
    std::unique_ptr<Engine> engine;
    for (int frames : {128, 256, 512}) {
        if (!engine || (sampleRate >= 88200 && frames == 512)) {
            engine = std::make_unique<Engine>(street.scene, streetConfig(true, frames));
            drainMotion(*engine);
        }
        auto& e = *engine;
        const auto status = e.stateTailStatus();
        if (sampleRate >= 88200)
            check(frames < 512 ? status.phase == StateTailPhase::Unavailable &&
                  std::strcmp(status.reasonCode, "motion-scene-states-cpu-limit-use-512-sample-buffer") == 0 :
                  status.phase == StateTailPhase::Ready && status.motionAnchorCount == 2 &&
                  std::strcmp(status.reasonCode, "motion-stereo-short-tail") == 0,
                  "Street preserves the high-rate CPU limit and the B512 reduced profile");
        else
            timely &= anchorsReady(e) && status.extraMemoryMB <= 60.;
        Audio audio(e, frames);
        constexpr size_t count = 1600;
        const double budget = 1.e3 * frames / sampleRate;
        std::array<double, count> times{};
        uint32_t noise = 91273u;
        audio.tick(e, sampleRate / frames);
        for (size_t b = 0; b < count; ++b) {
            const auto pos = street.scene.sources[(size_t)street.car].pos;
            e.setSourcePosition(street.car, pos.x, 4. + 24. * std::cos((double)b * frames / sampleRate), pos.z);
            e.setSceneState(.5 + .5 * std::cos((double)b * frames / sampleRate));
            if (b % (size_t)std::max(1, sampleRate / frames / 20) == 0) e.runWorkerStep();
            for (auto& input : audio.in)
                for (auto& v : input) {
                    noise = noise * 1664525u + 1013904223u;
                    v = .08f * ((noise >> 8) / 16777216.f - .5f);
                }
            const auto start = Clock::now();
            audio.tick(e);
            times[b] = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        }
        std::sort(times.begin(), times.end());
        const auto late = times.end() - std::upper_bound(times.begin(), times.end(), budget);
        std::printf("street-cpu,%d,%d,%.6f,%.6f,%.6f,%td,%zu,%.5f,%d,%s\n", sampleRate, frames,
                    budget, times[count - 2], times.back(), late, count, status.extraMemoryMB,
                    status.motionAnchorCount, status.reasonCode);
        if (sampleRate < 88200) timely &= late == 0 && anchorsReady(e);
    }
    check(timely, "Stereo street meets its callback deadlines while the car and door move");
}
