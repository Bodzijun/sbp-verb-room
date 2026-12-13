    StateEarlyBank* currentStateEarly() noexcept {
        if (!audioStateBank || retireAudioStateBank || audioStateBank->world->serial != wd->serial) return nullptr;
        auto& bank = *audioStateBank;
        if (bank.earlyDisabled.load(std::memory_order_acquire)) {
            if (audioStateEarly)
                bank.retiredEarly.store(std::exchange(audioStateEarly, nullptr), std::memory_order_release);
            return nullptr;
        }
        if (!audioStateEarly && bank.pendingEarly.load(std::memory_order_acquire))
            audioStateEarly = bank.pendingEarly.exchange(nullptr, std::memory_order_acq_rel);
        return audioStateEarly;
    }

    EarlyStateGains wantedEarlyGains(const StateEarlyBank& early, unsigned ready) noexcept {
        const auto& bank = *audioStateBank;
        int a = stateKeyA, b = stateKeyB;
        auto gains = stateGainsEnd;
        if (motionAudio) {
            const auto& axis = bank.world->sc.stateAxes.front();
            const auto target = mixStateWeights(axis, statePosition.load(std::memory_order_relaxed), ready);
            if (gcount % B == 0) {
                const auto keys = stateBlockKeys(motionEarlyWeights, target, ready, true);
                motionEarlyKeyA = keys[0];
                motionEarlyKeyB = keys[1];
            }
            a = motionEarlyKeyA;
            b = motionEarlyKeyB;
            gains = {{1.f, 0.f}};
            if (a != b) {
                float aim = 0.f;
                for (int k = b; k < kMaxStateKeys; ++k) aim += target.w[(size_t)k];
                const float last = motionEarlyWeights.w[(size_t)b];
                const float step = (float)cfg.ctrlInterval / B;
                const float next = std::clamp(aim, last - step, last + step);
                gains = {{1.f - next, next}};
                motionEarlyWeights.w[(size_t)a] = 1.f - next;
                motionEarlyWeights.w[(size_t)b] = next;
                motionEarlyWeights.selected = next > .5f ? b : a;
            }
        } else if (!stateMixAllowed) {
            return kBaseEarlyGains;
        }
        // Unmodified keys alias the base World, just as their spectra alias
        // the ordinary convolver. Keep the exact unity path for either endpoint.
        EarlyStateGains result{};
        result[(early.worldMask & (1u << a)) ? a : 0] = gains[0];
        if (a != b) result[(early.worldMask & (1u << b)) ? b : 0] += gains[1];
        return result;
    }

    static unsigned earlyKeyMask(const EarlyStateGains& gains) noexcept {
        unsigned mask = 0;
        for (int k = 0; k < kMaxStateKeys; ++k)
            if (gains[(size_t)k] != 0.f) mask |= 1u << k;
        return mask;
    }

    static int firstEarlyKey(unsigned mask) noexcept {
        for (int k = 0; k < kMaxStateKeys; ++k)
            if (mask & (1u << k)) return k;
        return kMaxStateKeys;
    }

    bool earlyPoseNeedsSolve(const StateEarlyBank& early, int s, unsigned active) const noexcept {
        for (int k = 0; k < kMaxStateKeys; ++k)
            if ((active & (1u << k)) && early.paths[(size_t)k].poseEpoch[(size_t)s] != srcs[s]->earlyEpoch)
                return true;
        return false;
    }

    static void appendWeightedEarly(std::vector<Found>& out, const Found& value,
                                    int key, float gain, float earlyRatio) {
        auto item = value;
        if (item.key == kDiffKey) item.variant = (uint8_t)key;
        const float scale = item.ordinal <= 1 ? gain : gain * earlyRatio;
        if (scale != 1.f)
            for (auto& amp : item.amp) amp *= scale;
        out.push_back(item);
    }

    void mixEarlyLink(StateEarlyBank& bank, int s, size_t link, const EarlyStateGains& gains) {
        auto& out = bank.mixed;
        out.clear();
        const unsigned active = earlyKeyMask(gains);
        const int a = firstEarlyKey(active);
        const int b = firstEarlyKey(active & ~(1u << a));
        const auto& pa = bank.paths[(size_t)a];
        const auto* first = pa.at(link);
        const size_t n = pa.counts[link];
        const float wa = gains[(size_t)a];
        const float ratioA = (float)(earlyG / pa.earlyLevel[(size_t)s]);
        if (b >= kMaxStateKeys) {
            for (size_t i = 0; i < n; ++i) appendWeightedEarly(out, first[i], a, wa, ratioA);
            return;
        }
        const auto& pb = bank.paths[(size_t)b];
        const auto* second = pb.at(link);
        const size_t m = pb.counts[link];
        const float wb = gains[(size_t)b];
        const float ratioB = (float)(earlyG / pb.earlyLevel[(size_t)s]);
        size_t i = 0, j = 0;
        while (i < n || j < m) {
            if (j == m || (i < n && first[i].ordinal < second[j].ordinal)) {
                appendWeightedEarly(out, first[i++], a, wa, ratioA);
            } else if (i == n || second[j].ordinal < first[i].ordinal) {
                appendWeightedEarly(out, second[j++], b, wb, ratioB);
            } else {
                const auto& fa = first[i++];
                const auto& fb = second[j++];
                appendWeightedEarly(out, fa, a, wa, ratioA);
                const bool differentProjection = coincidentOmni && (projectCachedEarly
                    ? fa.arrival.x != fb.arrival.x || fa.arrival.y != fb.arrival.y || fa.arrival.z != fb.arrival.z
                    : std::memcmp(fa.rg, fb.rg, sizeof(fa.rg)) != 0);
                if ((fa.key == kDiffKey && fa.delay != fb.delay) || differentProjection) {
                    if (fa.key != kDiffKey) out.back().variant = (uint8_t)(a + 1);
                    appendWeightedEarly(out, fb, b, wb, ratioB);
                    if (fb.key != kDiffKey) out.back().variant = (uint8_t)(b + 1);
                } else {
                    const float scale = fb.ordinal <= 1 ? wb : wb * ratioB;
                    for (int band = 0; band < NB; ++band) out.back().amp[band] += scale * fb.amp[band];
                }
            }
        }
    }

    DirectOcclusionPoint stateEarlyOcclusion(const StateEarlyBank& bank, int s, int receivers,
                                              const EarlyStateGains& gains) const noexcept {
        double sum = 0.;
        for (int r = 0; r < receivers; ++r) {
            if (!occlusionIndependent[(size_t)r]) continue;
            const size_t link = (size_t)s * receivers + r;
            float amplitude = 0.f;
            for (int k = 0; k < kMaxStateKeys; ++k)
                if (gains[(size_t)k] != 0.f)
                    amplitude += gains[(size_t)k] * bank.paths[(size_t)k].directTransmission[link];
            sum += directEnergy(amplitude);
        }
        return {sum, occlusionReceiverCount, occlusionReceiverCount > 0};
    }

    void applyStateEarlySource(StateEarlyBank& bank, int s, int receivers, const EarlyStateGains& gains,
                               bool jumpNow, int fadePeriods, int glideLen, DirectOcclusionPoint* tracked) {
        for (int r = 0; r < receivers; ++r) {
            mixEarlyLink(bank, s, (size_t)s * receivers + r, gains);
            if (projectCachedEarly)
                for (auto& path : bank.mixed) evalCoincidentRg(path.arrival, path.rg);
            applyEarlyPaths(s, r, jumpNow, fadePeriods, glideLen, bank.mixed);
        }
        if (tracked) *tracked = stateEarlyOcclusion(bank, s, receivers, gains);
        srcs[s]->stateEarlyApplied = gains;
    }

    void solveStateEarlySource(StateEarlyBank& bank, int s, int receivers, const Transducer& source,
                               unsigned solveMask, const EarlyStateGains& gains, bool jumpNow, int fadePeriods,
                               int glideLen, DirectOcclusionPoint* tracked) {
        bool pending = false;
        for (int k = 0; k < kMaxStateKeys; ++k) {
            if (!(solveMask & (1u << k))) continue;
            earlySolve = k == 0 ? &baseEarlySolve : &bank.keys[(size_t)k]->solve;
            auto& paths = bank.paths[(size_t)k];
            diffPendingNow = false;
            for (int r = 0; r < receivers; ++r) {
                const size_t link = (size_t)s * receivers + r;
                auto* direct = &paths.directTransmission[link];
                if (source.directivityView) findEarlyPaths<true>(s, r, source, nullptr, direct);
                else findEarlyPaths<false>(s, r, source, nullptr, direct);
                paths.store(link, found);
            }
            paths.earlyLevel[(size_t)s] = earlyG;
            paths.poseEpoch[(size_t)s] = srcs[s]->earlyEpoch;
            if (diffPendingNow) bank.settledMasks[(size_t)s] &= ~(1u << k);
            else bank.settledMasks[(size_t)s] |= 1u << k;
            pending |= diffPendingNow;
        }
        diffPendingNow = pending;
        earlySolve = &baseEarlySolve;
        bank.pathMasks[(size_t)s] |= solveMask;
        applyStateEarlySource(bank, s, receivers, gains, jumpNow, fadePeriods, glideLen, tracked);
    }

    int64_t finishEarlySolveJobs(StateEarlyBank* bank, unsigned searched) {
        int64_t softTotal = baseEarlySolve.spent;
        int count = 1;
        if (bank) for (int k = 1; k < kMaxStateKeys; ++k) {
            if (!(searched & (1u << k))) continue;
            softTotal += bank->keys[(size_t)k]->solve.spent;
            ++count;
        }
        int64_t remaining = std::max<int64_t>(0, diffBudget - softTotal);
        for (int k = 0; k < kMaxStateKeys; ++k) {
            if (!(searched & (1u << k))) continue;
            earlySolve = k == 0 ? &baseEarlySolve : &bank->keys[(size_t)k]->solve;
            remaining = std::max<int64_t>(0, remaining - runDiffractionJobs(remaining / count--));
            earlySolve->cursor = earlySolve->deferred ? earlySolve->next : 0;
            earlySolve->deferred = false;
            earlySolve->spent = 0;
        }
        earlySolve = &baseEarlySolve;
        return softTotal;
    }
