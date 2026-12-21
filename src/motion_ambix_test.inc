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

#if VERB_PHASE_TIMERS
// R080-D5: per-phase thread CPU of the AmbiX hand-over blocks. The engine of this test is compiled with the
// audio-thread phase timers (verbcore_phase); they run only with VERB_PHASE_TIMERS=1 in the environment, and only
// then does this test record and print the breakdown below. Without the variable the test behaves and prints as
// before. See src/phase_timers.hpp for the phases.
struct PhaseRow {
    verb::phase::Block block{};
    double cpu = 0., wall = 0.;                // the test's own thread CPU / wall time of the block, us
    long long faults = 0;                      // page faults during the block (see pageFaultScope)
    double others = 0.;                        // CPU of the other threads of the process during the block, us
    double probe = 0.;                         // thread CPU of a fixed scalar loop run just before the block, us
    bool before = false, after = false;        // StateTailRender::Transition before / after the block
    unsigned long long started = 0, done = 0;  // motionStats() after the block
};

long long pageFaults() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    return GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) ? (long long)counters.PageFaultCount : -1;
#elif defined(__APPLE__)
    task_events_info info{};
    mach_msg_type_number_t count = TASK_EVENTS_INFO_COUNT;
    return task_info(mach_task_self(), TASK_EVENTS_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS
        ? (long long)info.faults : -1;
#elif defined(__linux__)
    rusage usage{};
    return getrusage(RUSAGE_THREAD, &usage) == 0 ? (long long)(usage.ru_minflt + usage.ru_majflt) : -1;
#else
    return -1;
#endif
}

