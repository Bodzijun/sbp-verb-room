#pragma once
// R081-F1: engineLock contention must not drop audio.
//
// processBlock used to try engineLock once and clear every output (the dry signal included) when the try failed.
// The lock was also taken by message-thread readers (state save, tail/bake status, assistants, export) and by the
// scene worker when it publishes a Bundle or commits a stem routing change. This suite reproduces the mechanism
// deterministically by holding engineLock from a helper thread while the processor renders or while readers run.
#include <thread>

struct R081F1Access {
    static juce::SpinLock& engineLock(VerbProcessor& p) { return p.engineLock; }
    struct Stats { uint64_t waits, misses; uint32_t longestUs; };
    static Stats stats(const VerbProcessor& p) {
        return {p.audioLockWaits.load(), p.audioLockMisses.load(), p.audioLockLongestWaitUs.load()};
    }
    static void printStats(const VerbProcessor& p, const char* phase) {
        const auto s = stats(p);
        std::printf("R081-F1 %s: audio lock waits %llu, misses %llu, longest wait %u us; longest worker hold: publish %u us, routing %u us\n",
                    phase, (unsigned long long)s.waits, (unsigned long long)s.misses, s.longestUs,
                    p.workerLockLongestHoldUs[0].load(), p.workerLockLongestHoldUs[1].load());
    }
};

namespace r081f1test {
using clock = std::chrono::steady_clock;

inline double ms(clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

// Holds engineLock from its own thread (busy, so the hold length does not depend on the sleep granularity).
struct Holder {
    std::atomic<int> stage{0};
    double heldMs = 0.0; // the real hold (the holder thread can be preempted inside it); valid after join()
    std::thread thread;
    Holder(VerbProcessor& p, double holdMs) {
        thread = std::thread([this, &p, holdMs] {
            auto& lock = R081F1Access::engineLock(p);
            lock.enter();
            const auto start = clock::now();
            const auto end = start + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double, std::milli>(holdMs));
            stage.store(1, std::memory_order_release);
            while (clock::now() < end) {}
            heldMs = ms(clock::now() - start);
            lock.exit();
            stage.store(2, std::memory_order_release);
        });
        while (stage.load(std::memory_order_acquire) == 0) {}
    }
    void join() { if (thread.joinable()) thread.join(); }
    ~Holder() { join(); }
};

struct Fixture {
    std::unique_ptr<VerbProcessor> p;
    juce::AudioBuffer<float> block;
    juce::MidiBuffer midi;
    std::vector<float> reference; // steady dry output of an uncontended block, channel-major
    int outputs = 0;

