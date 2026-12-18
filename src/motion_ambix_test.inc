Scene ambixDoorRoom(const Scene& studioRoom, Layout layout, int sr) {
    auto scene = studioRoom;
    scene.sr = sr;
    constexpr std::array<Vec3, 5> locations{{{3.35, 1.55, 1.5}, {2.7, 8.4, 1.5}, {2.6, 4.1, .3},
                                             {2.1, 7.1, 1.5}, {3.7, 2.1, 1.5}}};
    scene.sources.resize(locations.size(), scene.sources.front());
    for (size_t i = 0; i < locations.size(); ++i) scene.sources[i].pos = locations[i];
    scene.sources[1].directivity = findBuiltinDirectivity("voice_mouth_sphere_model");
    scene.sources[1].instrumentAmount = 1.;
    // Five inputs, four of them routed as a pair of acoustic points.
    for (size_t i = 1; i < locations.size(); ++i) {
        auto point = scene.sources[i];
        point.pos.x += .27;
        scene.sources.push_back(std::move(point));
    }
    scene.receivers = makeReceiverArray(layout, scene.listenerPos, .1);
    return scene;
}

EngineConfig ambixDoorConfig(int rays = 8000) {
    auto cfg = config(true, rays);
    cfg.tailThread = true;
    cfg.motionTail = true;
    cfg.maxEarlyDelaySec = .4;
    return cfg;
}

bool ambixDoorReady(const Engine& engine, int anchors) {
    const auto status = engine.stateTailStatus();
    const char* reason = engine.numReceivers() > 4 ? "motion-ambix-first-order-short-tail" : "motion-ambix-short-tail";
    return status.phase == StateTailPhase::Ready && status.keyCount == 2 && status.keys[0].ready
        && status.keys[1].ready && status.motionAnchorCount == anchors && status.extraMemoryMB <= 256.
        && std::strcmp(status.reasonCode, reason) == 0;
}

double ambixDoorImpulse(Engine& engine, Audio& audio, double x, int source) {
    engine.setSoloMask(4);
    engine.setSceneState(x);
    const int samples = (int)audio.in.front().size();
    const int blocks = (int)std::ceil((engine.tailSeconds() + .2) * engine.sampleRate() / samples);
    audio.tick(engine, blocks);
    audio.in[(size_t)source][0] = 1.f;
    double energy = 0., upper = 0.;
    for (int b = 0; b < blocks; ++b) {
        audio.tick(engine);
        for (float v : audio.out[0]) energy += (double)v * v;
        for (size_t r = 4; r < audio.out.size(); ++r)
            for (float v : audio.out[r]) upper += (double)v * v;
        audio.in[(size_t)source][0] = 0.f;
    }
    if (engine.numReceivers() > 4 && x == 1.)
        check(upper == 0., "Higher orders retain a first-order late field");
    return energy;
}

void ambixDoorYawProjection(Engine& engine, Audio& audio) {
    engine.setSceneState(1.);
    engine.setSoloMask(1);
    constexpr int impulseBlocks = 12;
    const auto render = [&](double yaw) {
        for (double step = 10.; step < yaw; step += 10.) {
            engine.setListener(3., 7.5, 1.4, step);
            audio.tick(engine);
        }
        engine.setListener(3., 7.5, 1.4, yaw);
        audio.tick(engine, 128);
        std::array<std::vector<float>, 4> samples;
        audio.in[1][0] = 1.f;
        for (int b = 0; b < impulseBlocks; ++b) {
            audio.tick(engine);
            for (size_t r = 0; r < samples.size(); ++r)
                samples[r].insert(samples[r].end(), audio.out[r].begin(), audio.out[r].end());
            audio.in[1][0] = 0.f;
        }
        return samples;
    };
    const auto reference = render(0.);
    const auto rotated = render(90.);
    double peak = 0., error = 0.;
    for (size_t i = 0; i < reference[0].size(); ++i) {
        peak = std::max(peak, (double)std::abs(reference[0][i]));
        error = std::max({error, (double)std::abs(rotated[0][i] - reference[0][i]),
                          (double)std::abs(rotated[1][i] + reference[3][i]),
                          (double)std::abs(rotated[2][i] - reference[2][i]),
                          (double)std::abs(rotated[3][i] - reference[1][i])});
    }
    std::printf("AmbiX yaw projection ch=%d peak=%.8g delta=%.8g\n", engine.numReceivers(), peak, error);
    check(peak > 1.e-4 && error < peak * 1.e-4, "Cached AmbiX geometry projects W/Y/Z/X correctly at 90 degrees");
}

