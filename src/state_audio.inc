    bool stateTailTransitioning() const noexcept {
        return motionAudio || motionActive >= 0 || motionIncoming >= 0 || gcount < motionNeutralUntil;
    }

    bool stateLegacyTransitioning() const noexcept {
        if (shared && (transState.load(std::memory_order_acquire) != 0 || sharedBusy.load(std::memory_order_acquire))) return true;
        for (int i = 0; i < (shared ? R : S); ++i) {
            const auto& t = motionConv(i);
            if (t.hoSlot >= 0 || t.longN > 0 || t.prePendingSlot >= 0 || t.pending.load(std::memory_order_acquire) >= 0
                || t.workerBusy.load(std::memory_order_acquire)) return true;
        }
        return false;
    }

    static std::array<int, 2> stateBlockKeys(const StateWeights& current, const StateWeights& target,
                                             unsigned ready, bool canMix) noexcept {
        int a = current.selected, b = a;
        for (int key = 0; key < kMaxStateKeys; ++key)
            if (key != a && current.w[(size_t)key] > 0.f) b = key;
        if (a == b && target.w[(size_t)a] != 1.f) {
            if (!canMix) b = 0;
            else if (target.w[(size_t)a] > 0.f) {
                for (int key = 0; key < kMaxStateKeys; ++key)
                    if (key != a && target.w[(size_t)key] > 0.f) b = key;
            } else {
                b = a + (target.selected > a ? 1 : -1);
                if (!(ready & (1u << b))) b = target.selected;
            }
        }
        return {{std::min(a, b), std::max(a, b)}};
    }

    void beginStateTailBlock(StateBank& bank, double x, const StateWeights& target, unsigned ready) noexcept {
        const bool keepCollapse = stateMixAllowed && bank.collapseRequest.load(std::memory_order_relaxed) == x;
        if (stateCollapsed && (!keepCollapse || stateCollapsed->x != x))
            bank.retiredCollapse.store(std::exchange(stateCollapsed, nullptr), std::memory_order_release);
        if (!stateCollapsed) {
            if (auto* fresh = bank.pendingCollapse.exchange(nullptr, std::memory_order_acq_rel)) {
                if (keepCollapse && fresh->x == x) stateCollapsed = fresh;
                else bank.retiredCollapse.store(fresh, std::memory_order_release);
            }
        }
        const auto keys = stateBlockKeys(stateRawWeights, target, ready, stateMixAllowed);
        stateKeyA = keys[0];
        stateKeyB = keys[1];
        if (stateCollapsed) stateFrom = stateTo = &stateCollapsed->tail;
        else {
            stateFrom = stateKeyTail(bank, stateKeyA);
            stateTo = stateKeyTail(bank, stateKeyB);
        }
    }

    StateTailPair stateTailPairAtCurrentWeights(const StateBank& bank) const noexcept {
        const auto keys = stateBlockKeys(stateRawWeights, stateRawWeights, bank.ready.load(std::memory_order_relaxed), true);
        StateTailPair pair;
        pair.first = stateKeyTail(bank, keys[0]);
        if (keys[0] != keys[1]) {
            pair.second = stateKeyTail(bank, keys[1]);
            const float rho = keys[1] == keys[0] + 1 ? bank.correlation[(size_t)keys[0]] : 1.f;
            pair.gains = statePairGains(stateRawWeights.w[(size_t)keys[1]], rho);
        }
        return pair;
    }

    void updateStateTailControl() noexcept {
        const int offset = (int)(gcount % B);
        if (!audioStateBank) {
            if (offset != 0 || wd->sc.stateAxes.empty()) return;
            audioStateBank = pendingStateBank.exchange(nullptr, std::memory_order_acq_rel);
            if (!audioStateBank) return;
        }
        auto& bank = *audioStateBank;
        if (audioStateReplacement) return;
        retireAudioStateBank = bank.world->serial != wd->serial || !stateBankCurrent(bank);
        const bool canMix = !retireAudioStateBank && !stateTailTransitioning();
        stateMixAllowed = canMix && (offset == 0 || stateMixAllowed);
        if (offset == 0 && stateMixAllowed && pendingStateReplacement.load(std::memory_order_acquire)
            && !stateLegacyTransitioning()) {
            if (auto* replacement = pendingStateReplacement.exchange(nullptr, std::memory_order_acq_rel)) {
                audioStateReplacement = replacement;
                stateFadeFrom = stateTailPairAtCurrentWeights(bank);
                stateFadeTo = stateTailPairAtCurrentWeights(*replacement);
                return;
            }
        }
        const double x = statePosition.load(std::memory_order_relaxed);
        const auto ready = bank.ready.load(std::memory_order_acquire);
        const auto& axis = bank.world->sc.stateAxes.front();
        const StateWeights target = stateMixAllowed ? mixStateWeights(axis, x, ready) : StateWeights{};
        if (offset == 0) beginStateTailBlock(bank, x, target, ready);

        bool settled = false;
        if (stateKeyA != stateKeyB) {
            // If x crosses the end of this pair before the next FFT block, finish at the common key.
            float aim = 0.f;
            for (int key = stateKeyB; key < kMaxStateKeys; ++key) aim += target.w[(size_t)key];
            const auto mask = (1u << stateKeyA) | (1u << stateKeyB);
            const float rho = stateKeyB == stateKeyA + 1 && (ready & mask) == mask
                ? bank.correlation[(size_t)stateKeyA] : 1.f;
            const float previous = stateRawWeights.w[(size_t)stateKeyB];
            const float step = stateMixAllowed ? (float)cfg.ctrlInterval / B : 1.f;
            const float next = stateCollapsed ? previous : std::clamp(aim, previous - step, previous + step);
            stateGainsStart = statePairGains(previous, rho);
            stateGainsEnd = statePairGains(next, rho);
            stateRawWeights.w[(size_t)stateKeyA] = 1.f - next;
            stateRawWeights.w[(size_t)stateKeyB] = next;
            stateRawWeights.selected = next > .5f ? stateKeyB : stateKeyA;
            settled = stateMixAllowed && previous == aim && next > 0.f && next < 1.f
                && target.w[(size_t)stateKeyA] > 0.f && target.w[(size_t)stateKeyB] > 0.f
                && (stateCollapsed || stateFrom != stateTo);
            if (stateFrom != stateTo) {
                const auto start = stateGainsStart;
                const auto end = stateGainsEnd;
                const float inv = 1.f / cfg.ctrlInterval;
                for (int i = 0; i < cfg.ctrlInterval; ++i) {
                    const float u = (i + 1) * inv;
                    stateBlockGains[(size_t)offset + i] = {{start[0] + u * (end[0] - start[0]), start[1] + u * (end[1] - start[1])}};
                }
            }
        } else {
            stateGainsStart = stateGainsEnd = {{1.f, 0.f}};
        }

        if (!settled || x != stateHeldX) {
            stateHeldX = settled ? x : -1.;
            stateHeldSince = gcount;
        }
        const double request = settled && gcount - stateHeldSince >= (uint64_t)std::ceil(.1 * sr) ? x : -1.;
        if (bank.collapseRequest.load(std::memory_order_relaxed) != request)
            bank.collapseRequest.store(request, std::memory_order_release);
    }

    void updateStateFeed() noexcept {
        if (audioStateReplacement) {
            const auto gainAt = [&](const StateTailPair& pair, size_t i) {
                const auto g1 = pair.first ? pair.first->gain[i] : lateGuse[i];
                if (pair.gains[1] == 0.f) return g1;
                const auto g2 = pair.second ? pair.second->gain[i] : lateGuse[i];
                return pair.gains[0] * g1 + pair.gains[1] * g2;
            };
            stateFeedMoving = stateFadeFrom.first || stateFadeFrom.second || stateFadeTo.first || stateFadeTo.second;
            stateFeed = stateFeedMoving ? stateFeedRamp.data() : nullptr;
            if (stateFeedMoving) {
                const float offset = (float)(gcount % B);
                for (size_t i = 0; i < stateFeedRamp.size(); ++i) {
                    const auto first = gainAt(stateFadeFrom, i);
                    stateFeedDelta[i] = (gainAt(stateFadeTo, i) - first) / B;
                    stateFeedRamp[i] = first + offset * stateFeedDelta[i];
                }
            }
            return;
        }
        const auto* a = stateKeyTail(*audioStateBank, stateKeyA);
        const auto* b = stateKeyTail(*audioStateBank, stateKeyB);
        stateFeedMoving = false;
        const auto gA = a ? a->gain.data() : lateGuse.data();
        const auto gB = b ? b->gain.data() : lateGuse.data();
        if (a == b || (stateGainsStart[0] == 1.f && stateGainsEnd[0] == 1.f)) {
            stateFeed = a ? gA : nullptr;
        } else if (stateGainsStart[1] == 1.f && stateGainsEnd[1] == 1.f) {
            stateFeed = b ? gB : nullptr;
        } else {
            stateFeedMoving = stateGainsStart != stateGainsEnd;
            const float dA = (stateGainsEnd[0] - stateGainsStart[0]) / cfg.ctrlInterval;
            const float dB = (stateGainsEnd[1] - stateGainsStart[1]) / cfg.ctrlInterval;
            for (size_t i = 0; i < stateFeedRamp.size(); ++i) {
                stateFeedRamp[i] = stateGainsStart[0] * gA[i] + stateGainsStart[1] * gB[i];
                if (stateFeedMoving) stateFeedDelta[i] = dA * gA[i] + dB * gB[i];
            }
            stateFeed = stateFeedRamp.data();
        }
    }

    void accumulateStateFeedRamp(const float* gain, const float* delta, const float* ring,
                                 float* out, int phase, int count) const noexcept {
        int j = 0;
       #if VERB_REQUIRE_AVX2
        const size_t first = (size_t)gcount & ringMask;
        if (first + (size_t)count <= ringMask + 1) {
            const auto start = _mm256_loadu_ps(gain);
            const auto step = _mm256_loadu_ps(delta);
            const float* in = ring + first * 8;
            for (; j + 4 <= count; j += 4, in += 32) {
                const auto fed = [&](int n) {
                    const auto scale = _mm256_fmadd_ps(step, _mm256_set1_ps((float)(phase + j + n + 1)), start);
                    return _mm256_mul_ps(scale, _mm256_loadu_ps(in + n * 8));
                };
                const auto p01 = _mm256_hadd_ps(fed(0), fed(1));
                const auto p23 = _mm256_hadd_ps(fed(2), fed(3));
                const auto sum = _mm256_hadd_ps(p01, p23);
                const auto sum4 = _mm_add_ps(_mm256_castps256_ps128(sum), _mm256_extractf128_ps(sum, 1));
                _mm_storeu_ps(out + j, _mm_add_ps(_mm_loadu_ps(out + j), sum4));
            }
        }
       #endif
        for (; j < count; ++j) {
            const float* in = ring + (((size_t)(gcount + j)) & ringMask) * 8;
            const float u = (float)(phase + j + 1);
            float v = 0.f;
            for (int b = 0; b < NB; ++b) v += (gain[b] + u * delta[b]) * in[b];
            out[j] += v;
        }
    }

    void finishStateTailBlock() noexcept {
        if (audioStateReplacement) {
            auto* old = audioStateBank;
            audioStateBank = std::exchange(audioStateReplacement, nullptr);
            // The two banks share the same early geometry and live pose caches.
            if (audioStateEarly) audioStateBank->pendingEarly.store(nullptr, std::memory_order_relaxed);
            stateFrom = stateTo = nullptr;
            stateCollapsed = nullptr;
            stateFadeFrom = stateFadeTo = {};
            stateFeed = nullptr;
            stateFeedMoving = false;
            stateHeldX = -1.;
            swappedStateBank.store(old, std::memory_order_release);
        }
        auto& bank = *audioStateBank;
        const auto render = !stateMixAllowed || stateLegacyTransitioning() ? StateTailRender::Transition
            : stateCollapsed ? StateTailRender::Collapsed : stateFrom != stateTo ? StateTailRender::Mix : StateTailRender::Key;
        audibleStateRender.store(render, std::memory_order_relaxed);
        const auto& axis = bank.world->sc.stateAxes.front();
        const int key = stateRawWeights.selected;
        audibleStateKey.store(axis.keys[(size_t)key].index, std::memory_order_relaxed);

        size_t samples = 0;
        bool includesBase = false;
        stateFrom = stateTo = nullptr;
        for (int i = stateKeyA; i <= stateKeyB; ++i) {
            if (stateRawWeights.w[(size_t)i] == 0.f) continue;
            if (const auto* tail = stateKeyTail(bank, i)) {
                samples = std::max(samples, tail->samples);
                if (!stateFrom) stateFrom = tail;
                else stateTo = tail;
            } else includesBase = true;
        }
        if (stateCollapsed) stateFrom = stateTo = &stateCollapsed->tail;
        if (samples && includesBase) samples = std::max(samples, (size_t)std::ceil(renderedSeconds.load(std::memory_order_relaxed) * sr));
        audibleStateSamples.store(samples, std::memory_order_relaxed);
        if (retireAudioStateBank && !stateFrom && !stateTo) {
            stateRawWeights = {};
            stateFeed = nullptr;
            stateFeedMoving = false;
            stateHeldX = -1.;
            audibleStateKey.store(0, std::memory_order_relaxed);
            audioStateEarly = nullptr;
            motionEarlyWeights = {};
            motionEarlyKeyA = motionEarlyKeyB = 0;
            retiredStateBank.store(std::exchange(audioStateBank, nullptr), std::memory_order_release);
            retireAudioStateBank = false;
        }
    }
