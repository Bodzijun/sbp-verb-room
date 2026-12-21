    void writeMotionPairGains(std::vector<std::array<float, 2>>& block, int offset,
                              float previous, float next, float rho) const noexcept {
        const auto start = statePairGains(previous, rho);
        const auto end = statePairGains(next, rho);
        for (int i = 0; i < cfg.ctrlInterval; ++i) {
            const float u = (float)(i + 1) / cfg.ctrlInterval;
            block[(size_t)(offset + i)] = {
                start[0] + u * (end[0] - start[0]), start[1] + u * (end[1] - start[1])
            };
        }
    }

    void motionStateControl() noexcept {
        for (int bank : {motionActive, motionIncoming}) {
            auto* set = motionState(bank);
            if (!set) continue;
            const double x = leaveMotionState ? 0. : statePosition.load(std::memory_order_relaxed);
            const auto target = mixStateWeights(set->world->sc.stateAxes.front(), x, set->ready);
            const auto offset = (int)(gcount % B);
            if (offset == 0) set->pair = stateBlockKeys(set->weights, target, set->ready, true);
            const auto [a, b] = set->pair;
            if (a == b) {
                set->heldX = -1.;
                continue;
            }
            float aim = 0.f;
            for (int k = b; k < kMaxStateKeys; ++k) aim += target.w[(size_t)k];
            const float previous = set->weights.w[(size_t)b];
            const float step = (float)cfg.ctrlInterval / B;
            const float next = std::clamp(aim, previous - step, previous + step);
            set->weights.w[(size_t)a] = 1.f - next;
            set->weights.w[(size_t)b] = next;
            set->weights.selected = next > .5f ? b : a;
            const bool equivalent = set->keys[(size_t)a].get() == set->keys[(size_t)b].get();
            if (equivalent) {
                // Both keys refer to exactly the same spectra, feed, grid and EQ.
                if (previous != aim || next <= 0.f || next >= 1.f) set->heldX = -1.;
                else if (x != set->heldX) {
                    set->heldX = x;
                    set->heldSince = gcount;
                }
                continue;
            }
            const float rho = b == a + 1 ? set->correlation[(size_t)a] : 1.f;
            writeMotionPairGains(set->blockGains, offset, previous, next, rho);
            if (auto* anchors = set->anchors.get()) {
                for (int anchor = 1; anchor < anchors->layout.poseCount; ++anchor) {
                    const size_t i = (size_t)anchor - 1;
                    const float localRho = b == a + 1 ? anchors->keyCorrelation[i][(size_t)a] : 1.f;
                    writeMotionPairGains(anchors->keyGains[i], offset, previous, next, localRho);
                }
            }
        }
    }

    void motionAnchorControl(MotionStateSet& set, Vec3 listener) noexcept {
        auto& anchors = *set.anchors;
        if (anchors.position < 0.f || anchors.lastListener.x != listener.x ||
            anchors.lastListener.y != listener.y || anchors.lastListener.z != listener.z) {
            anchors.lastListener = listener;
            anchors.target = anchors.layout.sample(listener);
        }
        float target = leaveMotionState ? 0.f : anchors.handoverPose >= 0.f ? anchors.handoverPose : anchors.target.position;
        const float exact = std::round(target);
        if (std::abs(target - exact) < 1e-5f) target = exact;
        const int offset = (int)(gcount % B);
        if (anchors.position < 0.f) anchors.position = target;
        const float previous = anchors.position;
        if (offset == 0) {
            const int lower = (int)previous;
            if (previous == lower && target == previous) anchors.pair = {{lower, lower}};
            else if (previous == lower && target < previous) anchors.pair = {{lower - 1, lower}};
            else anchors.pair = {{lower, lower + 1}};
        }
        const auto [a, b] = anchors.pair;
        if (a == b) return;
        const float step = (float)(cfg.ctrlInterval / (.05 * sr));
        const float aim = std::clamp(target, (float)a, (float)b);
        const float next = std::clamp(aim, previous - step, previous + step);
        anchors.position = next;
        const auto& correlation = anchors.anchorCorrelation[(size_t)a];
        float rho = 0.f;
        for (size_t k = 0; k < correlation.size(); ++k) rho += correlation[k] * set.weights.w[k];
        writeMotionPairGains(anchors.gains, offset, previous - a, next - a, std::clamp(rho, 0.f, 1.f));
    }

    MotionStateKey* motionAnchorKey(const MotionStateSet& set, int anchor, int key) const noexcept {
        if (anchor == 0) return set.keys[(size_t)key].get();
        const auto& keys = set.anchors->keys[(size_t)anchor - 1];
        return keys[key] ? keys[key].get() : keys[0].get();
    }

    void finishMotionStateBlock() noexcept {
        const auto* set = motionState(motionActive);
        const int key = set ? set->weights.selected : 0;
        audibleStateKey.store(set ? set->world->sc.stateAxes.front().keys[(size_t)key].index : 0,
                              std::memory_order_relaxed);
        StateTailRender render = StateTailRender::Key;
        size_t samples = 0;
        if (motionIncoming >= 0 || leaveMotionState) render = StateTailRender::Transition;
        else if (set) {
            const auto [a, b] = set->pair;
            if (set->keys[(size_t)a].get() != set->keys[(size_t)b].get()) render = StateTailRender::Mix;
            else if (set->heldX >= 0. && gcount - set->heldSince >= (uint64_t)std::ceil(.1 * sr))
                render = StateTailRender::Collapsed;
            for (int k : set->pair) {
                if (!set->weights.w[(size_t)k]) continue;
                const auto& photo = set->keys[(size_t)k];
                const auto length = photo ? photo->tail.samples : motionPhotos[motionActive].samples;
                samples = std::max(samples, length);
            }
            if (set->anchors) {
                samples = 0;
                for (int anchor : set->anchors->pair) {
                    for (int k : set->pair) {
                        if (set->weights.w[(size_t)k] == 0.f) continue;
                        const auto* photo = motionAnchorKey(*set, anchor, k);
                        samples = std::max(samples, photo ? photo->tail.samples : motionPhotos[motionActive].samples);
                    }
                }
                if (render == StateTailRender::Key && set->anchors->pair[0] != set->anchors->pair[1])
                    render = StateTailRender::Mix;
            }
        }
        audibleStateSamples.store(samples, std::memory_order_relaxed);
        audibleStateRender.store(render, std::memory_order_relaxed);
    }

    template<class Action>
    void forMotionStateKeys(int bank, Action action) {
        if (auto* state = motionState(bank)) {
            for (auto& key : state->keys)
                if (key) action(*key);
            if (state->anchors)
                for (auto& room : state->anchors->keys)
                    for (auto& key : room)
                        if (key) action(*key);
        }
    }

    void motionStateSharedInput(const TailConv& t, const std::vector<int>& sources, int active, int incoming,
                                int ph, int n, bool frozen, const float* fade) noexcept {
        const int row = t.group * R + t.bakeSource;
        const size_t offset = gcount % B;
        const auto feed = [&](MotionStateKey& key, bool fresh) {
            auto& input = key.lanes[(size_t)row].input;
            if (input.empty()) return;
            auto* out = input.data() + offset;
            if (frozen || (fade && fade[0] == 1.f && !fresh)) {
                std::fill_n(out, n, 0.f);
                return;
            }
            motionSharedFeed(t.bakeSource, sources, ph, n, key.photo.feed, &key.gains, out);
            if (incoming < 0) return;
            for (int j = 0; j < n; ++j) {
                const float w = fade ? fade[j] : motionInputWeight(t, j);
                out[j] *= fresh ? w : 1.f - w;
            }
        };
        forMotionStateKeys(active, [&](MotionStateKey& key) { feed(key, false); });
        VERB_PHASE_SCOPE(true, Input, InputNew);
        forMotionStateKeys(incoming, [&](MotionStateKey& key) { feed(key, true); });
    }

    void appendMotionStateHistory(int row) {
        VERB_PHASE_SCOPE(false, BlockFft, BlockFftNew);
        const auto append = [&](MotionStateKey& key) {
            auto& lane = key.lanes[(size_t)row];
            if (lane.nonzero.empty()) return;
            const size_t bins = (size_t)((B + 16) & ~15);
            lane.head = (lane.head + 1) % (int)lane.nonzero.size();
            lane.nonzero[(size_t)lane.head] = blockHasSignal(lane.prev.data(), lane.input.data(), B);
            if (!lane.nonzero[(size_t)lane.head]) VERB_PHASE_COUNT(LaneFftSkipped);
            if (lane.nonzero[(size_t)lane.head]) {
                VERB_PHASE_COUNT(LaneFft);
                for (int i = 0; i < B; ++i) {
                    fftBuf[i] = {lane.prev[(size_t)i], 0.f};
                    fftBuf[B + i] = {lane.input[(size_t)i], 0.f};
                }
                fft.run(fftBuf.data(), false);
                const size_t offset = (size_t)lane.head * bins;
                for (int b = 0; b <= B; ++b) {
                    lane.re[offset + b] = fftBuf[b].re;
                    lane.im[offset + b] = fftBuf[b].im;
                }
            }
            std::copy(lane.input.begin(), lane.input.end(), lane.prev.begin());
        };
        forMotionStateKeys(motionActive, append);
        VERB_PHASE_SCOPE(true, BlockFft, BlockFftNew);
        forMotionStateKeys(motionIncoming, append);
    }

    struct MotionRenderView {
        const Slot& slot;
        const MotionGains& gains;
        const float* re;
        const float* im;
        const uint8_t* nz;
        int head, parts;
        std::vector<float>& preRe;
        std::vector<float>& preIm;
        int* split;
        int& slices;
    };

    MotionRenderView motionRenderView(TailConv& t, int row, int bank, MotionStateKey* key, bool fresh) noexcept {
        auto* lane = key ? &key->lanes[(size_t)row] : nullptr;
        const bool separate = shared && lane;
        const bool clean = !shared && t.hoSlot < 0 && t.cleanSynced.load(std::memory_order_relaxed) < t.P;
        return {
            lane ? (shared ? lane->projection : key->tail.slots[(size_t)row]) : t.slot[fresh ? t.hoSlot : t.cur],
            key ? key->gains : motionGains[bank],
            separate ? lane->re.data() : fresh ? t.freshRe.data() : clean ? t.cleanRe.data() : t.fdlRe.data(),
            separate ? lane->im.data() : fresh ? t.freshIm.data() : clean ? t.cleanIm.data() : t.fdlIm.data(),
            separate ? lane->nonzero.data() : fresh ? t.freshNz.data() : clean ? t.cleanNz.data() : t.fdlNz.data(),
            separate ? lane->head : t.head, separate ? (int)lane->nonzero.size() : t.P,
            lane ? lane->preRe : fresh ? t.motionFreshPreRe : t.motionPreRe,
            lane ? lane->preIm : fresh ? t.motionFreshPreIm : t.motionPreIm,
            lane ? lane->split : fresh ? t.motionFreshSplit : t.motionSplit,
            lane ? lane->slices : fresh ? t.motionIncomingSlices : t.motionSlices
        };
    }

    std::array<MotionStateKey*, 2> motionBlockKeys(int bank, int anchor = 0) const noexcept {
        const auto* state = motionState(bank);
        if (!state) return {};
        const auto [a, b] = state->pair;
        return {{motionAnchorKey(*state, anchor, a), motionAnchorKey(*state, anchor, b)}};
    }

    void motionStateSlice(TailConv& t, int row, int q) {
        if (!shared && t.hoSlot < 0 && t.cleanSynced.load(std::memory_order_relaxed) < t.P) return;
        const auto slice = [&](int bank, bool fresh) {
            if (shared && t.bakeSource >= motionPhotos[bank].tailChannels(R)) return;
            const int channels = shared ? t.R : motionPhotos[bank].tailChannels(t.R);
            const auto accumulate = [&](MotionStateKey* key) {
                auto v = motionRenderView(t, row, bank, key, fresh);
                if (q && v.slices != q) return;
                const int head = (v.head + 1) % v.parts;
                if (q == 0) {
                    computeActiveSplits(v.slot.partitions, v.parts, head, v.nz, v.split, kKeyLaneShares);
                    std::fill(v.preRe.begin(), v.preRe.end(), 0.f);
                    std::fill(v.preIm.begin(), v.preIm.end(), 0.f);
                }
                for (int r = 0; r < channels; ++r)
                    motionAccumulateWindows(t, v.slot, r, v.split[q], v.split[q + 1], q, v.re, v.im,
                                            v.nz, head, v.parts, v.preRe.data(), v.preIm.data());
                v.slices = q + 1;
            };
            const auto anchorKeys = [&](int anchor) {
                const auto [a, b] = motionBlockKeys(bank, anchor);
                accumulate(a);
                if (a != b) accumulate(b);
            };
            const auto* state = motionState(bank);
            if (state && state->anchors) {
                const auto [a, b] = state->anchors->pair;
                anchorKeys(a);
                if (a != b) anchorKeys(b);
            } else anchorKeys(0);
        };
        if (motionActive >= 0) slice(motionActive, false);
        else if (t.slot[t.cur].partitions > 0) {
            const auto& slot = t.slot[t.cur];
            const int head = (t.head + 1) % t.P;
            if (q == 0) {
                computeActiveSplits(slot.partitions, t.P, head, t.fdlNz.data(), t.preSplit);
                std::fill(t.preRe.begin(), t.preRe.end(), 0.f);
                std::fill(t.preIm.begin(), t.preIm.end(), 0.f);
            }
            if (q == 0 || t.motionSlices == q) {
                for (int r = 0; r < t.R; ++r) {
                    const size_t offset = (size_t)r * t.bins;
                    accumulateFdlRangeAdd(t, slot, r, t.preSplit[q], t.preSplit[q + 1], t.fdlRe.data(),
                                          t.fdlIm.data(), t.fdlNz.data(), head, t.preRe.data() + offset,
                                          t.preIm.data() + offset);
                }
                t.motionSlices = q + 1;
            }
        }
        if (motionIncoming >= 0) {
            VERB_PHASE_SCOPE(true, SliceOld, SliceNew);
            slice(motionIncoming, true);
        }
    }

    void renderMotionStateKey(TailConv& t, int r, MotionRenderView v, float* out) {
        VERB_PHASE_SCOPE(phaseFresh, KeyMacOld, KeyMacNew);
        motionEqualize(t, v.slot, r, v.gains);
        if (!eqPending) {
            std::fill_n(out, B, 0.f);
            return;
        }
        if (v.slices != 3) {
            const size_t offset = (size_t)r * kBakeWinCount * t.bins;
            const size_t count = (size_t)kBakeWinCount * t.bins;
            std::fill_n(v.preRe.data() + offset, count, 0.f);
            std::fill_n(v.preIm.data() + offset, count, 0.f);
        }
        motionAccumulateWindows(t, v.slot, r, v.slices == 3 ? v.split[3] : 1, v.slot.partitions, 3,
                                v.re, v.im, v.nz, v.head, v.parts, v.preRe.data(), v.preIm.data());
        VERB_PHASE_PICK(phaseFresh, KeyEqOld, KeyEqNew);
        eqWindowsFrom(v.preRe, v.preIm, t, r);
        inverse(accRe.data(), accIm.data(), out);
    }

    void addMotionAnchor(TailConv& t, int row, int r, int bank, bool fresh, float* dst,
                         const MotionStateSet& state, int anchor, int blendIndex) {
        const auto [a, b] = motionBlockKeys(bank, anchor);
        renderMotionStateKey(t, r, motionRenderView(t, row, bank, a, fresh), blkA.data());
        if (a == b) {
            for (int i = 0; i < B; ++i)
                dst[i] += blendIndex >= 0 ? state.anchors->gains[(size_t)i][(size_t)blendIndex] * blkA[i] : blkA[i];
            return;
        }
        renderMotionStateKey(t, r, motionRenderView(t, row, bank, b, fresh), blkB.data());
        const auto& gains = anchor == 0 ? state.blockGains : state.anchors->keyGains[(size_t)anchor - 1];
        for (int i = 0; i < B; ++i) {
            const auto& w = gains[(size_t)i];
            const float sample = w[0] * blkA[i] + w[1] * blkB[i];
            dst[i] += blendIndex >= 0 ? state.anchors->gains[(size_t)i][(size_t)blendIndex] * sample : sample;
        }
    }

    void motionStateAdd(TailConv& t, int row, int r, int bank, bool fresh, float* dst) {
        VERB_PHASE_FRESH(fresh);
        if (bank >= 0 && (shared ? t.bakeSource : r) >= motionPhotos[bank].tailChannels(R)) return;
        if (bank < 0) {
            const auto& slot = t.slot[t.cur];
            if (!slot.partitions) return;
            if (t.motionSlices == 3) {
                const size_t offset = (size_t)r * t.bins;
                float* re = t.preRe.data() + offset;
                float* im = t.preIm.data() + offset;
                accumulateFdlRangeAdd(t, slot, r, t.preSplit[3], t.preSplit[4], t.fdlRe.data(),
                                      t.fdlIm.data(), t.fdlNz.data(), t.head, re, im);
                accumulateFdlRangeAdd(t, slot, r, 0, 1, t.fdlRe.data(), t.fdlIm.data(), t.fdlNz.data(), t.head, re, im);
                inverseRaw(re, im, blkA.data());
            } else {
                accumulateFdl(t, slot, r, t.fdlRe.data(), t.fdlIm.data(), accRe.data(), accIm.data());
                inverseRaw(accRe.data(), accIm.data(), blkA.data());
            }
        } else {
            const auto* state = motionState(bank);
            if (state && state->anchors) {
                const auto [a, b] = state->anchors->pair;
                if (a == b) addMotionAnchor(t, row, r, bank, fresh, dst, *state, a, -1);
                else {
                    addMotionAnchor(t, row, r, bank, fresh, dst, *state, a, 0);
                    addMotionAnchor(t, row, r, bank, fresh, dst, *state, b, 1);
                }
                return;
            }
            const auto [a, b] = motionBlockKeys(bank);
            renderMotionStateKey(t, r, motionRenderView(t, row, bank, a, fresh), blkA.data());
            if (a != b) {
                renderMotionStateKey(t, r, motionRenderView(t, row, bank, b, fresh), blkB.data());
                const auto& gains = motionState(bank)->blockGains;
                for (int i = 0; i < B; ++i) {
                    const auto& w = gains[(size_t)i];
                    dst[i] += w[0] * blkA[i] + w[1] * blkB[i];
                }
                return;
            }
        }
        for (int i = 0; i < B; ++i) dst[i] += blkA[i];
    }

    void swapMotionLanes(size_t a, size_t b) noexcept {
        const auto swap = [&](MotionStateKey& key) { std::swap(key.lanes[a], key.lanes[b]); };
        forMotionStateKeys(motionActive, swap);
        forMotionStateKeys(motionIncoming, swap);
    }

    void resetMotionLanes(size_t row) noexcept {
        const auto reset = [&](MotionStateKey& key) {
            auto& lane = key.lanes[row];
            std::fill(lane.nonzero.begin(), lane.nonzero.end(), uint8_t(0));
            std::fill(lane.prev.begin(), lane.prev.end(), 0.f);
            std::fill(lane.input.begin(), lane.input.end(), 0.f);
            constexpr uint64_t never = ~0ull;
            std::fill(lane.projection.bakeEqSeen.begin(), lane.projection.bakeEqSeen.end(), never);
            lane.slices = 0;
        };
        forMotionStateKeys(motionActive, reset);
        forMotionStateKeys(motionIncoming, reset);
    }