void ambixDoorKeys(const Scene& studioRoom) {
    for (const auto layout : {Layout::AmbiX1, Layout::AmbiX2, Layout::AmbiX3}) {
        for (int sr : {48000, 96000}) {
            auto room = ambixDoorRoom(studioRoom, layout, sr);
            auto cfg = ambixDoorConfig();
            cfg.motionCallbackFrames = sr == 48000 ? 256 : 512;
            Engine engine(room, cfg);
            drainMotion(engine);
            const auto status = engine.stateTailStatus();
            const int channels = engine.numReceivers();
            check(ambixDoorReady(engine, 2), "AmbiX door keys and room photos ready within 256 MiB");
            Audio audio(engine, cfg.motionCallbackFrames);
            engine.setListener(3., 7.5, 1.4, 90.);
            const double closed = ambixDoorImpulse(engine, audio, 0., 0);
            const double local = ambixDoorImpulse(engine, audio, 0., 1);
            const double open = ambixDoorImpulse(engine, audio, 1., 0);
            std::printf("AmbiX %d ch %d Hz status=%s anchors=%d MiB=%.4f W energy closed/open/local=%.7g/%.7g/%.7g\n",
                        channels, sr, status.reasonCode, status.motionAnchorCount, status.extraMemoryMB, closed, open, local);
            check(closed < .5 * open && local > 1.e-4 && open > 1.e-4 && engine.stateTailStatus().selectedKey == 1,
                  "Closing the AmbiX door weakens the distant tail and retains a local tail");
            if (sr == 48000) ambixDoorYawProjection(engine, audio);
        }
    }
    for (const auto layout : {Layout::StereoORTF, Layout::AmbiX1, Layout::AmbiX2, Layout::AmbiX3}) {
        auto room = ambixDoorRoom(studioRoom, layout, 96000);
        auto cfg = ambixDoorConfig();
        cfg.motionCallbackFrames = 128;
        Engine engine(room, cfg);
        drainMotion(engine);
        const auto status = engine.stateTailStatus();
        check(status.phase == StateTailPhase::Unavailable && status.keys[0].ready && !status.keys[1].ready
            && std::strcmp(status.reasonCode, "motion-scene-states-cpu-limit-use-512-sample-buffer") == 0,
            "High-rate small buffers report the CPU limit and keep the base room audible");
        Audio audio(engine, 128);
        engine.setListener(3., 7.5, 1.4, 90.);
        const double closed = ambixDoorImpulse(engine, audio, 0., 1);
        const double open = ambixDoorImpulse(engine, audio, 1., 1);
        check(closed > 1.e-4 && std::abs(closed - open) < 1.e-5 * closed,
              "The CPU fallback keeps a local tail and ignores the unavailable door key");
    }
}