// CPU time of the whole process (all threads) in microseconds.
double processCpuMicros() {
#ifdef _WIN32
    ULONG64 cycles = 0;
    QueryProcessCycleTime(GetCurrentProcess(), &cycles);
    return verb::phase::microsPerTick() * (double)cycles;
#else
    timespec ts{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return 1.e6 * (double)ts.tv_sec + 1.e-3 * (double)ts.tv_nsec;
#endif
}

// A fixed, dependent integer loop (no memory traffic) run just before a block, outside its timing: its thread CPU
// tracks the speed of the core at that moment (frequency, core type), independent of the work of the block.
volatile std::uint32_t phaseProbeSink = 0;
double speedProbeMicros() {
    std::uint32_t x = 2463534242u;
    const double c = threadCpuMicros();
    for (int i = 0; i < 20000; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
    }
    phaseProbeSink = x;
    return threadCpuMicros() - c;
}

const char* pageFaultScope() {
#if defined(__linux__)
    return "thread";
#else
    return "process";
#endif
}

std::string fpDescription(std::uint64_t value) {
    char text[96];
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
    std::snprintf(text, sizeof(text), "MXCSR=0x%llx FTZ=%d DAZ=%d", (unsigned long long)value,
                  (int)((value >> 15) & 1u), (int)((value >> 6) & 1u));
#elif defined(__aarch64__) || defined(_M_ARM64)
    std::snprintf(text, sizeof(text), "FPCR=0x%llx FZ=%d", (unsigned long long)value, (int)((value >> 24) & 1u));
#else
    std::snprintf(text, sizeof(text), "FP control=0x%llx", (unsigned long long)value);
#endif
    return text;
}

double phaseClockReadMicros() {
    constexpr int reads = 4000;
    std::uint64_t sink = 0;
    const double c = threadCpuMicros();
    for (int i = 0; i < reads; ++i) sink += verb::phase::now() & 1u;
    const double cost = (threadCpuMicros() - c) / reads;
    return sink == ~0ull ? 0. : cost;
}

struct PhaseColumn {
    std::string title;
    const PhaseRow* row;
};

// One line per marked block, then one line per phase with the thread CPU (us) and entries of every marked block.
void printPhaseTable(int channels, const char* label, const std::vector<PhaseColumn>& columns) {
    const double tick = verb::phase::microsPerTick();
    std::printf("AmbiX %d ch %s phase breakdown, us (calls):", channels, label);
    for (const auto& column : columns) std::printf(" %18s", column.title.c_str());
    std::printf("\n");
    for (int id = 0; id < verb::phase::Count; ++id) {
        bool any = false;
        for (const auto& column : columns) any |= column.row->block.ticks[id] != 0;
        if (!any) continue;
        std::printf("AmbiX %d ch %s phase %-18s", channels, label, verb::phase::name(id));
        for (const auto& column : columns) {
            char cell[40];
            std::snprintf(cell, sizeof(cell), "%.1f (%u)", tick * (double)column.row->block.ticks[id],
                          column.row->block.calls[id]);
            std::printf(" %18s", cell);
        }
        std::printf("\n");
    }
    for (int id = 0; id < verb::phase::EventCount; ++id) {
        std::printf("AmbiX %d ch %s count %-18s", channels, label, verb::phase::eventName(id));
        for (const auto& column : columns) std::printf(" %18u", column.row->block.events[id]);
        std::printf("\n");
    }
    std::printf("AmbiX %d ch %s phase %-18s", channels, label, "= phases sum");
    for (const auto& column : columns) std::printf(" %18.1f", tick * (double)column.row->block.total);
    std::printf("\n");
    std::printf("AmbiX %d ch %s phase %-18s", channels, label, "block thread CPU");
    for (const auto& column : columns) std::printf(" %18.1f", column.row->cpu);
    std::printf("\n");
    // Unit costs: the same work at a different speed shows here, more work does not.
    std::printf("AmbiX %d ch %s unit %-18s", channels, label, "key.eq us/window");
    for (const auto& column : columns) {
        const auto& b = column.row->block;
        const double windows = (double)b.events[verb::phase::EqWindowIfft] + b.events[verb::phase::EqWindowZeroInput];
        const double eq = tick * (double)(b.ticks[verb::phase::KeyEqOld] + b.ticks[verb::phase::KeyEqNew]);
        std::printf(" %18.2f", windows > 0. ? eq / windows : 0.);
    }
    std::printf("\n");
    std::printf("AmbiX %d ch %s unit %-18s", channels, label, "speed probe us");
    for (const auto& column : columns) std::printf(" %18.1f", column.row->probe);
    std::printf("\n");
}

size_t firstAbove(const std::vector<PhaseRow>& rows, unsigned long long PhaseRow::*field, unsigned long long base) {
    for (size_t i = 0; i < rows.size(); ++i)
        if (rows[i].*field > base) return i;
    return rows.size();
}

std::string phaseRelative(size_t index, size_t mark) {
    char text[32];
    if (mark == SIZE_MAX) std::snprintf(text, sizeof(text), "n/a");
    else std::snprintf(text, sizeof(text), "%+lld", (long long)index - (long long)mark);
    return text;
}

// Prints the most expensive hand-over block (thread CPU) with its position relative to the block in which the
// transition started (motionStats().transitionsStarted grew) and the one in which it was done (transitionsDone
// grew), the median block and the blocks of the start and of the end of the transition.
void reportPhases(int channels, const char* label, const std::vector<PhaseRow>& rows, unsigned long long startBase,
                  unsigned long long doneBase, double clockRead) {
    if (rows.empty()) return;
    std::vector<size_t> order(rows.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return rows[a].cpu > rows[b].cpu; });
    const size_t top = order.front(), median = order[order.size() / 2];
    size_t start = firstAbove(rows, &PhaseRow::started, startBase), done = firstAbove(rows, &PhaseRow::done, doneBase);
    if (start == rows.size()) start = SIZE_MAX;
    if (done == rows.size()) done = SIZE_MAX;
    const double tick = verb::phase::microsPerTick();
    bool sameFp = true;
    for (const auto& row : rows) sameFp &= row.block.fpControl == rows[top].block.fpControl;
    std::printf("AmbiX %d ch %s phase timers: n=%zu, clock read=%.3f us, FP at block start %s (same in all blocks: %s), "
                "transition started at block %s, done at block %s (of %zu)\n",
                channels, label, rows.size(), clockRead, fpDescription(rows[top].block.fpControl).c_str(),
                sameFp ? "yes" : "no", start == SIZE_MAX ? "n/a" : std::to_string(start).c_str(),
                done == SIZE_MAX ? "n/a" : std::to_string(done).c_str(), rows.size());
    std::vector<double> probes;
    for (const auto& row : rows) probes.push_back(row.probe);
    std::sort(probes.begin(), probes.end());
    const double probe50 = probes[probes.size() / 2];
    const auto describe = [&](const char* what, size_t i) {
        const auto& row = rows[i];
        std::printf("AmbiX %d ch %s phase timers: %s block #%zu thread CPU=%.1f wall=%.1f us, phases sum=%.1f us (%.1f%%), "
                    "clock reads=%u (~%.1f us), page faults (%s)=%lld, other threads CPU=%.1f us, speed probe=%.1f us "
                    "(p50 %.1f), Transition before/after=%d/%d, relative to transition start=%s done=%s\n",
                    channels, label, what, i, row.cpu, row.wall, tick * (double)row.block.total,
                    row.cpu > 0. ? 100. * tick * (double)row.block.total / row.cpu : 0., row.block.reads,
                    clockRead * row.block.reads, pageFaultScope(), row.faults, row.others, row.probe, probe50,
                    (int)row.before, (int)row.after, phaseRelative(i, start).c_str(), phaseRelative(i, done).c_str());
    };
    // Blocks rendered in the transition against the others: thread CPU percentiles and the CPU that the other threads
    // (Motion worker, bake pool) used meanwhile, to tell more work from a slower machine.
    const auto spread = [&](const char* what, bool transition) {
        std::vector<double> cpu, others;
        for (const auto& row : rows)
            if ((row.before || row.after) == transition) {
                cpu.push_back(row.cpu);
                others.push_back(row.others);
            }
        if (cpu.empty()) return;
        std::sort(cpu.begin(), cpu.end());
        double sum = 0.;
        for (double v : others) sum += v;
        std::printf("AmbiX %d ch %s phase timers: %s blocks n=%zu thread CPU p50=%.1f p90=%.1f max=%.1f us, "
                    "other threads CPU mean=%.1f us\n", channels, label, what, cpu.size(), cpu[cpu.size() / 2],
                    cpu[(size_t)std::ceil(cpu.size() * .9) - 1], cpu.back(), sum / (double)others.size());
    };
    spread("Transition", true);
    spread("other", false);
    size_t topTransition = SIZE_MAX;
    for (size_t i : order)
        if (rows[i].before || rows[i].after) {
            topTransition = i;
            break;
        }
    describe("max", top);
    if (topTransition != SIZE_MAX && topTransition != top) describe("max Transition", topTransition);
    describe("median", median);
    std::printf("AmbiX %d ch %s phase timers: top blocks", channels, label);
    for (size_t k = 0; k < std::min<size_t>(6, order.size()); ++k) {
        const auto& row = rows[order[k]];
        std::printf(" #%zu=%.1fus(start%s,done%s%s,others=%.0fus,probe=%.1fus)", order[k], row.cpu,
                    phaseRelative(order[k], start).c_str(), phaseRelative(order[k], done).c_str(),
                    row.before || row.after ? ",T" : "", row.others, row.probe);
    }
    std::printf("\n");
    // Per-phase percentiles over the Transition blocks of the kind of the max Transition block (callbacks with or
    // without a tail block): not additive, only to compare each phase of the max block with its usual cost in the transition.
    const size_t reference = topTransition != SIZE_MAX ? topTransition : top;
    const bool tailKind = rows[reference].block.calls[verb::phase::BlockFinish] > 0;
    std::vector<const PhaseRow*> kind;
    for (const auto& row : rows)
        if ((row.before || row.after) && (row.block.calls[verb::phase::BlockFinish] > 0) == tailKind) kind.push_back(&row);
    PhaseRow p50, p90;
    if (!kind.empty()) {
        std::vector<double> values(kind.size());
        const auto percentile = [&](double q) { return values[(size_t)std::ceil(q * (double)values.size()) - 1]; };
        const auto fill = [&](const auto& get, auto& at50, auto& at90) {
            for (size_t i = 0; i < kind.size(); ++i) values[i] = (double)get(*kind[i]);
            std::sort(values.begin(), values.end());
            at50 = (std::remove_reference_t<decltype(at50)>)percentile(.5);
            at90 = (std::remove_reference_t<decltype(at90)>)percentile(.9);
        };
        for (int id = 0; id < verb::phase::Count; ++id) {
            fill([&](const PhaseRow& r) { return r.block.ticks[id]; }, p50.block.ticks[id], p90.block.ticks[id]);
            fill([&](const PhaseRow& r) { return r.block.calls[id]; }, p50.block.calls[id], p90.block.calls[id]);
            p50.block.total += p50.block.ticks[id];
            p90.block.total += p90.block.ticks[id];
        }
        for (int id = 0; id < verb::phase::EventCount; ++id)
            fill([&](const PhaseRow& r) { return r.block.events[id]; }, p50.block.events[id], p90.block.events[id]);
        fill([&](const PhaseRow& r) { return r.cpu; }, p50.cpu, p90.cpu);
        fill([&](const PhaseRow& r) { return r.probe; }, p50.probe, p90.probe);
    }
    if (!kind.empty()) {
        // Where the max Transition block exceeds the usual cost: one phase (an event inside it, e.g. preemption of a
        // virtual CPU) or all of them (a slower core or colder caches for the whole block).
        const auto& row = rows[reference];
        std::array<double, verb::phase::Count> excess{};
        double total = 0.;
        for (int id = 0; id < verb::phase::Count; ++id) {
            excess[(size_t)id] = tick * ((double)row.block.ticks[id] - (double)p50.block.ticks[id]);
            if (excess[(size_t)id] > 0.) total += excess[(size_t)id];
        }
        std::array<int, verb::phase::Count> ids{};
        for (int id = 0; id < verb::phase::Count; ++id) ids[(size_t)id] = id;
        std::sort(ids.begin(), ids.end(), [&](int a, int b) { return excess[(size_t)a] > excess[(size_t)b]; });
        int above = 0;
        for (int id = 0; id < verb::phase::Count; ++id)
            above += p50.block.ticks[id] > 0 && (double)row.block.ticks[id] >= 1.5 * (double)p50.block.ticks[id];
        std::printf("AmbiX %d ch %s phase timers: max Transition block #%zu exceeds T p50 by %.1f us (block CPU %.1f vs "
                    "%.1f); largest", channels, label, reference, total, row.cpu, p50.cpu);
        for (int k = 0; k < 4; ++k)
            if (excess[(size_t)ids[(size_t)k]] > 0.)
                std::printf(" %s +%.1f (%.0f%%)", verb::phase::name(ids[(size_t)k]), excess[(size_t)ids[(size_t)k]],
                            total > 0. ? 100. * excess[(size_t)ids[(size_t)k]] / total : 0.);
        std::printf("; phases at >=1.5x their T p50: %d\n", above);
    }
    std::vector<PhaseColumn> columns{{"max #" + std::to_string(top), &rows[top]}};
    if (topTransition != SIZE_MAX && topTransition != top)
        columns.push_back({"max T #" + std::to_string(topTransition), &rows[topTransition]});
    if (!kind.empty()) {
        columns.push_back({"T p50 (n=" + std::to_string(kind.size()) + ")", &p50});
        columns.push_back({"T p90", &p90});
    }
    columns.push_back({"median #" + std::to_string(median), &rows[median]});
    if (start != SIZE_MAX) columns.push_back({"start #" + std::to_string(start), &rows[start]});
    if (done != SIZE_MAX) columns.push_back({"done #" + std::to_string(done), &rows[done]});
    printPhaseTable(channels, label, columns);
}
#endif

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
#if VERB_PHASE_TIMERS
    const bool phaseOn = verb::phase::enabled();
    std::vector<PhaseRow> phaseRows;
    double clockRead = 0.;
    if (phaseOn) {
        phaseRows.reserve(16384);
        verb::phase::microsPerTick();  // calibrated here, not in a timed block
        clockRead = phaseClockReadMicros();
    }