    void fill() {
        block.clear();
        for (int c = 0; c < p->getTotalNumInputChannels(); ++c)
            std::fill_n(block.getWritePointer(c), block.getNumSamples(), 0.125f);
    }
    void pump() { fill(); stage2Process(*p, block, midi); }
    float error() const {
        float worst = 0.f;
        for (int c = 0; c < outputs; ++c)
            for (int i = 0; i < block.getNumSamples(); ++i)
                worst = std::max(worst, std::abs(block.getSample(c, i) - reference[(size_t)(c * block.getNumSamples() + i)]));
        return worst;
    }
    bool silent() const {
        for (int c = 0; c < outputs; ++c)
            if (block.getMagnitude(c, 0, block.getNumSamples()) != 0.f) return false;
        return true;
    }
    bool make() {
        using namespace stembustest;
        p = processor(Layout::stereo(), 1, 4);
        if (!p || !setup(*p, verb::Layout::StereoORTF, 3, Mode::PassThrough, false)) return false;
        stemimpulse::param(*p, "mix", 0);
        outputs = p->getTotalNumOutputChannels();
        block.setSize(std::max(p->getTotalNumInputChannels(), outputs), stemimpulse::blockSize);
        for (int i = 0; i < 32; ++i) pump();
        reference.assign((size_t)(outputs * block.getNumSamples()), 0.f);
        for (int c = 0; c < outputs; ++c)
            std::copy_n(block.getReadPointer(c), block.getNumSamples(), reference.data() + c * block.getNumSamples());
        pump();
        return error() == 0.f && !silent();
    }
};

inline int run() {
    std::printf("R081-F1 engineLock contention does not drop audio\n");
    const int before = fails;
    const auto allocations = stage2AudioAllocations;
    Fixture f;
    check(f.make(), "R081-F1 dry fixture renders a steady non-silent block");
    if (!f.p) return 1;
    auto& p = *f.p;

    // A. A short hold (a Bundle publish or routing commit is pointer swaps and pre-allocated copies) while the block
    //    starts. Before R081-F1 every such block was silent: the dry sum dropped by exactly the 0.125 sentinel.
    //    The processor waits up to a quarter of the block (0.667 ms here). A drop only counts as a failure when the
    //    holder really released the lock within that budget: a preempted holder thread can keep it longer.
    const double budgetMs = std::clamp(250.0 * stemimpulse::blockSize / stemimpulse::sampleRate, 0.05, 1.0);
    int dropped = 0, droppedShort = 0;
    float worstA = 0.f;
    for (int i = 0; i < 24; ++i) {
        Holder holder(p, 0.2);
        f.pump();
        holder.join();
        const float e = f.error();
        worstA = std::max(worstA, e);
        if (e > 1e-6f) {
            ++dropped;
            if (holder.heldMs < 0.9 * budgetMs) ++droppedShort;
            std::printf("R081-F1 A: block %d dropped, the holder kept the lock %.3f ms (budget %.3f ms)\n", i, holder.heldMs, budgetMs);
        }
    }
    std::printf("R081-F1 A: 0.2 ms holds, dropped %d/24 blocks (%d within the budget), worst error %.9g FS\n", dropped, droppedShort, worstA);
    R081F1Access::printStats(p, "A");
    check(droppedShort == 0 && dropped <= 2, "R081-F1 a short engineLock hold no longer drops the block (dry stays continuous)");

    // B. A hold far beyond any publish: the audio thread waits a bounded share of the block, then outputs silence.
    {
        f.pump();
        Holder holder(p, 60.0);
        f.fill();
        const auto t0 = clock::now();
        stage2Process(p, f.block, f.midi);
        const double took = ms(clock::now() - t0);
        const bool silent = f.silent();
        const bool stillHeld = holder.stage.load(std::memory_order_acquire) == 1;
        std::printf("R081-F1 B: 60 ms hold, processBlock returned after %.3f ms (still held %d, silent %d)\n", took, (int)stillHeld, (int)silent);
        check(took < 20.0 && stillHeld, "R081-F1 processBlock never waits unboundedly for engineLock");
        check(silent, "R081-F1 a block that cannot get engineLock is cleared, not left with input or stale data");
    }
    f.pump();
    check(f.error() == 0.f, "R081-F1 the block after a long hold is the uncontended output again");

    // C. Message-thread readers no longer take engineLock: none of them waits for a 150 ms hold.
    {
        struct Reader { const char* name; std::function<void()> call; };
        float makeup = 0.f;
        const Reader readers[] = {
            {"getTailDiagnostics", [&] { (void)p.getTailDiagnostics(); }},
            {"isTailCurrent", [&] { (void)p.isTailCurrent(); }},
            {"getAnalysisPool", [&] { (void)p.getAnalysisPool(); }},
            {"autoMakeupDb", [&] { (void)p.autoMakeupDb(makeup); }},
            {"getEnergyScene", [&] { (void)p.getEnergyScene(-1, false); }},
            {"getStateInformation", [&] { juce::MemoryBlock state; p.getStateInformation(state); }},
        };
        bool all = true;
        for (const auto& reader : readers) {
            Holder holder(p, 150.0);
            const auto t0 = clock::now();
            reader.call();
            const double took = ms(clock::now() - t0);
            const bool waited = holder.stage.load(std::memory_order_acquire) != 1;
            std::printf("R081-F1 C: %s took %.3f ms during a 150 ms hold%s\n", reader.name, took, waited ? " (waited for the lock)" : "");
            all = all && !waited && took < 100.0;
        }
        check(all, "R081-F1 control-thread readers do not wait for engineLock");
    }

    // D. Realistic reader contention: an audio thread renders while the message thread polls the readers.
    {
        std::atomic<bool> stop{false};
        std::atomic<int> blocks{0}, bad{0};
        size_t audioThreadAllocations = 0;
        std::thread audio([&] {
            juce::AudioBuffer<float> b(f.block.getNumChannels(), f.block.getNumSamples());
            juce::MidiBuffer m;
            while (!stop.load(std::memory_order_acquire)) {
                b.clear();
                for (int c = 0; c < p.getTotalNumInputChannels(); ++c) std::fill_n(b.getWritePointer(c), b.getNumSamples(), 0.125f);
                stage2Process(p, b, m);
                float e = 0.f;
                for (int c = 0; c < f.outputs; ++c)
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        e = std::max(e, std::abs(b.getSample(c, i) - f.reference[(size_t)(c * b.getNumSamples() + i)]));
                if (e > 1e-6f) bad.fetch_add(1, std::memory_order_relaxed);
                blocks.fetch_add(1, std::memory_order_relaxed);
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            }
            audioThreadAllocations = stage2AudioAllocations;
        });
        const auto until = clock::now() + std::chrono::milliseconds(1500);
        float makeup = 0.f;
        int calls = 0;
        while (clock::now() < until) {
            (void)p.getTailDiagnostics();
            (void)p.isTailCurrent();
            (void)p.getAnalysisPool();
            (void)p.autoMakeupDb(makeup);
            calls += 4;
        }
        stop.store(true, std::memory_order_release);
        audio.join();
        std::printf("R081-F1 D: %d blocks rendered during %d reader calls, %d blocks differ from the dry reference\n",
                    blocks.load(), calls, bad.load());
        check(blocks.load() > 100 && bad.load() == 0, "R081-F1 polling readers never silence the audio thread");
        check(audioThreadAllocations == 0, "R081-F1 the render thread allocates nothing while readers poll");
    }

    // E. Informational: live stem layout changes (the ST-S4 situation). The processor records how long the scene
    //    worker keeps engineLock (Bundle publish / routing commit) and how long the audio thread waited for it.
    {
        const auto statsBefore = R081F1Access::stats(p);
        int layoutDropped = 0, layoutBlocks = 0;
        for (unsigned next : {15u, 1u, 15u, 1u}) {
            check(p.setBusesLayout(stembustest::layout(4, juce::AudioChannelSet::stereo(), next)), "R081-F1 live bus change accepted");
            f.outputs = 2; // only the Room bus is compared with the single-bus reference
            const auto until = juce::Time::getMillisecondCounterHiRes() + 10000.;
            int settled = 0, settledBlocks = 0;
            while (settled < 8 && juce::Time::getMillisecondCounterHiRes() < until) {
                f.block.setSize(std::max({p.getTotalNumInputChannels(), p.getTotalNumOutputChannels(), 2}), stemimpulse::blockSize, false, false, true);
                f.fill();
                stage2Process(p, f.block, f.midi);
                // Dry sum over all buses per Room channel (all three sources sit on the Room stem).
                float e = 0.f;
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < f.block.getNumSamples(); ++i) {
                        float sum = 0.f;
                        for (int offset = 0; offset < p.getTotalNumOutputChannels(); offset += 2) sum += f.block.getSample(c + offset, i);
                        e = std::max(e, std::abs(sum - f.reference[(size_t)(c * f.block.getNumSamples() + i)]));
                    }
                ++layoutBlocks;
                if (e > 1e-6f) {
                    ++layoutDropped;
                    std::printf("R081-F1 E: mask %u block %d off the dry sum by %.9g FS (load state %d, outputs %d, first samples",
                                next, settledBlocks, e, p.getLoadState(), p.getTotalNumOutputChannels());
                    for (int c = 0; c < p.getTotalNumOutputChannels(); ++c) std::printf(" %.6g", f.block.getSample(c, 0));
                    std::printf(")\n");
                    R081F1Access::printStats(p, "E");
                }
                ++settledBlocks;
                settled = p.getLoadState() == 2 ? settled + 1 : 0;
                juce::Thread::sleep(2);
            }
            check(settled == 8, "R081-F1 live change settles");
        }
        const auto statsAfter = R081F1Access::stats(p);
        std::printf("R081-F1 E (informational): %d/%d blocks off the dry sum during live layout changes; audio waited %llu times, "
                    "missed %llu\n", layoutDropped, layoutBlocks, (unsigned long long)(statsAfter.waits - statsBefore.waits),
                    (unsigned long long)(statsAfter.misses - statsBefore.misses));
        R081F1Access::printStats(p, "E");
    }
    check(stage2AudioAllocations == allocations, "R081-F1 the bounded wait allocates nothing on the audio thread");
    return fails == before ? 0 : 1;
}
} // namespace r081f1test