// R080-E1: block timing under listener rotation. The wall time of a block also contains the time the render thread
// was not running: on 2-3 vCPU hosted runners the background photo worker, the OS and other jobs preempt it. In the
// R080 CI runs only the 720 deg/s hand-over phase missed its bound (wall p99.9 5.1-7.7 ms with a 5.33 ms budget,
// Linux and macOS, every run); the fixed and moving phases held. The thread CPU time of the render thread is what
// one block really costs, an expensive block included, and does not depend on how the runner shares its cores.
// Both are printed for every phase so that CI shows which part of a miss is preemption and which is real work.
// The Linux hand-over misses were mostly denormals: the test ran without the plug-in's FTZ/DAZ outside Windows, and
// the outgoing bank of a transition decays into denormals (4.0-4.7 ms of thread CPU per transition block with GCC,
// VERB_AVX2=OFF, against at most 1.5 ms for any block with FTZ/DAZ; see PluginFpMode in motion_multiroom_test.cpp).
// A test thread runs at normal priority (a host's audio thread does not), so its wall time also measures the
// machine: on a Windows desktop with other audio and monitor apps running, 3 of 10 wall-gated runs missed in a
// fixed/moving phase with one late block (wall 5.7-15.8 ms) whose thread CPU time was below 2 ms; thread CPU p99.9
// stayed at or below 3.03 ms in all 10. The deadline check therefore uses the thread CPU time; VERB_D6_TIMING=wall
// selects the wall time. The bounds are the same for both.
enum class TimingGate { Wall, Cpu };

TimingGate ambixTimingGate() {
    if (const char* v = std::getenv("VERB_D6_TIMING"))
        if (std::strcmp(v, "wall") == 0) return TimingGate::Wall;
    return TimingGate::Cpu;
}