#endif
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
#if VERB_PHASE_TIMERS
        const double probe = phaseOn ? speedProbeMicros() : 0.;
        const long long faults = phaseOn ? pageFaults() : 0;
        const double processCpu = phaseOn ? processCpuMicros() : 0.;
#endif
        process();
        const auto current = engine.motionStats();
#if VERB_PHASE_TIMERS
        if (phaseOn) {
            PhaseRow row;
            row.block = verb::phase::last();
            row.cpu = cpuTimes.back();
            row.wall = times.back();
            row.faults = pageFaults() - faults;
            row.others = processCpuMicros() - processCpu - row.cpu;
            row.probe = probe;
            row.before = before == StateTailRender::Transition;
            row.after = engine.stateTailRender() == StateTailRender::Transition;
            row.started = current.transitionsStarted;
            row.done = current.transitionsDone;
            phaseRows.push_back(row);
        }
#endif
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
#if VERB_PHASE_TIMERS
    if (!phaseOn) return;
    reportPhases(engine.numReceivers(), "motion and generation handover", phaseRows, afterTurn.transitionsStarted,
                 afterTurn.transitionsDone, clockRead);
    // A separate, ungated pass: more generation replacements in a row, so that one CI run shows the spread. The last
    // one renders its blocks back to back (no real-time pacing, so the render thread never sleeps and its caches stay
    // warm): if its Transition blocks are much cheaper than those of the paced passes, sleep (core idle states, cold
    // caches) is part of the cost of a block.
    constexpr int repeats = 4;
    std::vector<std::vector<PhaseRow>> passes;
    int blockIndex = (int)phaseRows.size();  // the listener path continues where the gated pass stopped
    for (int pass = 0; pass < repeats; ++pass) {
        auto next = room;
        next.mats[(size_t)next.floorMat].alpha[0] += .02 * (pass + 2);
        const auto base = engine.motionStats();
        const bool accepted = engine.setScene(next);
        std::vector<PhaseRow> rows;
        rows.reserve(16384);
        std::atomic<bool> halt{false};
        std::thread bake([&] {
            BakePool::lowerCurrentThread();
            while (!halt.load(std::memory_order_relaxed)) {
                engine.runWorkerStep();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
        const auto passStart = Clock::now();
        const auto passDeadline = passStart + std::chrono::seconds(60);
        bool done = false;
        for (int i = 0; Clock::now() < passDeadline; ++i, ++blockIndex) {
            const int b = blockIndex;
            engine.setListener(3., 5. + .45 * std::sin(.016 * b), 1.4, std::remainder(3.84 * b, 360.));
            engine.setSceneState(.5 + .45 * std::sin(.026 * b));
            PhaseRow row;
            row.before = engine.stateTailRender() == StateTailRender::Transition;
            row.probe = speedProbeMicros();
            const long long faults = pageFaults();
            const double processCpu = processCpuMicros();
            const double c = threadCpuMicros();
            const auto t = Clock::now();
            audio.tick(engine);
            row.wall = std::chrono::duration<double, std::micro>(Clock::now() - t).count();
            row.cpu = threadCpuMicros() - c;
            row.others = processCpuMicros() - processCpu - row.cpu;
            row.faults = pageFaults() - faults;
            row.block = verb::phase::last();
            row.after = engine.stateTailRender() == StateTailRender::Transition;
            const auto stats = engine.motionStats();
            row.started = stats.transitionsStarted;
            row.done = stats.transitionsDone;
            rows.push_back(row);
            if (stats.transitionsDone > base.transitionsDone && ambixDoorReady(engine, 2)) {
                done = true;
                break;
            }
            if (pass + 1 < repeats)
                std::this_thread::sleep_until(passStart + std::chrono::duration_cast<Clock::duration>(
                    std::chrono::duration<double>((i + 1.) * frames / rate)));
        }
        halt.store(true, std::memory_order_relaxed);
        bake.join();
        char label[64];
        std::snprintf(label, sizeof(label), "phase pass %d/%d%s", pass + 1, repeats, pass + 1 < repeats ? "" : " unpaced");
        std::printf("AmbiX %d ch %s: replacement accepted=%d published=%d blocks=%zu\n", engine.numReceivers(), label,
                    (int)accepted, (int)done, rows.size());
        reportPhases(engine.numReceivers(), label, rows, base.transitionsStarted, base.transitionsDone, clockRead);
        passes.push_back(std::move(rows));
    }
    // The most expensive Transition block of every replacement side by side (the gated pass first).
    std::vector<PhaseColumn> columns;
    const auto maxRow = [](const std::vector<PhaseRow>& rows) {
        const PhaseRow* best = nullptr;
        for (const auto& row : rows)
            if ((row.before || row.after) && (!best || row.cpu > best->cpu)) best = &row;
        return best;
    };
    if (const auto* row = maxRow(phaseRows)) columns.push_back({"max T gated", row});
    for (size_t pass = 0; pass < passes.size(); ++pass)
        if (const auto* row = maxRow(passes[pass])) columns.push_back({"max T pass " + std::to_string(pass + 1), row});
    if (!columns.empty()) printPhaseTable(engine.numReceivers(), "handover max Transition blocks", columns);
#endif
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
