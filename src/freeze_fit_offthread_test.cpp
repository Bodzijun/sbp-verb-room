// R080-D2: the Freeze room-decay fit runs off the audio thread.
// Header-only on purpose: VERB_FREEZE_FIT_PROBE adds a per-thread fitBank counter to freeze_network.hpp,
// and this target never links verbcore, so the production engine is compiled without it.
//   1) bit identity: FreezeDecayExchange::compute + TailFreeze::installRoomDecay == TailFreeze::setRoomDecay
//      (banks bytewise, and the decaying/holding audio sample by sample) for several rates, RT60 sets,
//      channel counts and stem groups;
//   2) an imitation of Engine::startPeriod (acquire + install, world swap = re-install current) never
//      calls fitBank on the audio thread, while the old path does;
//   3) RT60 changed faster than the audio thread takes it, from two publishers: every installed bank is
//      a complete publication (no tearing) and the last publication wins (repeated runs).
#define VERB_FREEZE_FIT_PROBE 1
#include "freeze_network.hpp"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

using namespace verb;

namespace {
int passed = 0, failed = 0;
void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? passed : failed)++;
}
using Rt = std::array<double,7>;
const Rt small{{.62, .58, .55, .52, .48, .42, .35}};
const Rt hall{{2.6, 2.4, 2.2, 2.0, 1.8, 1.5, 1.1}};
const Rt cathedral{{9.5, 8.8, 8.0, 7.1, 6.0, 4.6, 3.0}};
const Rt clampEdges{{.01, .05, 60., 75., .2, 30., .049}};   // clamp limits of setDecay
const Rt uneven{{1.3, .3, 4.4, .9, 12., .07, 2.2}};

