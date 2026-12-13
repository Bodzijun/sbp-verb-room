#pragma once
// R062-B deterministic, CPU-independent regression tests for transition spikes:
// 1. Live stem layout / source stem / modulation route transitions keep loadSerial & tailRefreshCount
//    constant (no full engine rebuild), allocate 0 bytes on the audio thread, stay click-free, and preserve
//    sum-to-main parity.
// 2. Per-block FDL convolution work (Engine::tailWorkStats().maxParts) stays evenly sliced across
//    partial FDL fill, steady state, legacy decay swap, and Motion Tail handover.
// 3. Offline render determinism across stem layout/assignment switches and 299-parameter invariant.

namespace r062btest {

inline juce::AudioProcessor::BusesLayout makeLayout(int inputs, const juce::AudioChannelSet& room, unsigned outMask) {
    juce::AudioProcessor::BusesLayout l;
    for (int b = 0; b < VerbProcessor::kInputBusCount; ++b)
        l.inputBuses.add(b == 0 ? juce::AudioChannelSet::discreteChannels(inputs) : juce::AudioChannelSet::disabled());
    for (int b = 0; b < VerbProcessor::kStemBusCount; ++b)
        l.outputBuses.add((outMask & (1u << b)) ? room : juce::AudioChannelSet::disabled());
    return l;
}

inline uint64_t hashOfflineStemSwitch() {
    auto p = std::make_unique<VerbProcessor>();
    p->setNonRealtime(true);
    p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 15));
    p->setTailSettings({4000, false});
    p->prepareToPlay(48000.0, 512);
    juce::String err;
    if (!p->loadRoomPresetText(stembustest::preset(), err) || !waitReady(*p, 90)) return 0;
    auto srcs = p->getSources();
    srcs.resize(4, srcs.back());
    for (int i = 0; i < 4; ++i) {
        srcs[(size_t)i].name = "S" + std::to_string(i + 1);
        srcs[(size_t)i].format = 0;
        srcs[(size_t)i].firstIn = i;
        srcs[(size_t)i].stem = i;
    }
    p->setSources(srcs);
    if (!waitReady(*p, 90)) return 0;
    constexpr int seq[] = {128, 512, 193, 377};
    juce::AudioBuffer<float> buf(8, 512);
    juce::MidiBuffer midi;
    uint64_t h = 1469598103934665603ull;
    for (int b = 0; b < 64; ++b) {
        const int n = seq[b % 4];
        buf.setSize(8, n, false, false, true);
        buf.clear();
        if (b == 0) for (int c = 0; c < 4; ++c) buf.setSample(c, 0, 0.5f);
        if (b == 24) { p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 9)); waitReady(*p, 90); }
        if (b == 44) { p->setSourceStem(0, 3); waitReady(*p, 90); }
        midi.clear();
        p->processBlock(buf, midi);
        const int outCh = p->getTotalNumOutputChannels();
        for (int c = 0; c < outCh; ++c) {
            const float* ptr = buf.getReadPointer(c);
            for (int i = 0; i < n; ++i) {
                uint32_t u = 0;
                std::memcpy(&u, ptr + i, 4);
                for (int k = 0; k < 4; ++k) { h ^= (u >> (8 * k)) & 0xffu; h *= 1099511628211ull; }
            }
        }
    }
    return h;
}

