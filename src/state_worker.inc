    const StateKeyTail* stateKeyTail(const StateBank& bank, int key) const noexcept {
        const auto& tail = bank.keys[(size_t)key];
        return tail.slots.empty() ? nullptr : &tail;
    }

    // Called by the coordinator with irSnapshotMx held and the base publication settled.
    const Slot& stateWorkerSpectrum(const StateBank& bank, int key, int voice) const noexcept {
        if (const auto* tail = stateKeyTail(bank, key)) return tail->slots[(size_t)voice].spectrum();
        const auto& conv = motionConv(voice);
        return conv.slot[conv.curAtomic.load(std::memory_order_acquire)].spectrum();
    }

    template<class Spectra>
    float tailSpectrumCorrelation(Spectra spectra) const {
        double aa = 0., bb = 0., ab = 0.;
        for (int voice = 0; voice < (shared ? R : S); ++voice) {
            const auto [a, b] = spectra(voice);
            const auto& conv = motionConv(voice);
            for (int r = 0; r < conv.R; ++r) {
                for (int k = 0; k < std::max(a.partitions, b.partitions); ++k) {
                    const auto offA = ((size_t)r * a.partitions + k) * conv.bins;
                    const auto offB = ((size_t)r * b.partitions + k) * conv.bins;
                    const bool haveA = k < a.partitions, haveB = k < b.partitions;
                    for (int bin = 0; bin <= B; ++bin) {
                        const double edge = bin == 0 || bin == B ? 1. : 2.;
                        const double ar = haveA ? a.re[offA + bin] : 0., ai = haveA ? a.im[offA + bin] : 0.;
                        const double br = haveB ? b.re[offB + bin] : 0., bi = haveB ? b.im[offB + bin] : 0.;
                        aa += edge * (ar * ar + ai * ai);
                        bb += edge * (br * br + bi * bi);
                        ab += edge * (ar * br + ai * bi);
                    }
                }
            }
        }
        return aa > 1e-30 && bb > 1e-30 ? (float)std::clamp(ab / std::sqrt(aa * bb), 0., 1.) : 1.f;
    }

    float stateSpectrumCorrelation(const StateBank& bank, int first, int second) const {
        if (!stateKeyTail(bank, first) && !stateKeyTail(bank, second)) return 1.f;
        return tailSpectrumCorrelation([&](int voice) {
            return std::tie(stateWorkerSpectrum(bank, first, voice), stateWorkerSpectrum(bank, second, voice));
        });
    }

    void publishStateKey(StateBank& bank, int index) {
        const unsigned ready = bank.ready.load(std::memory_order_relaxed);
        const int count = (int)bank.world->sc.stateAxes.front().keys.size();
        {
            std::lock_guard<std::mutex> lock(irSnapshotMx);
            for (int lower = index - 1; lower <= index; ++lower) {
                if (lower < 0 || lower + 1 >= count) continue;
                const int neighbor = lower == index ? lower + 1 : lower;
                if (ready & (1u << neighbor))
                    bank.correlation[(size_t)lower] = stateSpectrumCorrelation(bank, lower, lower + 1);
            }
        }
        bank.ready.store(ready | (1u << index), std::memory_order_release);
    }

    std::unique_ptr<CollapsedStateTail> buildStateCollapse(StateBank& bank, double x) {
        const auto& axis = bank.world->sc.stateAxes.front();
        const auto pair = evaluateStateAxis(axis, x);
        const unsigned both = (1u << pair.keyA) | (1u << pair.keyB);
        if (pair.keyB != pair.keyA + 1 || pair.weightA == 0. || pair.weightB == 0.
            || (bank.ready.load(std::memory_order_acquire) & both) != both) return {};
        const auto gain = statePairGains((float)pair.weightB, bank.correlation[(size_t)pair.keyA]);
        const int voices = shared ? R : S;
        const auto expired = [&] {
            return !running || !stateBankCurrent(bank) || bank.collapseRequest.load(std::memory_order_acquire) != x;
        };
        std::lock_guard<std::mutex> lock(irSnapshotMx);
        size_t bytes = sizeof(CollapsedStateTail) + (size_t)voices * sizeof(Slot);
        for (int v = 0; v < voices; ++v) {
            const auto& conv = motionConv(v);
            const auto& a = stateWorkerSpectrum(bank, pair.keyA, v);
            const auto& b = stateWorkerSpectrum(bank, pair.keyB, v);
            bytes += 2 * sizeof(float) * (size_t)conv.R * std::max(a.partitions, b.partitions) * conv.bins;
        }
        if (bytes > kStateBankMemoryBudget - bank.bytes || expired()) return {};
        if (bytes > kStateBankMemoryBudget - bank.bytes - bank.earlyBytes) {
            disableStateEarly(bank);
            return {};
        }
        auto result = std::make_unique<CollapsedStateTail>();
        result->x = x;
        result->tail.slots.resize((size_t)voices);
        result->bytes = sizeof(CollapsedStateTail) + result->tail.slots.capacity() * sizeof(Slot);
        for (int v = 0; v < voices; ++v) {
            const auto& conv = motionConv(v);
            const auto& a = stateWorkerSpectrum(bank, pair.keyA, v);
            const auto& b = stateWorkerSpectrum(bank, pair.keyB, v);
            auto& dst = result->tail.slots[(size_t)v];
            dst.partitions = std::max(a.partitions, b.partitions);
            dst.samples = std::max(a.samples, b.samples);
            dst.re.resize((size_t)conv.R * dst.partitions * conv.bins);
            dst.im.resize(dst.re.size());
            for (int r = 0; r < conv.R; ++r) {
                for (int k = 0; k < dst.partitions; ++k) {
                    if (expired()) return {};
                    const size_t to = ((size_t)r * dst.partitions + k) * conv.bins;
                    const size_t offA = ((size_t)r * a.partitions + k) * conv.bins;
                    const size_t offB = ((size_t)r * b.partitions + k) * conv.bins;
                    const bool haveA = k < a.partitions, haveB = k < b.partitions;
                    for (int bin = 0; bin < conv.bins; ++bin) {
                        dst.re[to + bin] = (haveA ? gain[0] * a.re[offA + bin] : 0.f) + (haveB ? gain[1] * b.re[offB + bin] : 0.f);
                        dst.im[to + bin] = (haveA ? gain[0] * a.im[offA + bin] : 0.f) + (haveB ? gain[1] * b.im[offB + bin] : 0.f);
                    }
                }
            }
            result->tail.samples = std::max(result->tail.samples, dst.samples);
            result->bytes += (dst.re.capacity() + dst.im.capacity()) * sizeof(float);
        }
        if (result->bytes > kStateBankMemoryBudget - bank.bytes - bank.earlyBytes || expired()) return {};
        return result;
    }

    size_t stateBankBytes(const StateBank& bank) const noexcept {
        return bank.bytes + bank.earlyBytes + (bank.collapse ? bank.collapse->bytes : 0u);
    }

    bool updateStateCollapse(StateBank& bank) {
        const size_t before = stateBankBytes(bank);
        if (bank.motion & 1) return false;
        const double x = bank.collapseRequest.load(std::memory_order_acquire);
        if (bank.retiredCollapse.exchange(nullptr, std::memory_order_acq_rel)) bank.collapse.reset();
        if (bank.collapse && bank.collapse->x != x && bank.pendingCollapse.exchange(nullptr, std::memory_order_acq_rel))
            bank.collapse.reset();
        if (x < 0. || x != bank.rejectedCollapse) bank.rejectedCollapse = -1.;
        if (!bank.collapse && x >= 0. && x != bank.rejectedCollapse
            && stateBaseReady(bank.world->serial, bank.quality, bank.motion)) {
            try { bank.collapse = buildStateCollapse(bank, x); }
            catch (const std::bad_alloc&) {} // keep playing the two original spectra
            if (bank.collapse) bank.pendingCollapse.store(bank.collapse.get(), std::memory_order_release);
            else if (!bank.earlyDisabled.load(std::memory_order_relaxed) || !bank.early)
                if (bank.collapseRequest.load(std::memory_order_acquire) == x) bank.rejectedCollapse = x;
        }
        return before != stateBankBytes(bank);
    }