bool sameBank(const DiffusingNetwork::DecayBank& a, const DiffusingNetwork::DecayBank& b) {
    return std::memcmp(a.data(), b.data(), sizeof(DiffusingNetwork::DecayBank)) == 0;
}
bool sameRt(const Rt& a, const Rt& b) { return std::memcmp(a.data(), b.data(), sizeof(Rt)) == 0; }
uint64_t hashBank(const DiffusingNetwork::DecayBank& b) {
    uint64_t h = 1469598103934665603ull; const unsigned char* p = (const unsigned char*)b.data();
    for (size_t i = 0; i < sizeof(DiffusingNetwork::DecayBank); ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

// Renders a held then released tail through two controllers that differ only in how the decay was set.
bool sameAudio(double rate, int receivers, int groups, const Rt& rt) {
    const int block = 128, rows = receivers * groups;
    TailFreeze a, b;
    a.prepare(rate, receivers, block, groups); b.prepare(rate, receivers, block, groups);
    a.setRoomDecay(rt);
    if (!b.installRoomDecay(FreezeDecayExchange::compute(rate, rt))) return false;
    if (!sameRt(a.roomDecay(), b.roomDecay()) || !sameBank(a.network().decayBank(), b.network().decayBank())) return false;
    std::mt19937 rng(41u + (unsigned)receivers * 7u + (unsigned)groups);
    std::uniform_real_distribution<float> u(-.3f, .3f);
    std::vector<float> tail((size_t)rows * block), ha(tail.size()), hb(tail.size());
    const int total = (int)(2.4 * rate) / block;
    bool same = true;
    for (int k = 0; k < total && same; ++k) {
        const double t = (double)k * block / rate;
        const float env = (float)std::exp(-3 * t);
        for (float& v : tail) v = u(rng) * env;
        const bool frozen = t >= .5 && t < 1.2;   // hold, then release (the decaying network runs the fit)
        const bool wa = a.process(tail.data(), ha.data(), block, rows, block, frozen);
        const bool wb = b.process(tail.data(), hb.data(), block, rows, block, frozen);
        same &= wa == wb && (!wa || std::memcmp(ha.data(), hb.data(), ha.size() * sizeof(float)) == 0);
    }
    return same && a.currentState() == b.currentState();
}

// One imitation of Engine::Impl's audio side (startPeriod + optional world swap).
struct AudioSide {
    TailFreeze freeze;
    void period(FreezeDecayExchange& x, bool worldChanged) {
        if (const auto* fit = x.acquire()) freeze.installRoomDecay(*fit);
        if (worldChanged) { x.acquire(); if (const auto* fit = x.current()) freeze.installRoomDecay(*fit); }
    }
};
} // namespace

int main() {
    // 1) Bit identity of the bank and of the audio.
    {
        bool banks = true, rts = true; int cases = 0;
        for (double rate : {44100., 48000., 88200., 96000., 176400., 192000.})
            for (const Rt* rt : {&small, &hall, &cathedral, &clampEdges, &uneven})
                for (int receivers : {1, 2, 12, 16})
                    for (int groups : {1, 3}) {
                        TailFreeze old; old.prepare(rate, receivers, 256, groups); old.setRoomDecay(*rt);
                        TailFreeze neu; neu.prepare(rate, receivers, 256, groups);
                        const auto fit = FreezeDecayExchange::compute(rate, *rt);
                        banks &= neu.installRoomDecay(fit) && sameBank(old.network().decayBank(), neu.network().decayBank());
                        rts &= sameRt(old.roomDecay(), neu.roomDecay());
                        ++cases;
                    }
        std::printf("bank cases: %d (6 rates x 5 RT60 sets x 4 channel counts x 2 group counts)\n", cases);
        check(banks, "compute()+installRoomDecay() bank == setRoomDecay() bank, bytewise");
        check(rts, "installed RT60 == setRoomDecay() RT60 (capture analysis and release countdown)");
        // The bank depends on the rate only, never on the channel layout.
        const auto f1 = FreezeDecayExchange::compute(48000., hall);
        TailFreeze wide; wide.prepare(48000., 16, 512, 4); wide.setRoomDecay(hall);
        check(sameBank(f1.bank, wide.network().decayBank()), "fit independent of channels, groups and block size");
        std::printf("bank hash 48 kHz hall: %016llx, 192 kHz small: %016llx\n",
                    (unsigned long long)hashBank(f1.bank), (unsigned long long)hashBank(FreezeDecayExchange::compute(192000., small).bank));
        bool audio = true;
        for (double rate : {44100., 48000., 96000., 192000.})
            for (const Rt* rt : {&small, &hall, &uneven})
                for (int receivers : {1, 2, 16}) audio &= sameAudio(rate, receivers, receivers == 2 ? 2 : 1, *rt);
        check(audio, "held + released audio identical sample by sample (44.1/48/96/192 kHz, 1/2/16 channels, stems)");
        TailFreeze other; other.prepare(96000., 2, 128);
        const auto before = other.network().decayBank();
        const bool rejected = !other.installRoomDecay(FreezeDecayExchange::compute(48000., small));
        check(rejected && sameBank(before, other.network().decayBank()), "a bank fitted for another rate is rejected and changes nothing");
    }

    // 2) No fitBank on the audio thread (imitated startPeriod, world swaps, RT60 revisions).
    {
        FreezeDecayExchange x;
        AudioSide audio; audio.freeze.prepare(48000., 2, 128);
        x.publish(FreezeDecayExchange::compute(48000., hall));      // constructor
        audio.period(x, false);
        std::vector<float> tail(256, 0.f), held(256);
        unsigned long long audioFits = 0; int installs = 0;
        std::atomic<int> stage{0};
        std::thread publisher([&] {
            const Rt* sets[] = {&small, &cathedral, &uneven, &hall, &clampEdges};
            for (int k = 0; k < 40; ++k) {
                while (stage.load(std::memory_order_acquire) != 2 * k + 1) std::this_thread::yield();
                if (k % 2) x.publish(FreezeDecayExchange::compute(48000., *sets[k % 5]));        // scene loader
                else x.update(48000., [&](Rt& rt) { rt[(size_t)(k % 7)] = .4 + .1 * k; });   // tail worker
                stage.store(2 * k + 2, std::memory_order_release);
            }
        });
        for (int k = 0; k < 40; ++k) {
            stage.store(2 * k + 1, std::memory_order_release);
            while (stage.load(std::memory_order_acquire) != 2 * k + 2) std::this_thread::yield();
            const unsigned long long before = freezeFitBankCalls;
            const FreezeDecayFit* cur = x.current();
            audio.period(x, k % 3 == 0);
            installs += x.current() != cur;
            audio.freeze.process(tail.data(), held.data(), 128, 2, 128, (k / 5) % 2 == 1);
            audioFits += freezeFitBankCalls - before;
        }
        publisher.join();
        FreezeDecayFit last; x.latest(last);
        std::printf("audio thread: %d periods with a new bank, fitBank calls %llu\n", installs, audioFits);
        check(audioFits == 0 && installs == 40, "imitated startPeriod/world swap: zero fitBank calls on the audio thread");
        check(sameBank(audio.freeze.network().decayBank(), last.bank) && sameRt(audio.freeze.roomDecay(), last.rt),
              "audio side holds the last publication");
        const unsigned long long before = freezeFitBankCalls;
        audio.freeze.setRoomDecay(hall);   // the old startPeriod path
        const unsigned long long oldFits = freezeFitBankCalls - before;
        std::printf("old path (setRoomDecay on the audio thread): fitBank calls %llu\n", oldFits);
        check(oldFits == (unsigned long long)DiffusingNetwork::N, "probe sees the 16 per-line fits of the old path");
    }

    // 3) Fast RT60 changes from two publishers while the audio thread runs: no tearing, last one wins.
    {
        constexpr int kSets = 24, kRuns = 12, kPerPublisher = 300;
        std::vector<Rt> sets(kSets); std::vector<FreezeDecayFit> table(kSets);
        for (int i = 0; i < kSets; ++i) {
            for (int b = 0; b < 7; ++b) sets[(size_t)i][(size_t)b] = .2 + .37 * ((i * 7 + b * 3) % 29);   // 24 distinct sets
            table[(size_t)i] = FreezeDecayExchange::compute(48000., sets[(size_t)i]);
        }
        auto lookup = [&](const FreezeDecayFit& f) {
            for (int i = 0; i < kSets; ++i) if (sameRt(f.rt, sets[(size_t)i])) return i;
            return -1;
        };
        bool whole = true, lastWins = true, noAudioFit = true; long long adopted = 0;
        for (int run = 0; run < kRuns; ++run) {
            FreezeDecayExchange x;
            x.publish(table[0]);
            AudioSide audio; audio.freeze.prepare(48000., 2, 64);
            std::atomic<bool> stop{false};
            int finalIndex = -1;
            std::thread audioThread([&] {
                std::vector<float> tail(128, 0.f), held(128);
                unsigned long long fits0 = freezeFitBankCalls; int k = 0;
                while (!stop.load(std::memory_order_acquire)) {
                    const FreezeDecayFit* before = x.current();
                    audio.period(x, (k++ % 17) == 0);
                    const FreezeDecayFit* now = x.current();
                    if (now && now != before) {
                        ++adopted;
                        const int i = lookup(*now);
                        whole &= i >= 0 && sameBank(now->bank, table[(size_t)i].bank) && now->sr == 48000.;
                        whole &= sameBank(audio.freeze.network().decayBank(), now->bank);
                    }
                    audio.freeze.process(tail.data(), held.data(), 64, 2, 64, false);
                }
                audio.period(x, false);   // the block after the last publication
                noAudioFit &= freezeFitBankCalls == fits0;
            });
            int lastOf[3] = {-1, -1, -1};
            auto publisher = [&](int seed) {
                std::mt19937 rng((unsigned)(run * 131 + seed));
                for (int k = 0; k < kPerPublisher; ++k) {
                    const int i = (int)(rng() % kSets);
                    if (seed == 1) x.update(48000., [&](Rt& rt) { rt = sets[(size_t)i]; });   // tail worker: fit under the lock
                    else x.publish(table[(size_t)i]);                                          // loader: fitted, then published
                    lastOf[seed] = i;
                }
            };
            std::thread p1(publisher, 1), p2(publisher, 2);
            p1.join(); p2.join();
            stop.store(true, std::memory_order_release);
            audioThread.join();
            FreezeDecayFit last; x.latest(last);
            finalIndex = lookup(last);
            lastWins &= finalIndex >= 0 && (finalIndex == lastOf[1] || finalIndex == lastOf[2]);
            if (!(finalIndex >= 0 && (finalIndex == lastOf[1] || finalIndex == lastOf[2]))) std::printf("run %d: latest %d, last of worker %d, of loader %d\n", run, finalIndex, lastOf[1], lastOf[2]);
            if (finalIndex < 0) continue;
            lastWins &= sameBank(audio.freeze.network().decayBank(), table[(size_t)finalIndex].bank)
                        && sameRt(audio.freeze.roomDecay(), sets[(size_t)finalIndex]);
        }
        std::printf("races: %d runs x 2 publishers x %d changes, %lld banks adopted by the audio thread\n", kRuns, kPerPublisher, adopted);
        check(whole, "every bank the audio thread took is one complete publication (no tearing)");
        check(lastWins, "after the publishers stop, the audio side holds the last publication");
        check(noAudioFit, "no fitBank on the audio thread under concurrent publication");
    }

    std::printf("TOTAL %d PASS %d FAIL\n", passed, failed);
    return failed ? 1 : 0;
}