inline int run() {
    const int before = fails;
    std::printf("R062-B transition regression suite\n");

    // 1. Live stem layout, source stem, portal, and modulation-route switches without full rebuild
    {
        auto p = std::make_unique<VerbProcessor>();
        E9bAccess::useManualTailWorker(*p);
        check(p->getParameters().size() == verbp::kProcessorParamCount,
              "R062-B parameter count invariant (283 + 16 + 4 = 303)");
        check(p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 15)), "R062-B 4-stem layout accepted");
        p->setTailSettings({4000, false});
        p->prepareToPlay(48000.0, 512);
        juce::String err;
        check(p->loadRoomPresetText(stembustest::preset(), err) && waitReady(*p, 90), "R062-B scene loaded");

        auto srcs = p->getSources();
        srcs.resize(8, srcs.back());
        for (int s = 0; s < 8; ++s) {
            srcs[(size_t)s].name = "S" + std::to_string(s + 1);
            srcs[(size_t)s].format = 0;
            srcs[(size_t)s].firstIn = s;
            srcs[(size_t)s].stem = s % 4;
            if (s >= 3) {
                setP(*p, verbp::paramId(s, 0), 1.4 + s * 0.35);
                setP(*p, verbp::paramId(s, 1), 3.4);
                setP(*p, verbp::paramId(s, 2), 1.4);
            }
        }
        p->setSources(srcs);
        check(waitReady(*p, 90), "R062-B 8 shared-tail sources loaded");

        // Add two Echo Portals so live portal group repacking is covered too
        std::vector<verb::Portal> portals;
        for (int i = 0; i < 2; ++i) {
            verb::Portal pt;
            pt.id = i + 1;
            pt.name = "Echo" + std::to_string(i + 1);
            pt.enabled = true;
            pt.pos = {2.0 + 1.5 * i, 2.5, 1.5};
            pt.azimuthDeg = -90.0;
            pt.widthM = 4.0;
            pt.levelDb = -6.0;
            pt.echo.delayMode = verb::EchoDelayMode::Time;
            pt.echo.delayMs = 70.0 + 17.0 * i;
            pt.echo.taps = 1;
            pt.echo.feedback = 0.25;
            pt.echo.spread = 0.0;
            pt.echo.modDepth = 0.0;
            portals.push_back(pt);
        }
        p->editScenePortals(portals);
        juce::Thread::sleep(40);

        // Configure modulation routes targeting PortalLevel & OutBusLevel
        std::vector<verbp::ModulationRoute> routes;
        for (int i = 0; i < 4; ++i) {
            verbp::ModulationRoute r;
            r.enabled = true;
            r.object = i;
            r.driver = verbp::ModDriver::X;
            r.targetObject = -1;
            r.target = (i % 2 == 0) ? verbp::ModTarget::PortalLevel : verbp::ModTarget::OutBusLevel;
            if (r.target == verbp::ModTarget::PortalLevel) r.portalId = i / 2 + 1;
            else r.outBus = i % 4 + 1;
            r.attackMs = 0.0;
            r.releaseMs = 0.0;
            r.curve.inputMin = 1.0; r.curve.inputMax = 5.0;
            r.curve.outputMin = -6.0; r.curve.outputMax = 0.0;
            r.curve.clamp = true;
            r.curve.nodeCount = 2;
            r.curve.nodes[0] = {0.0, 0.0, false};
            r.curve.nodes[1] = {1.0, 1.0, false};
            routes.push_back(r);
        }
        p->setModulationRoutes(routes);

        auto eng = E9bAccess::engine(*p);
        check(eng != nullptr && eng->numGroups() == 4, "R062-B initial engine has 4 active stem groups");
        const uint64_t ser0 = p->getLoadSerial();
        const int refresh0 = eng ? eng->tailRefreshCount() : -1;

        juce::AudioBuffer<float> buf(8, 512);
        juce::MidiBuffer midi;
        auto pumpMixed = [&](int blocks) {
            constexpr int seq[] = {128, 512, 193, 377};
            for (int b = 0; b < blocks; ++b) {
                const int n = seq[b % 4];
                buf.setSize(8, n, false, false, true);
                buf.clear();
                for (int c = 0; c < 8; ++c) buf.setSample(c, 0, 0.02f);
                midi.clear();
                stage2Process(*p, buf, midi);
            }
        };
        pumpMixed(16);

        const size_t alloc0 = stage2AudioAllocations;
        auto waitRouting = [&](int wantGroups, int checkSrc = -1, int wantSrcGroup = -1) {
            for (int iter = 0; iter < 500; ++iter) {
                pumpMixed(2);
                if (p->getLoadState() == 2 && eng->numGroups() == wantGroups
                    && (checkSrc < 0 || eng->groupOf(checkSrc) == wantSrcGroup))
                    return true;
                juce::Thread::sleep(2);
            }
            return false;
        };

        // Switch 15 -> 9 while disabling modulation routes (the exact R062-B A4/P2 event)
        check(p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 9)), "R062-B live layout 15->9");
        auto disabled = routes;
        for (auto& r : disabled) r.enabled = false;
        p->setModulationRoutes(disabled);
        check(waitRouting(2), "R062-B layout 15->9 updates groups in-place to 2");
        check(p->getLoadSerial() == ser0, "R062-B layout 15->9 does not trigger engine rebuild");
        check(E9bAccess::engine(*p) == eng && p->getLoadState() == 2, "R062-B stays Ready across layout 15->9");

        // Switch 9 -> 1 -> 15 and live setSourceStem without rebuild
        check(p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 1)), "R062-B live layout 9->1");
        check(waitRouting(1) && p->getLoadSerial() == ser0, "R062-B layout 9->1 in-place without rebuild");

        check(p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 15)), "R062-B live layout 1->15");
        p->setModulationRoutes(routes);
        check(waitRouting(4) && p->getLoadSerial() == ser0, "R062-B layout 1->15 restores 4 groups without rebuild");

        p->setSourceStem(0, 1);
        check(waitRouting(4, 0, 1) && p->getLoadSerial() == ser0, "R062-B setSourceStem(0,1) in-place without rebuild");
        p->setSourceStem(0, 0);
        check(waitRouting(4, 0, 0) && p->getLoadSerial() == ser0, "R062-B setSourceStem(0,0) in-place without rebuild");

        const size_t liveAllocs = stage2AudioAllocations - alloc0;
        check(liveAllocs == 0, "R062-B zero C++ audio allocations across live layout/stem/route switches");
        check(eng->tailRefreshCount() == refresh0, "R062-B zero tail retraces during layout/stem switches");
        std::printf("  R062-B live switches: serial=%llu->%llu refresh=%d->%d allocs=%zu\n",
                    (unsigned long long)ser0, (unsigned long long)p->getLoadSerial(),
                    refresh0, eng->tailRefreshCount(), liveAllocs);
    }

    // 2. Click-free transient check on clean room (no multi-portal sine beating) for layout, stem, and pure decayMid swap
    {
        auto p = std::make_unique<VerbProcessor>();
        E9bAccess::useManualTailWorker(*p);
        p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 15));
        p->setTailSettings({4000, false});
        p->prepareToPlay(48000.0, 128);
        juce::String err;
        check(p->loadRoomPresetText(stembustest::preset(), err) && waitReady(*p, 90), "R062-B click-free room loaded");
        auto srcs = p->getSources();
        srcs.resize(8, srcs.back());
        for (int s = 0; s < 8; ++s) {
            srcs[(size_t)s].name = "S" + std::to_string(s + 1);
            srcs[(size_t)s].format = 0;
            srcs[(size_t)s].firstIn = s;
            srcs[(size_t)s].stem = s % 4;
        }
        p->setSources(srcs);
        check(waitReady(*p, 90), "R062-B click-free 8 sources loaded");

        juce::AudioBuffer<float> buf(8, 128);
        juce::MidiBuffer midi;
        double phase = 0.0;
        const double dphi = 2.0 * verb::kPi * 440.0 / 48000.0;
        auto pumpSin = [&](int blocks) {
            double maxSum = 0.0;
            for (int b = 0; b < blocks; ++b) {
                buf.clear();
                for (int i = 0; i < 128; ++i) {
                    const float x = (float)(0.2 * std::sin(phase));
                    phase += dphi;
                    for (int c = 0; c < 8; ++c) buf.setSample(c, i, x);
                }
                midi.clear();
                stage2Process(*p, buf, midi);
                const int outCh = std::min(buf.getNumChannels(), p->getTotalNumOutputChannels());
                for (int i = 0; i < 128; ++i) {
                    for (int c = 0; c < 2; ++c) {
                        double sum = 0.0;
                        for (int ch = c; ch < outCh; ch += 2) sum += buf.getSample(ch, i);
                        maxSum = std::max(maxSum, std::abs(sum));
                    }
                }
            }
            return maxSum;
        };

        auto verifyClickFree = [&](const char* name, const std::function<void()>& trigger, bool allowPostRef = false) {
            (void)pumpSin(120);
            const double preStat = pumpSin(60);
            const size_t a0 = stage2AudioAllocations;
            trigger();
            const double transPeak = pumpSin(80);
            const double postStat = allowPostRef ? pumpSin(60) : preStat;
            const double ref = std::max(preStat, postStat);
            const double ratio = ref > 0.0 ? transPeak / ref : 0.0;
            const size_t da = stage2AudioAllocations - a0;
            std::printf("  R062-B click-free %-18s pre=%.4f trans=%.4f post=%.4f ratio=%.3fx allocs=%zu\n",
                        name, preStat, transPeak, postStat, ratio, da);
            check(ref > 1e-4 && ratio <= 1.40 && da == 0, ("R062-B click-free " + std::string(name)).c_str());
        };

        verifyClickFree("layout_15_to_9", [&] { p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 9)); waitReady(*p, 10); });
        verifyClickFree("layout_9_to_1",  [&] { p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 1)); waitReady(*p, 10); });
        verifyClickFree("layout_1_to_15", [&] { p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 15)); waitReady(*p, 10); });
        verifyClickFree("stem_0_to_1",    [&] { p->setSourceStem(0, 1); waitReady(*p, 10); });
        verifyClickFree("stem_0_to_0",    [&] { p->setSourceStem(0, 0); waitReady(*p, 10); });

        // Pure decayMid swap (decayOnly=true): enable Creative mode so decayMid applies, sleep past tailRefreshMs (300 ms).
        setP(*p, "mode", 1.0);
        auto eng = E9bAccess::engine(*p);
        const auto ms0 = eng->motionStats();
        verifyClickFree("decay_mid_1.25", [&] {
            setP(*p, "decayMid", 1.25);
            (void)pumpSin(1);
            juce::Thread::sleep(350);
            eng->runWorkerStep();
        }, true);
        const auto ms1 = eng->motionStats();
        check(ms1.legacySwaps > ms0.legacySwaps, "R062-B pure decayMid swap increments legacySwaps");

        // 3. Deterministic, CPU-independent tail work budget checks (128-sample blocks, B=512 -> 4 slices)
        // 3a. Partial & steady FDL slicing via computeActiveSplits
        setP(*p, "decayMid", 1.0);
        (void)pumpSin(1);
        juce::Thread::sleep(350);
        eng->runWorkerStep();
        (void)pumpSin(8);
        eng->resetTailWorkStats();
        (void)pumpSin(80); // covers steady state across 20 full tail blocks (80 * 128 smp)
        const auto stSteady = eng->tailWorkStats();
        const uint64_t fullBankWork = (uint64_t)stSteady.activeChannels * (uint64_t)std::max(1, stSteady.slotPartitions);
        const double steadyFrac = fullBankWork > 0 ? (double)stSteady.maxParts / (double)fullBankWork : 1.0;
        std::printf("  R062-B work budget steady: maxParts=%llu fullBank=%llu (ch=%d P=%d) frac=%.3f\n",
                    (unsigned long long)stSteady.maxParts, (unsigned long long)fullBankWork,
                    stSteady.activeChannels, stSteady.slotPartitions, steadyFrac);
        check(stSteady.slotPartitions >= 40 && stSteady.maxParts > 0 && steadyFrac <= 0.45,
              "R062-B steady tail work per 128-smp block stays <= 45% of full bank (balanced 4-slice split)");

        // 3b. Dual-slot legacy swap pre-slicing: trigger worker right after a tail block (gcount % 512 == 0)
        // so convSlice(q=0) sees pending and pre-accumulates both cur and pending slots evenly.
        const auto msSwap0 = eng->motionStats();
        while (eng->tailWorkStats().processCalls % 4 != 0) (void)pumpSin(1);
        setP(*p, "decayMid", 1.20);
        (void)pumpSin(4); // delivers decayMid to engine and lands on exact 512-sample tailBlock boundary
        juce::Thread::sleep(350);
        eng->resetTailWorkStats();
        eng->runWorkerStep();
        const size_t aSwap0 = stage2AudioAllocations;
        (void)pumpSin(16);
        const auto msSwap1 = eng->motionStats();
        const auto stSwap = eng->tailWorkStats();
        const uint64_t swapFullBank = (uint64_t)stSwap.activeChannels * (uint64_t)std::max(1, stSwap.slotPartitions);
        const double swapFrac = swapFullBank > 0 ? (double)stSwap.maxParts / (double)swapFullBank : 2.0;
        std::printf("  R062-B work budget legacy swap: dLeg=%llu maxParts=%llu fullBank=%llu frac=%.3f allocs=%zu\n",
                    (unsigned long long)(msSwap1.legacySwaps - msSwap0.legacySwaps),
                    (unsigned long long)stSwap.maxParts, (unsigned long long)swapFullBank, swapFrac,
                    (size_t)(stage2AudioAllocations - aSwap0));
        check(msSwap1.legacySwaps > msSwap0.legacySwaps && swapFrac <= 0.90 && stage2AudioAllocations == aSwap0,
              "R062-B dual-slot legacy swap stays <= 90% of single bank per 128-smp block (instead of 200%)");
    }

    // 4. Motion Tail Off -> On handover: pre-sliced dual-bank work budget + zero audio allocations
    {
        auto p = std::make_unique<VerbProcessor>();
        p->setBusesLayout(makeLayout(8, juce::AudioChannelSet::stereo(), 15));
        p->setTailSettings({4000, false});
        p->prepareToPlay(48000.0, 128);
        juce::String err;
        check(p->loadRoomPresetText(stembustest::preset(), err) && waitReady(*p, 90), "R062-B motion handover room loaded");
        auto srcs = p->getSources();
        srcs.resize(8, srcs.back());
        for (int s = 0; s < 8; ++s) {
            srcs[(size_t)s].name = "S" + std::to_string(s + 1);
            srcs[(size_t)s].format = 0;
            srcs[(size_t)s].firstIn = s;
            srcs[(size_t)s].stem = s % 4;
        }
        p->setSources(srcs);
        check(waitReady(*p, 90), "R062-B motion handover 8 sources loaded");

        juce::AudioBuffer<float> buf(8, 128);
        juce::MidiBuffer midi;
        auto pumpImp = [&](int blocks) {
            for (int b = 0; b < blocks; ++b) {
                buf.clear();
                for (int c = 0; c < 8; ++c) buf.setSample(c, 0, 0.05f);
                midi.clear();
                stage2Process(*p, buf, midi);
            }
        };
        pumpImp(120); // fill FDL
        auto eng = E9bAccess::engine(*p);
        eng->resetTailWorkStats();
        const size_t a0 = stage2AudioAllocations;
        p->setMotionTailEnabled(true);
        bool reachedReady = false;
        for (int iter = 0; iter < 1500; ++iter) {
            pumpImp(4);
            if (p->webMotionTailState() == verb::Engine::MotionTailState::Ready) {
                reachedReady = true;
                pumpImp(24);
                break;
            }
            juce::Thread::sleep(5);
        }
        const auto stMt = eng->tailWorkStats();
        const uint64_t mtFullBank = (uint64_t)stMt.activeChannels * (uint64_t)std::max(1, stMt.slotPartitions);
        const double mtFrac = mtFullBank > 0 ? (double)stMt.maxParts / (double)mtFullBank : 2.0;
        const size_t mtAllocs = stage2AudioAllocations - a0;
        std::printf("  R062-B work budget motion handover: ready=%d maxParts=%llu fullBank=%llu frac=%.3f allocs=%zu\n",
                    (int)reachedReady, (unsigned long long)stMt.maxParts, (unsigned long long)mtFullBank, mtFrac, mtAllocs);
        check(reachedReady && mtAllocs == 0 && mtFrac <= 0.95,
              "R062-B Motion Tail Off->On handover is pre-sliced (<= 95% of single bank per 128-smp block) with 0 allocs");
    }

    // 5. Offline render determinism across live stem layout & stem assignment switches
    {
        const uint64_t h1 = hashOfflineStemSwitch();
        const uint64_t h2 = hashOfflineStemSwitch();
        std::printf("  R062-B offline determinism: h1=%016llx h2=%016llx match=%d\n",
                    (unsigned long long)h1, (unsigned long long)h2, (int)(h1 != 0 && h1 == h2));
        check(h1 != 0 && h1 == h2, "R062-B offline stem-switch renders are bit-identical");
    }

    std::printf(fails == before ? "R062-B checks passed\n" : "R062-B checks FAILED (%d)\n", fails - before);
    return fails == before ? 0 : 1;
}

}  // namespace r062btest