// CPU time of the calling thread in microseconds (time spent preempted is not counted).
double threadCpuMicros() {
#ifdef _WIN32
    // QueryThreadCycleTime counts invariant-TSC ticks; their rate is taken from the TSC against the performance counter.
    static const double ticksPerMicro = [] {
        LARGE_INTEGER f{}, a{}, b{};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        const unsigned long long t0 = __rdtsc();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        QueryPerformanceCounter(&b);
        const unsigned long long t1 = __rdtsc();
        return (double)(t1 - t0) / (1.e6 * (double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart);
    }();
    ULONG64 cycles = 0;
    QueryThreadCycleTime(GetCurrentThread(), &cycles);
    return (double)cycles / ticksPerMicro;
#else
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return 1.e6 * (double)ts.tv_sec + 1.e-3 * (double)ts.tv_nsec;
#endif
}

void ambixDoorStress(const Scene& studioRoom, Layout layout) {
    constexpr int rate = 48000, frames = 256;
    constexpr double limit = 1.e6 * frames / rate;
    const auto room = ambixDoorRoom(studioRoom, layout, rate);
    auto cfg = ambixDoorConfig();
    cfg.motionCallbackFrames = frames;
    Engine engine(room, cfg);
    drainMotion(engine);
    check(ambixDoorReady(engine, 2), "AmbiX stress starts with two ready room photos per key");
    Audio audio(engine, frames);
    uint32_t seed = 2431;
    for (auto& row : audio.in) for (auto& sample : row) {
        seed = 1664525u * seed + 1013904223u;
        sample = .18f * (float)(seed >> 16) / 65535.f - .09f;
    }
    std::vector<double> times, cpuTimes;
    times.reserve(8192);
    cpuTimes.reserve(8192);
    const auto gate = ambixTimingGate();
    const auto process = [&] {
        const double c = threadCpuMicros();
        const auto t = Clock::now();
        audio.tick(engine);
        times.push_back(std::chrono::duration<double, std::micro>(Clock::now() - t).count());
        cpuTimes.push_back(threadCpuMicros() - c);
    };
    const auto assertTiming = [&](const char* name, int speed) {
        check(!times.empty(), "AmbiX timing phase has callbacks");
        if (times.empty()) return;
        struct Stats { size_t late; double p999, max; };
        const auto stats = [&](std::vector<double>& v) {
            std::sort(v.begin(), v.end());
            const size_t late = (size_t)(v.end() - std::upper_bound(v.begin(), v.end(), limit));
            return Stats{late, v[(size_t)std::ceil(v.size() * .999) - 1], v.back()};
        };
        const auto wall = stats(times), cpu = stats(cpuTimes);
        std::printf("AmbiX %d ch %s yaw=%d deg/s n=%zu p99.9=%.1f max=%.1f budget=%.1f us late=%zu\n",
                    engine.numReceivers(), name, speed, times.size(), wall.p999, wall.max, limit, wall.late);
        std::printf("AmbiX %d ch %s yaw=%d deg/s thread CPU p99.9=%.1f max=%.1f us late=%zu (gate: %s)\n",
                    engine.numReceivers(), name, speed, cpu.p999, cpu.max, cpu.late, gate == TimingGate::Wall ? "wall" : "thread CPU");
        const auto& gated = gate == TimingGate::Wall ? wall : cpu;
        check(gated.late == 0 && gated.p999 < .90 * limit, "AmbiX meets all block deadlines with p99.9 headroom");
        times.clear();
        cpuTimes.clear();
    };
    engine.setListener(3., 5., 1.4, 0.);
    engine.setSceneState(.5);
    audio.tick(engine, 256);
    const auto originalHash = engine.lateStateHash();
    const auto originalStats = engine.motionStats();
    for (const bool sweep : {false, true}) {
        double yaw = 0.;
        for (int speed : {30, 180, 720}) {
            for (int b = 0; b < 1024; ++b) {
                yaw = std::remainder(yaw + (double)(speed * frames) / rate, 360.);
                engine.setListener(3., 5., 1.4, yaw);
                engine.setSceneState(sweep ? .5 + .45 * std::sin(.026 * (b + speed)) : .5);
                process();
                if (b % 64 == 0) engine.runWorkerStep();
            }
            assertTiming(sweep ? "moving x" : "fixed x", speed);
        }
    }
    const auto afterTurn = engine.motionStats();
    check(engine.lateStateHash() == originalHash && afterTurn.transitionsStarted == originalStats.transitionsStarted
        && afterTurn.retraceCancelled == originalStats.retraceCancelled && afterTurn.estimates == originalStats.estimates,
        "Yaw reprojects the early field without rebuilding the Motion photo");
    if (layout != Layout::AmbiX1) return;

    auto edited = room;
    edited.mats[(size_t)edited.floorMat].alpha[0] += .02;
    check(engine.setScene(edited), "AmbiX1 replacement scene accepted");
    std::atomic<bool> stop{false};
    std::thread worker([&] {
        BakePool::lowerCurrentThread();
        while (!stop.load(std::memory_order_relaxed)) {
            engine.runWorkerStep();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });
    const auto deadline = Clock::now() + std::chrono::seconds(60);
    bool published = false;
    const auto started = Clock::now();
    int lateBeforeSwap = 0, lateDuringSwap = 0;
    for (int b = 0; Clock::now() < deadline; ++b) {
        engine.setListener(3., 5. + .45 * std::sin(.016 * b), 1.4, std::remainder(3.84 * b, 360.));
        engine.setSceneState(.5 + .45 * std::sin(.026 * b));
        const auto before = engine.stateTailRender();
        process();
        const auto current = engine.motionStats();
        if (times.back() > limit) {
            if (before == StateTailRender::Transition || engine.stateTailRender() == StateTailRender::Transition) ++lateDuringSwap;
            else ++lateBeforeSwap;
        }
        if (current.transitionsDone > afterTurn.transitionsDone && ambixDoorReady(engine, 2)) {
            published = true;
            break;
        }
        const auto next = started + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>((b + 1.) * frames / rate));
        std::this_thread::sleep_until(next);
    }
    stop.store(true, std::memory_order_relaxed);
    worker.join();
    std::printf("AmbiX1 replacement late before/during swap=%d/%d\n", lateBeforeSwap, lateDuringSwap);
    check(published, "AmbiX1 publishes the new keyed generation while moving and rotating");
    assertTiming("motion and generation handover", 720);
}

void ambixDoorStress(const Scene& studioRoom) {
#ifdef _WIN32
    if (const auto* cpu = std::getenv("VERB_D6_PIN")) {
        const int index = std::atoi(cpu);
        if (index >= 0 && index < (int)(sizeof(DWORD_PTR) * 8)) {
            const auto pinned = SetThreadAffinityMask(GetCurrentThread(), DWORD_PTR{1} << index);
            const auto boosted = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
            std::printf("AmbiX render thread core=%d pinned=%d aboveNormal=%d\n", index, pinned != 0, boosted != 0);
        }
    }
#endif
    for (const auto layout : {Layout::AmbiX1, Layout::AmbiX2, Layout::AmbiX3})
        ambixDoorStress(studioRoom, layout);
}

void ambixDoorLifetime(const Scene& studioRoom) {
    auto absorptive = studioRoom;
    absorptive.length = .2;
    for (auto& mat : absorptive.mats)
        for (int band = 0; band < NB; ++band) mat.alpha[band] = std::min(.88, 1. - mat.tau[band]);
    constexpr std::array<Layout, 4> formats{Layout::StereoORTF, Layout::AmbiX1, Layout::AmbiX2, Layout::AmbiX3};
    const auto cfg = ambixDoorConfig(1500);
    std::array<double, 4> resident{};
    double peakBank = 0.;
    bool ok = true;
    const auto replace = [&](int i, bool warm) {
        const size_t f = (size_t)i % formats.size();
        auto scene = ambixDoorRoom(absorptive, formats[f], 48000);
        Engine engine(scene, cfg);
        drainMotion(engine);
        Audio audio(engine, 256);
        scene.mats[(size_t)scene.floorMat].alpha[0] *= .98;
        ok &= engine.setScene(scene);
        engine.setSceneState(.7);
        audio.tick(engine, 4);
        engine.runWorkerStep();
        peakBank = std::max(peakBank, engine.stateTailStatus().extraMemoryMB);
        drainMotion(engine);
        const auto status = engine.stateTailStatus();
        ok &= status.phase == StateTailPhase::Ready && status.keys[1].ready;
        if (warm) resident[f] = status.extraMemoryMB;
        else ok &= resident[f] == status.extraMemoryMB;
    };
    // Thread counts are taken once the joined threads of the destroyed engine have left (see settledThreads).
    unsigned warmedThreads = quiescentThreads();
    for (int i = 0; i < 12; ++i) {
        replace(i, true);
        warmedThreads = std::max(warmedThreads, quiescentThreads());
    }
    const auto before = resources();
    const size_t liveBefore = testLiveHeapBytes.load(std::memory_order_relaxed);
    size_t livePeak = liveBefore;
    auto peak = before;
    peak.threads = 0;
    auto after = before;
    unsigned rawPeak = 0;
    double waitedPeak = 0.;
    for (int i = 0; i < 50; ++i) {
        replace(i, false);
        const size_t live = testLiveHeapBytes.load(std::memory_order_relaxed);
        livePeak = std::max(livePeak, live);
        after = resources();
        peak.bytes = std::max(peak.bytes, after.bytes);
        rawPeak = std::max(rawPeak, after.threads);
        const auto threads = settledThreads(warmedThreads);
        after.threads = threads.threads;
        peak.threads = std::max(peak.threads, threads.threads);
        waitedPeak = std::max(waitedPeak, threads.waitedMs);
        if ((i + 1) % 10 == 0)
            std::printf("AmbiX lifetime cycle=%d process bytes=%zu live C++ bytes=%zu threads=%u\n",
                        i + 1, after.bytes, live, after.threads);
    }
    std::printf("AmbiX 50 scene and format changes peak bank=%.4f MiB process bytes=%zu/%zu/%zu "
                "live C++ bytes=%zu/%zu/%zu threads=%u/%u/%u warmed=%u (unsettled peak=%u, longest settle wait=%.1f ms)\n",
                peakBank, before.bytes, peak.bytes, after.bytes, liveBefore, livePeak,
                testLiveHeapBytes.load(std::memory_order_relaxed),
                before.threads, peak.threads, after.threads, warmedThreads, rawPeak, waitedPeak);
    check(ok && peakBank <= 256., "AmbiX format changes retain bounded, stable scene banks");
    check(livePeak <= liveBefore, "AmbiX releases all per-engine C++ heap allocations in every cycle");
    check(peak.threads <= warmedThreads, "AmbiX thread count stays within the warmed process limit after every change");
}
