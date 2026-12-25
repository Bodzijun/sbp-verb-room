    TailConv& motionConv(int i) const noexcept {
        return shared ? *sconv[(size_t)i] : srcs[(size_t)i]->tail;
    }

    static void resetMotionGains(MotionGains& gains, const MotionPhoto* photo = nullptr) noexcept {
        for (auto& envelope : gains.windows)
            for (auto& window : envelope) window.fill(1.f);
        gains.absoluteFeed = photo && photo->zonedFeed;
        for (size_t i = 0; i < gains.feed.size(); ++i) {
            auto& feed = gains.feed[i];
            if (gains.absoluteFeed) std::copy_n(photo->feed.data() + i * 8, NB, feed.data());
            else feed.fill(1.f);
            gains.feedStart[i] = feed;
        }
        for (auto& step : gains.feedStep) step.fill(0.f);
    }

    MotionStateSet* motionState(int bank) const noexcept {
        return bank < 0 ? nullptr : audioMotionStates[bank];
    }

    bool hasMotionKeys(int bank) const noexcept {
        const auto* set = motionState(bank);
        return set && set->alternate;
    }

    bool motionStateDsp() const noexcept {
        return hasMotionKeys(motionActive) || hasMotionKeys(motionIncoming);
    }

    void motionBeginPeriod(uint64_t request) noexcept {
        auto* active = motionState(motionActive);
        leaveMotionState = !(request & 1) && active && active->alternate
            && (motionIncoming >= 0 || active->weights.w[0] != 1.f || gcount % B != 0
                || (active->anchors && active->anchors->position > 0.f) || motionGraphAway(*active));
        const bool enabled = (request & 1) || motionIncoming >= 0 || leaveMotionState;
        if (motionAudio != enabled) {
            motionNeutralUntil = gcount + B;
            for (auto& fields : motionFields) fields.listenerValid = false;
        }
        motionAudio = enabled;
        if (!motionAudio && shared && motionActive >= 0) motionStoreSharedFeed(motionActive);
        if (!motionAudio && motionActive >= 0) {
            if (active) {
                audioMotionStates[motionActive] = nullptr;
                releasedMotionState.store(motionActive, std::memory_order_release);
            }
            motionActive = -1;
            active = nullptr;
        }
        if (motionIncoming >= 0 || stateFrom || stateTo) return;
        const int bank = motionPending.load(std::memory_order_acquire);
        auto* outgoingAnchors = active ? active->anchors.get() : nullptr;
        auto* outgoingGraph = active && active->graphControl.active ? &active->graphControl : nullptr;
        if (bank < 0) {
            if (outgoingAnchors) outgoingAnchors->handoverPose = -1.f;
            if (outgoingGraph) outgoingGraph->handoverNode = -1;
            return;
        }
        const auto& photo = motionPhotos[bank];
        if (photo.request != request || photo.scene != geomSerial.load(std::memory_order_acquire) ||
            photo.quality != qualitySerial.load(std::memory_order_acquire)) {
            if (outgoingAnchors) outgoingAnchors->handoverPose = -1.f;
            if (outgoingGraph) outgoingGraph->handoverNode = -1;
            motionPending.store(-1, std::memory_order_release);
            return;
        }
        if (photo.scene != wd->serial) return;
        auto* state = pendingMotionState.load(std::memory_order_acquire);
        if ((state || active) && gcount % B != 0) return;
        if (active && active->alternate && state && state->anchors && photo.sampleLimit) {
            // Move the outgoing bank to a single spatial photo before running both banks.
            // The material keys continue to interpolate throughout the causal fade.
            if (outgoingAnchors) {
                if (outgoingAnchors->handoverPose < 0.f)
                    outgoingAnchors->handoverPose = std::max(0.f, std::round(outgoingAnchors->position));
                if (outgoingAnchors->position != outgoingAnchors->handoverPose
                    || outgoingAnchors->pair[0] != outgoingAnchors->pair[1]) return;
            }
            const Vec3 listener{lastListener[0], lastListener[1], lastListener[2]};
            state->anchors->handoverPose = std::round(state->anchors->layout.sample(listener).position);
        }
        if (outgoingGraph && active->alternate && state && photo.sampleLimit) {
            // R080-F6: a bounded handover holds one node of the outgoing graph (its nearer node of the pair), as
            // the anchors above; the incoming generation starts at its node 0 (its bank follows it, F5).
            auto& control = *outgoingGraph;
            if (control.handoverNode < 0)
                control.handoverNode = control.position < .5f ? control.pair[0] : control.pair[1];
            if (control.pair[0] != control.handoverNode || control.pair[1] != control.handoverNode) return;
        }
        motionIncoming = bank;
        audioMotionStates[bank] = state;
        if (state && active && active->graphControl.bank &&
            motionGraphSameOpenings(active->graphControl.bank->graph, state->world->motionPoseGraph()))
            state->graphControl.aperture = active->graphControl.aperture; // R080-F6: the committed opening carries over
        if (state) {
            state->weights = mixStateWeights(state->world->sc.stateAxes.front(),
                                             statePosition.load(std::memory_order_relaxed), state->ready);
        }
        motionFields[bank].listenerValid = motionFields[bank].photoValid = motionFields[bank].exteriorValid = false;
        resetMotionGains(motionGains[bank], &photo);
        motionStateDrain = motionStateDsp() ? (active ? motionSetPartitions(*active) : 0) : -1;
        for (int i = 0; i < (shared ? groupRows : S); ++i) {
            auto& t = motionConv(i);
            if (motionStateDrain >= 0) motionStateDrain = std::max(motionStateDrain, t.slot[t.cur].partitions);
            t.hoSlot = photo.slots[(size_t)(shared ? t.bakeSource : i)];
            t.hoAge = 0;
            t.inputStart = gcount;
            t.inputFadeBlocks = std::max(1, static_cast<int>(std::lround(.15 * sr / B)));
            t.cAA = t.cBB = t.cAB = 0.;
            t.longN = t.longAt = 0;
            t.legacyHandover = false;
            t.publishedHandover.store(t.hoSlot, std::memory_order_release);
        }
        roomTailLength.store(photo.length, std::memory_order_relaxed);
        motionReadyScene.store(photo.scene, std::memory_order_relaxed);
        motionReadyQuality.store(photo.quality, std::memory_order_relaxed);
        motionReadyRequest.store(photo.request, std::memory_order_release);
        stTransStarted.fetch_add(1, std::memory_order_relaxed);
    }

    void motionFinishBlock() noexcept {
        if (motionIncoming < 0) return;
        for (int i = 0; i < (shared ? groupRows : S); ++i)
            if (motionConv(i).hoSlot >= 0) return;
        if (motionActive >= 0) audioMotionStates[motionActive] = nullptr;
        motionActive = motionIncoming;
        motionIncoming = -1;
        motionStateDrain = -1;
        if (auto* state = motionState(motionActive); state && state->anchors)
            state->anchors->handoverPose = -1.f;
        if (auto* state = motionState(motionActive)) state->graphControl.handoverNode = -1;
        if (shared) motionStoreSharedFeed(motionActive);
        motionPublished.store(motionActive, std::memory_order_release);
        motionPending.store(-1, std::memory_order_release);
        stTransDone.fetch_add(1, std::memory_order_relaxed);
    }

    void motionStoreSharedFeed(int bank) noexcept {
        const auto& base = motionPhotos[bank].feed;
        const auto& gains = motionGains[bank].feed;
        for (int r = 0; r < R; ++r)
            for (int s = 0; s < S; ++s) {
                const size_t rs = (size_t)r * (size_t)S + (size_t)s;
                const size_t gainIdx = gains.size() >= (size_t)R * (size_t)S ? rs : (size_t)s;
                for (int b = 0; b < NB; ++b) {
                    const size_t i = rs * 8 + b;
                    lateGuse[i] = lateGlocal[i] = motionGains[bank].absoluteFeed ? gains[gainIdx][b]
                        : base[i] * gains[gainIdx][b];
                }
            }
        lateGtarget = lateGlocal.data();
    }

    // R080-F8: bounds of the listener field step of a rendering graph photo (about -9 / +9 dB of amplitude).
    static constexpr float kMotionGraphFieldLower = .35f, kMotionGraphFieldUpper = 2.83f;

    static float motionRatio(float now, float ref, float floor, float lower = .126f, float upper = 3.98f) noexcept {
        if (now == ref) return 1.f;
        return std::clamp((now + floor) / std::max(1e-20f, ref + floor), lower, upper);
    }

    float motionSlew(float now, float target) const noexcept {
        return std::clamp(target, now / motionMaxStep, now * motionMaxStep);
    }

    void motionSetAbsoluteFeed(MotionGains& gains, size_t rs, int band, float target) const noexcept {
        auto& feed = gains.feed[rs][band];
        // An absolute feed can emerge from an exactly silent trace.
        feed = std::abs(feed - target) < 1.e-7f ? target : feed + .15f * (target - feed);
        gains.feedStep[rs][band] = (feed - gains.feedStart[rs][band]) / cfg.ctrlInterval;
    }

    float motionBandFloor(const MotionEnvelope& envelope, int band) const noexcept {
        float peak = 0.f;
        for (const auto& window : envelope) peak = std::max(peak, window[band]);
        return (shared ? .01f : .04f) * peak;
    }

    static MotionEnvelope motionExteriorRatios(const MotionExteriorField& field, size_t source,
                                                MotionExteriorField::Sample at,
                                                MotionExteriorField::Sample reference) noexcept {
        auto desired = field.sample(source, at);
        const auto original = field.sample(source, reference);
        for (int b = 0; b < NB; ++b) {
            float peak = 0.f;
            for (const auto& window : original) peak = std::max(peak, window[b]);
            for (int w = 0; w < kBakeWinCount; ++w)
                desired[w][b] = motionRatio(desired[w][b], original[w][b], .002f * peak, .02f, 24.f);
        }
        return desired;
    }

    static void motionComputeShares(const MotionEnvelope* chEnv, int nCh, bool isAmp,
                                    MotionEnvelope* outWinShare,
                                    std::array<std::array<float, NB>, kMaxMotionChannels>& outBandShare,
                                    std::array<float, kMaxMotionChannels>& outBroadShare) noexcept {
        const float unif = 1.f / static_cast<float>(std::max(1, nCh));
        if (nCh <= 1) {
            outBroadShare[0] = 1.f;
            outBandShare[0].fill(1.f);
            for (int w = 0; w < kBakeWinCount; ++w) outWinShare[0][w].fill(1.f);
            return;
        }
        std::array<float, kMaxMotionChannels> broadE{};
        float broadSum = 0.f;
        for (int r = 0; r < nCh; ++r) {
            float eR = 0.f;
            for (int w = 0; w < kBakeWinCount; ++w)
                for (int b = 0; b < NB; ++b) {
                    const float v = std::max(0.f, chEnv[r][w][b]);
                    eR += isAmp ? (v * v) : v;
                }
            broadE[(size_t)r] = eR;
            broadSum += eR;
        }
        for (int r = 0; r < nCh; ++r) {
            outBroadShare[(size_t)r] = broadSum > 1e-20f
                ? (broadE[(size_t)r] + 0.005f * broadSum * unif) / (1.005f * broadSum)
                : unif;
        }
        for (int b = 0; b < NB; ++b) {
            std::array<float, kMaxMotionChannels> bandE{};
            float bandSum = 0.f, peakWinSum = 0.f;
            std::array<float, kBakeWinCount> winSum{};
            for (int w = 0; w < kBakeWinCount; ++w) {
                float ws = 0.f;
                for (int r = 0; r < nCh; ++r) {
                    const float v = std::max(0.f, chEnv[r][w][b]);
                    const float e = isAmp ? (v * v) : v;
                    bandE[(size_t)r] += e;
                    ws += e;
                }
                winSum[(size_t)w] = ws;
                bandSum += ws;
                peakWinSum = std::max(peakWinSum, ws);
            }
            for (int r = 0; r < nCh; ++r) {
                outBandShare[(size_t)r][(size_t)b] = bandSum > 1e-20f
                    ? (bandE[(size_t)r] + 0.02f * bandSum * outBroadShare[(size_t)r]) / (1.02f * bandSum)
                    : outBroadShare[(size_t)r];
            }
            for (int w = 0; w < kBakeWinCount; ++w) {
                const float ws = winSum[(size_t)w];
                const float prior = 0.04f * ws + 0.015f * peakWinSum;
                const float denom = ws + prior;
                for (int r = 0; r < nCh; ++r) {
                    const float v = std::max(0.f, chEnv[r][w][b]);
                    const float e = isAmp ? (v * v) : v;
                    outWinShare[r][w][b] = denom > 1e-20f
                        ? (e + prior * outBandShare[(size_t)r][(size_t)b]) / denom
                        : outBandShare[(size_t)r][(size_t)b];
                }
            }
        }
    }

    // fieldLower/fieldUpper bound the listener field ratio; fieldReference (R080-F8, graph photos) replaces the
    // photo's own pose as the point that ratio is taken from. The defaults are the behaviour before R080-F8.
    void motionUpdateGains(const MotionPhoto& photo, MotionGains& gains, MotionFieldCache& fields,
                           Vec3 listener, MotionSourcePower* powerCache, bool retainedState, bool audible = true,
                           const MotionSpatialView* view = nullptr, float fieldLower = .126f,
                           float fieldUpper = 3.98f, const Vec3* fieldReference = nullptr) noexcept {
        if (shared) {
            std::copy(gains.feed.begin(), gains.feed.end(), gains.feedStart.begin());
            for (auto& step : gains.feedStep) step.fill(0.f);
        }
        if (!audible) return; // Keep the inactive shared history fed with its last settled gains.
        if (photo.scene != wd->serial && !retainedState) return;
        if (photo.envelopes.size() < (size_t)S || (shared && photo.feed.size() < (size_t)R * S * 8)) return;

        const auto* exterior = view ? view->exterior : nullptr;
        if (exterior != fields.exteriorField) {
            // R080-F6: a pose graph changes the opening (and its field) under a listener that may not move.
            fields.exteriorField = exterior;
            fields.exteriorValid = false;
            for (auto& source : fields.source) source.valid = false;
        }
        const Vec3 position = exterior ? view->position : listener;
        const bool exteriorMoved = exterior && (!fields.exteriorValid || position.x != fields.exteriorListener.x ||
            position.y != fields.exteriorListener.y || position.z != fields.exteriorListener.z);
        MotionExteriorField::Sample exteriorSample;
        if (exterior) {
            exteriorSample = exterior->locate(*view->layout, position);
            fields.exteriorListener = position;
            fields.exteriorValid = true;
        }

        const float shadow = view ? view->shadow : 0.f;
        if (shadow != fields.shadow) {
            fields.shadow = shadow;
            for (auto& source : fields.source) source.valid = false;
        }
        const double shadowSide = shadow > 0.f && view->layout->depth(photo.listener) > 0. ? -1. : 1.;

        const int activeChannels = photo.tailChannels(R);
        const int nCh = std::clamp(activeChannels, 1, kMaxMotionChannels);
        const bool hasChGrid = (photo.channelEnvelopes.size() >= (size_t)S * (size_t)R) &&
                               (photo.listenerChannelEnvelopes.size() >= (size_t)R);

        auto& listenerRatio = fields.listenerRatio;
        auto& listenerChRatio = fields.listenerChRatio;
        auto& listenerDisp = fields.listenerDisp;
        const std::array<double, 3> listenerKey{listener.x, listener.y, listener.z};
        const bool referenceMoved = fieldReference ? !fields.referenceValid || fields.reference.x != fieldReference->x ||
            fields.reference.y != fieldReference->y || fields.reference.z != fieldReference->z : fields.referenceValid;
        if (!fields.listenerValid || fields.listenerLower != fieldLower || referenceMoved ||
            std::memcmp(fields.listener.data(), listenerKey.data(), listenerKey.size() * sizeof(double)) != 0) {
            fields.listener = listenerKey;
            fields.listenerValid = true;
            fields.listenerLower = fieldLower;
            fields.referenceValid = fieldReference != nullptr;
            if (fieldReference) fields.reference = *fieldReference;
            for (auto& source : fields.source) source.valid = false;
            std::array<MotionEnvelope, kMaxMotionChannels> listenerNowCh{}, referenceCh{};
            const auto listenerField = photo.grid->listenerFieldAndChannels(listener, listenerNowCh.data(), nCh);
            const auto referenceField = fieldReference
                ? photo.grid->listenerFieldAndChannels(*fieldReference, referenceCh.data(), nCh) : photo.listenerEnvelope;
            for (int b = 0; b < NB; ++b) {
                const float floor = motionBandFloor(photo.listenerEnvelope, b);
                for (int w = 0; w < kBakeWinCount; ++w)
                    listenerRatio[w][b] = motionRatio(listenerField[w][b], referenceField[w][b], floor,
                                                      fieldLower, fieldUpper);
            }
            listenerDisp = norm(listener - (fieldReference ? *fieldReference : photo.listener));
            if (hasChGrid) {
                for (int r = 0; r < nCh; ++r) {
                    const auto& lRef = fieldReference ? referenceCh[(size_t)r] : photo.listenerChannelEnvelopes[(size_t)r];
                    for (int b = 0; b < NB; ++b) {
                        const float floor = std::max(motionBandFloor(lRef, b), 0.1f * motionBandFloor(photo.listenerEnvelope, b));
                        for (int w = 0; w < kBakeWinCount; ++w) {
                            listenerChRatio[(size_t)r][w][b] = listenerDisp > 1e-4
                                ? motionRatio(listenerNowCh[(size_t)r][w][b], lRef[w][b], floor)
                                : 1.f;
                        }
                    }
                }
            }

        }
        auto& pPhoto = fields.photoPower;
        struct WindowPower {
            MotionEnvelope desiredScalar, fedScalar;
            std::array<MotionEnvelope, kMaxMotionChannels> desiredCh, fedCh;
            float totalDrive;
        };
        WindowPower sharedPower{};
        if (shared) {
            // Use the same source-order power sum for every group's FDL.
            for (int s = 0; s < S; ++s)
                sharedPower.totalDrive += motionDrive[(size_t)s];
            if (!fields.photoValid) {
                pPhoto = {};
                // Compute the shared IR's 4-window energy fraction pPhoto[w][b]
                // weighted by each source's traced photo anchor power G^2.
                for (int b = 0; b < NB; ++b) {
                    float totalPhotoBand = 0.f;
                    for (int s = 0; s < S; ++s) {
                        float g2 = 0.f;
                        for (int r = 0; r < activeChannels; ++r) {
                            const float g = photo.feed[((size_t)r * S + s) * 8 + b];
                            g2 += g * g;
                        }
                        g2 /= static_cast<float>(std::max(1, activeChannels));
                        const auto& refEnv = photo.envelopes[(size_t)s];
                        float gridSum = 0.f;
                        for (int w = 0; w < kBakeWinCount; ++w) gridSum += refEnv[w][b] * refEnv[w][b];
                        const float scale = gridSum > 1e-20f ? (g2 / gridSum) : 0.f;
                        for (int w = 0; w < kBakeWinCount; ++w) {
                            const float eWin = scale * refEnv[w][b] * refEnv[w][b];
                            pPhoto[w][b] += eWin;
                            totalPhotoBand += eWin;
                        }
                    }
                    if (totalPhotoBand > 1e-20f) {
                        for (int w = 0; w < kBakeWinCount; ++w) pPhoto[w][b] /= totalPhotoBand;
                    } else {
                        for (int w = 0; w < kBakeWinCount; ++w) pPhoto[w][b] = 1.f / static_cast<float>(kBakeWinCount);
                    }
                }
                fields.photoValid = true;
            }
        }

        for (int s = 0; s < S; ++s) {
            const auto index = (size_t)s;
            const auto& anchor = photo.sources[index];
            Transducer source;
            source.pos = spPnowCache[index];
            source.azimuthDeg = srcs[index]->solvedPose[3];
            source.elevationDeg = anchor.elevationDeg;
            source.pattern = spPatCache[index];
            source.patternHf = anchor.patternHf;
            source.directivityView = spDirCache[index];
            source.instrumentAmount = spAmtCache[index];
            source.aimAzDeg = spAimAzCache[index];
            source.aimElDeg = spAimElCache[index];
            source.aimRollDeg = spAimRollCache[index];

            auto& cached = fields.source[index];
            if (gains.absoluteFeed && view && view->anchors && view->anchors->liveFeed && photo.exteriorKey >= 0 &&
                norm(source.pos - anchor.pos) >= .002) {
                const auto& frame = view->anchors->liveFeed[index].frames[(size_t)view->anchorIndex][(size_t)photo.exteriorKey];
                const auto traced = frame.read();
                if (traced && norm(traced->source - source.pos) <= 2.) {
                    cached.valid = false;
                    for (int r = 0; r < activeChannels; ++r)
                        for (int b = 0; b < NB; ++b)
                            motionSetAbsoluteFeed(gains, (size_t)r * S + index, b, traced->gain[(size_t)r][b]);
                    // This feed already contains the moved source's measured
                    // energy. Keep it out of the approximate shared window EQ.
                    continue;
                }
            }
            auto& now = cached.now;
            auto& pNowWin = cached.nowWindow;
            auto& pPhotoWin = cached.photoWindow;
            auto& pNowBand = cached.nowBand;
            auto& pPhotoBand = cached.photoBand;
            const std::array<double, 5> sourceKey{source.pos.x, source.pos.y, source.pos.z,
                                                  source.azimuthDeg, source.pattern};
            auto* coefficients = powerCache ? powerCache + index : nullptr;
            const bool cacheProfile = photo.sampleLimit && coefficients;
            const auto* profile = source.profile();
            const auto revision = cacheProfile ? srcs[index]->directivitySerial.load(std::memory_order_acquire) : 0;
            const std::array<double, 4> profilePose{source.instrumentAmount, source.aimAzDeg,
                                                    source.aimElDeg, source.aimRollDeg};
            const bool profileChanged = cacheProfile ? cached.profile != profile || cached.profileRevision != revision
                || cached.profilePose != profilePose : profile != nullptr;
            if (exterior && !shared && norm(source.pos - anchor.pos) < .001 && source.pattern == anchor.pattern &&
                std::abs(std::remainder(source.azimuthDeg - anchor.azimuthDeg, 360.)) < .001 && source.profile() == anchor.profile()) {
                if (exteriorMoved || !cached.exteriorStatic) {
                    cached.exteriorRatio = motionExteriorRatios(*exterior, index, exteriorSample, view->reference);
                    cached.exteriorSettled = false;
                    cached.exteriorStatic = true;
                    cached.valid = false;
                }
                if (!cached.exteriorSettled) {
                    bool settled = true;
                    for (int r = 0; r < activeChannels; ++r)
                        for (int w = 0; w < kBakeWinCount; ++w)
                            for (int b = 0; b < NB; ++b) {
                                auto& gain = gains.windows[index * (size_t)R + (size_t)r][w][b];
                                const float target = cached.exteriorRatio[w][b];
                                gain = motionSlew(gain, target);
                                settled = settled && gain == target;
                            }
                    cached.exteriorSettled = settled;
                }
                continue;
            }
            cached.exteriorStatic = false;
            const bool sourceChanged = profileChanged || !cached.valid || exteriorMoved ||
                std::memcmp(cached.pose.data(), sourceKey.data(), sourceKey.size() * sizeof(double)) != 0;
            const float drive = sharedPower.totalDrive > 1e-12f ? motionDrive[index] : 1.f;
            if (coefficients && !sourceChanged) {
                for (int w = 0; w < kBakeWinCount; ++w)
                    for (int b = 0; b < NB; ++b) {
                        sharedPower.desiredScalar[w][b] += drive * coefficients->desiredScalar[w][b];
                        sharedPower.fedScalar[w][b] += drive * coefficients->fedScalar[w][b];
                    }
                for (int r = 0; r < nCh; ++r) {
                    const size_t rs = (size_t)r * (size_t)S + index;
                    for (int b = 0; b < NB; ++b) {
                        auto& feed = gains.feed[rs][b];
                        const float target = coefficients->targetFeed[(size_t)r][b];
                        if (gains.absoluteFeed) motionSetAbsoluteFeed(gains, rs, b, photo.feed[rs * 8 + b] * target);
                        else {
                            feed = motionSlew(feed, target);
                            gains.feedStep[rs][b] = (feed - gains.feedStart[rs][b]) / cfg.ctrlInterval;
                        }
                    }
                    for (int w = 0; w < kBakeWinCount; ++w)
                        for (int b = 0; b < NB; ++b) {
                            sharedPower.desiredCh[(size_t)r][w][b] += drive * coefficients->desiredCh[(size_t)r][w][b];
                            sharedPower.fedCh[(size_t)r][w][b] += drive * coefficients->fedCh[(size_t)r][w][b];
                        }
                }
                continue;
            }
            if (sourceChanged) {
                cached.pose = sourceKey;
                cached.valid = cacheProfile || !profile;
                if (cacheProfile) {
                    cached.profile = profile;
                    cached.profileRevision = revision;
                    cached.profilePose = profilePose;
                }
                std::array<MotionEnvelope, kMaxMotionChannels> nowCh{};
                if (coefficients) {
                    const auto prev = coefficients->fieldPosition;
                    if (!coefficients->fieldValid || prev.x != source.pos.x || prev.y != source.pos.y || prev.z != source.pos.z) {
                        coefficients->sourceField = photo.grid->sourceFieldAndChannels(source.pos, coefficients->sourceChannels.data(), nCh);
                        coefficients->fieldPosition = source.pos;
                        coefficients->fieldValid = true;
                    }
                    now = coefficients->sourceField;
                    nowCh = coefficients->sourceChannels;
                } else {
                    now = photo.grid->sourceFieldAndChannels(source.pos, nowCh.data(), nCh);
                }
                photo.grid->applyCloseness(now, source, listener, nowCh.data(), nCh);
                if (hasChGrid && listenerDisp > 1e-4) {
                    for (int r = 0; r < nCh; ++r)
                        for (int w = 0; w < kBakeWinCount; ++w)
                            for (int b = 0; b < NB; ++b)
                                nowCh[(size_t)r][w][b] *= listenerChRatio[(size_t)r][w][b];
                }

                std::array<float, kMaxMotionChannels> pNowBroad{}, pPhotoBroad{};
                const bool hasPhotoWin = photo.photoWinEnergy.size() >= (size_t)(s + 1) * (size_t)R;

                if (hasChGrid) {
                    motionComputeShares(nowCh.data(), nCh, true, pNowWin.data(), pNowBand, pNowBroad);
                    if (!coefficients || !coefficients->sharesValid) {
                        const auto& ref = hasPhotoWin ? photo.photoWinEnergy : photo.channelEnvelopes;
                        motionComputeShares(&ref[index * (size_t)R], nCh, !hasPhotoWin,
                                           pPhotoWin.data(), pPhotoBand, pPhotoBroad);
                        if (coefficients) coefficients->sharesValid = true;
                    }
                }

            }
            const auto& reference = photo.envelopes[index];
            const auto power = [](const Transducer& t, int band) {
                if (t.profile()) return 1.;
                const double p = t.patternHf < 0. ? t.pattern
                    : t.pattern + (t.patternHf - t.pattern) * (double(band) / (NB - 1));
                return (1. - p) * (1. - p) + p * p / 3.;
            };

            const double totalDisp = norm(source.pos - anchor.pos) + listenerDisp;
            const float alpha = static_cast<float>(std::clamp(totalDisp / 0.35, 0.0, 1.0));
            const float minShare = 1e-4f / static_cast<float>(std::max(1, nCh));
            const float crossRoomGain = shadow > 0.f ? 1.f - shadow * (float)std::clamp(
                shadowSide * view->layout->depth(source.pos) / .3, 0., 1.) : 1.f;
            float lower = .126f, upper = 3.98f;
            if (shared && view && view->layout) {
                // The shared IR already contains the local room. Let a point
                // crossing the partition reach that room's reciprocal field.
                const auto side = [&](Vec3 pos) { return std::clamp(.5 + view->layout->depth(pos) / .6, 0., 1.); };
                const float moved = (float)std::abs(side(source.pos) - side(anchor.pos));
                lower -= .118f * moved;
                upper += (64.f - upper) * moved;
            }
            if (exterior && sourceChanged)
                cached.exteriorRatio = motionExteriorRatios(*exterior, index, exteriorSample, view->reference);

            for (int b = 0; b < NB; ++b) {
                const float radiation = static_cast<float>(std::sqrt(power(source, b) / std::max(1e-20, power(anchor, b))));
                const float floor = motionBandFloor(reference, b);
                std::array<float, kBakeWinCount> ratios{};
                float before = 0.f, after = 0.f;
                for (int w = 0; w < kBakeWinCount; ++w) {
                    const float room = std::clamp(motionRatio(now[w][b], reference[w][b], floor, lower, upper) *
                                                  listenerRatio[w][b] * radiation * crossRoomGain, lower, upper);
                    const float ratio = exterior ? std::clamp(room * cached.exteriorRatio[w][b], .02f, 24.f) : room;
                    ratios[w] = ratio;
                    const float ref = reference[w][b];
                    before += ref * ref;
                    after += ref * ref * ratio * ratio;
                }

                // Compute per-channel directional multiplier dWin[w][r] for each window w=0..3
                std::array<std::array<float, kMaxMotionChannels>, kBakeWinCount> dWin{};
                std::array<std::array<float, kMaxMotionChannels>, kBakeWinCount> effTargetShare{};
                for (int w = 0; w < kBakeWinCount; ++w) {
                    for (int r = 0; r < nCh; ++r) {
                        dWin[w][(size_t)r] = 1.f;
                        effTargetShare[w][(size_t)r] = 1.f / static_cast<float>(std::max(1, nCh));
                    }
                    if (!hasChGrid || nCh <= 1) continue;

                    float normSum = 0.f;
                    for (int r = 0; r < nCh; ++r) {
                        const float pDenom = pPhotoWin[(size_t)r][w][b];
                        const float pNum = (1.f - alpha) * pDenom + alpha * pNowWin[(size_t)r][w][b];
                        const float d = std::clamp(std::sqrt(std::max(minShare, pNum) / std::max(minShare, pDenom)),
                                                   0.25f, 4.0f);
                        dWin[w][(size_t)r] = d;
                        normSum += pDenom * d * d;
                    }
                    // Energy-preserving normalization so total power across all R channels matches MO4b
                    if (normSum > 1e-12f) {
                        const float invNorm = 1.f / std::sqrt(normSum);
                        for (int r = 0; r < nCh; ++r) {
                            dWin[w][(size_t)r] *= invNorm;
                            effTargetShare[w][(size_t)r] = pPhotoWin[(size_t)r][w][b] * dWin[w][(size_t)r] * dWin[w][(size_t)r];
                        }
                    } else {
                        for (int r = 0; r < nCh; ++r)
                            effTargetShare[w][(size_t)r] = pNowWin[(size_t)r][w][b];
                    }
                }

                if (!shared) {
                    for (int r = 0; r < R; ++r) {
                        const int rc = std::min(r, nCh - 1);
                        for (int w = 0; w < kBakeWinCount; ++w) {
                            auto& gain = gains.windows[index * (size_t)R + (size_t)r][w][b];
                            const float target = std::clamp(ratios[w] * dWin[w][(size_t)rc], .063f, 6.0f);
                            gain = motionSlew(gain, target);
                        }
                    }
                    continue;
                }

                // Shared tail (S >= 5): per-source per-channel feed gain + per-channel 4-window equalizer
                const float feedScalar = before > 1e-20f ? std::sqrt(after / before) : radiation;
                float g2 = 0.f;
                for (int r = 0; r < activeChannels; ++r) {
                    const float g = photo.feed[((size_t)r * S + s) * 8 + b];
                    g2 += g * g;
                }
                const float g2Sum = g2;
                g2 /= static_cast<float>(std::max(1, activeChannels));

                std::array<float, kMaxMotionChannels> dFeed{};
                for (int r = 0; r < nCh; ++r) dFeed[(size_t)r] = 1.f;
                if (hasChGrid && nCh > 1 && g2Sum > 1e-20f) {
                    float feedNormSum = 0.f;
                    for (int r = 0; r < nCh; ++r) {
                        const float pPhotoFeedR = std::max(minShare, pPhotoBand[(size_t)r][(size_t)b]);
                        const float pNowFeedR = pNowBand[(size_t)r][(size_t)b];
                        const float pTgtR = (1.f - alpha) * pPhotoFeedR + alpha * pNowFeedR;
                        const float d = std::clamp(std::sqrt(std::max(minShare, pTgtR) / pPhotoFeedR), 0.25f, 4.0f);
                        dFeed[(size_t)r] = d;
                        feedNormSum += pPhotoFeedR * d * d;
                    }
                    if (feedNormSum > 1e-12f) {
                        const float invNorm = 1.f / std::sqrt(feedNormSum);
                        for (int r = 0; r < nCh; ++r) dFeed[(size_t)r] *= invNorm;
                    }
                }

                // Use the dry power of each source from the last control period,
                // weighted by the traced photo anchor power g2 of source s in band b.
                const float anchorScale = before > 1e-20f ? (g2 / before) : 0.f;

                for (int w = 0; w < kBakeWinCount; ++w) {
                    const float ref = reference[w][b];
                    const float winAnchorE = anchorScale * ref * ref;
                    sharedPower.desiredScalar[w][b] += drive * winAnchorE * ratios[w] * ratios[w];
                    sharedPower.fedScalar[w][b] += drive * (g2 * pPhoto[w][b]) * (feedScalar * feedScalar);
                    if (coefficients) {
                        coefficients->desiredScalar[w][b] = winAnchorE * ratios[w] * ratios[w];
                        coefficients->fedScalar[w][b] = (g2 * pPhoto[w][b]) * (feedScalar * feedScalar);
                    }
                }

                for (int r = 0; r < activeChannels; ++r) {
                    const int rc = std::min(r, nCh - 1);
                    const size_t rs = (size_t)r * (size_t)S + index;
                    auto& feed = gains.feed[rs][b];
                    const float targetFeed = std::clamp(feedScalar * dFeed[(size_t)rc], .5f * lower, upper + 2.02f);
                    if (gains.absoluteFeed) motionSetAbsoluteFeed(gains, rs, b, photo.feed[rs * 8 + b] * targetFeed);
                    else {
                        feed = motionSlew(feed, targetFeed);
                        gains.feedStep[rs][b] = (feed - gains.feedStart[rs][b]) / cfg.ctrlInterval;
                    }
                    if (coefficients) coefficients->targetFeed[(size_t)rc][b] = targetFeed;

                    for (int w = 0; w < kBakeWinCount; ++w) {
                        const float ref = reference[w][b];
                        const float winAnchorE = anchorScale * ref * ref;
                        if (!hasChGrid || nCh <= 1) {
                            sharedPower.desiredCh[(size_t)rc][w][b] += drive * winAnchorE * ratios[w] * ratios[w];
                            sharedPower.fedCh[(size_t)rc][w][b] += drive * (g2 * pPhoto[w][b]) * feed * feed;
                        } else {
                            const float chDesiredShare = effTargetShare[w][(size_t)rc] * static_cast<float>(nCh);
                            const float chFedShare = std::max(minShare, pPhotoBand[(size_t)rc][(size_t)b]) * static_cast<float>(nCh);
                            sharedPower.desiredCh[(size_t)rc][w][b] += drive * (winAnchorE * ratios[w] * ratios[w]) * chDesiredShare;
                            sharedPower.fedCh[(size_t)rc][w][b] += drive * (g2 * pPhoto[w][b] * chFedShare) * (targetFeed * targetFeed);
                            if (coefficients) {
                                coefficients->desiredCh[(size_t)rc][w][b] = (winAnchorE * ratios[w] * ratios[w]) * chDesiredShare;
                                coefficients->fedCh[(size_t)rc][w][b] = (g2 * pPhoto[w][b] * chFedShare) * (targetFeed * targetFeed);
                            }
                        }
                    }
                }
            }
        }
        if (shared) {
            const auto& desiredScalar = sharedPower.desiredScalar;
            const auto& fedScalar = sharedPower.fedScalar;
            const auto& desiredCh = sharedPower.desiredCh;
            const auto& fedCh = sharedPower.fedCh;
            for (int w = 0; w < kBakeWinCount; ++w) {
                for (int b = 0; b < NB; ++b) {
                    const float wScalar = fedScalar[w][b] > 1e-20f
                        ? std::clamp(std::sqrt(desiredScalar[w][b] / fedScalar[w][b]), .126f, 3.98f)
                        : 1.f;
                    if (!hasChGrid || nCh <= 1) {
                        for (int r = 0; r < activeChannels; ++r) {
                            auto& gain = gains.windows[(size_t)r][w][b];
                            gain = motionSlew(gain, wScalar);
                        }
                        continue;
                    }
                    float fedSum = 0.f;
                    for (int r = 0; r < nCh; ++r) fedSum += fedCh[(size_t)r][w][b];
                    std::array<float, kMaxMotionChannels> dShared{};
                    float normCheck = 0.f;
                    for (int r = 0; r < nCh; ++r) {
                        const float rawRatio = fedCh[(size_t)r][w][b] > 1e-20f
                            ? std::sqrt(desiredCh[(size_t)r][w][b] / fedCh[(size_t)r][w][b])
                            : wScalar;
                        const float d = wScalar > 1e-6f ? std::clamp(rawRatio / wScalar, 0.25f, 4.0f) : 1.f;
                        dShared[(size_t)r] = d;
                        const float pFedR = fedSum > 1e-20f ? (fedCh[(size_t)r][w][b] / fedSum) : (1.f / static_cast<float>(nCh));
                        normCheck += pFedR * d * d;
                    }
                    if (normCheck > 1e-12f) {
                        const float invNorm = 1.f / std::sqrt(normCheck);
                        for (int r = 0; r < nCh; ++r) dShared[(size_t)r] *= invNorm;
                    }
                    for (int r = 0; r < activeChannels; ++r) {
                        const int rc = std::min(r, nCh - 1);
                        auto& gain = gains.windows[(size_t)r][w][b];
                        const float target = std::clamp(wScalar * dShared[(size_t)rc], .063f, 6.0f);
                        gain = motionSlew(gain, target);
                    }
                }
            }
        }
    }

    void motionPeriod(Vec3 listener) noexcept {
        if (shared) {
            for (int s = 0; s < S; ++s) {
                motionDrive[(size_t)s] = .85f * motionDrive[(size_t)s] + .15f * motionDriveSum[(size_t)s] / cfg.ctrlInterval;
                motionDriveSum[(size_t)s] = 0.f;
            }
        }
        for (int bank : {motionActive, motionIncoming}) {
            if (bank < 0) continue;
            VERB_PHASE_PICK(bank == motionIncoming, StartMotionOld, StartMotionNew);
            auto* set = motionState(bank);
            if (set) set->graphControl.started = true; // R080-F6: a bank latched from now on joins a playing set
            auto* basePower = set && !set->basePower.empty() ? set->basePower.data() : nullptr;
            auto* anchors = set ? set->anchors.get() : nullptr;
            // The spatial view of a photo of the anchors (one opening), as before R080-F6.
            const auto anchorView = [&](const MotionPhoto& photo, int anchor) {
                MotionSpatialView view;
                view.layout = &anchors->layout;
                view.exterior = photo.exteriorKey >= 0 ? &anchors->exteriorFields[(size_t)photo.exteriorKey] : nullptr;
                view.reference = photo.exteriorReference;
                view.position = anchors->lastListener;
                view.shadow = anchors->target.shadow;
                view.anchors = anchors;
                view.anchorIndex = anchor;
                return view;
            };
            const auto update = [&](MotionStateKey& key, Vec3 at, bool audible, int anchor) {
                const auto view = anchors ? anchorView(key.photo, anchor) : MotionSpatialView{};
                motionUpdateGains(key.photo, key.gains, key.fields, at,
                                  key.sourcePower.empty() ? nullptr : key.sourcePower.data(), true, audible,
                                  anchors ? &view : nullptr);
            };
            if (anchors) motionAnchorControl(*set, listener);
            else if (set && set->graphControl.bank) {
                motionGraphPeriod(*set, bank, listener, basePower);
                continue;
            }
            const bool useBase = !anchors || anchors->pair[0] == 0;
            const Vec3 baseListener = anchors ? motionPhotos[bank].listener : listener;
            const auto baseView = anchors ? anchorView(motionPhotos[bank], 0) : MotionSpatialView{};
            motionUpdateGains(motionPhotos[bank], motionGains[bank], motionFields[bank], baseListener, basePower,
                              set && set->alternate, useBase, anchors ? &baseView : nullptr);
            if (set)
                for (auto& key : set->keys)
                    if (key) update(*key, baseListener, useBase, 0);
            if (anchors)
                for (size_t i = 0; i < anchors->keys.size(); ++i) {
                    const int anchor = (int)i + 1;
                    const bool audible = anchors->pair[0] == anchor || anchors->pair[1] == anchor;
                    for (auto& key : anchors->keys[i])
                        if (key) update(*key, key->photo.listener, audible, anchor);
                }
        }
    }

    // R080-F6: one control period of a set that holds a pose-graph bank. Until the graph renders (a bank that
    // joined a playing set fills its shared lanes first) node 0 and the keys play as before the bank, at the
    // listener; the node photos are only fed. Rendering, the two node photos of the pair play at the listener
    // (R080-F8, below).
    void motionGraphPeriod(MotionStateSet& set, int bank, Vec3 listener, MotionSourcePower* basePower) noexcept {
        auto& control = set.graphControl;
        const auto& graph = *control.bank;
        const auto& poses = graph.graph;
        motionGraphControl(set, listener);
        const bool active = control.active;
        const auto audibleNode = [&](int node) {
            return active && (control.pair[0] == node || control.pair[1] == node);
        };
        const auto opens = [&](int i, int room) {
            return room >= 0 && (poses.apertures[(size_t)i].nearRoom == room || poses.apertures[(size_t)i].farRoom == room);
        };
        // The opening of a node photo: a threshold or outside node has its own; a room node takes the opening of the
        // edge it plays on, else the committed opening of its room. One field and one layout per photo, so a change
        // of the located opening only moves the pair (slewed), never the gains of a photo already playing.
        const auto apertureOf = [&](int node) {
            const auto& pose = poses.nodes[(size_t)node];
            if (pose.aperture >= 0) return pose.aperture;
            if (control.edge >= 0 && (control.pair[0] == node || control.pair[1] == node))
                return poses.edges[(size_t)control.edge].aperture;
            if (control.aperture >= 0 && control.aperture < poses.apertureCount && opens(control.aperture, pose.room))
                return control.aperture;
            for (int i = 0; i < poses.apertureCount; ++i)
                if (opens(i, pose.room)) return i;
            return control.aperture;
        };
        const auto view = [&](int node, int key) {
            MotionSpatialView spatial;
            const int i = apertureOf(node);
            if (!active || i < 0 || i >= poses.apertureCount) return spatial;
            const auto& aperture = poses.apertures[(size_t)i];
            spatial.layout = &aperture.layout;
            spatial.position = control.lastListener;
            spatial.shadow = control.shadows[(size_t)i];
            if (poses.nodes[(size_t)node].kind == MotionPoseKind::Room) {
                // A room photo: the listener hears the far side through whichever opening of the room it faces.
                for (int j = 0; j < poses.apertureCount; ++j)
                    if (opens(j, poses.nodes[(size_t)node].room))
                        spatial.shadow = std::min(spatial.shadow, control.shadows[(size_t)j]);
            }
            if (aperture.farRoom < 0) {
                const auto& fields = graph.exteriorFields[(size_t)i];
                if ((size_t)key < fields.size()) {
                    const auto& field = fields[(size_t)key].amplitudes.empty() ? fields[0] : fields[(size_t)key];
                    if (!field.amplitudes.empty()) {
                        spatial.exterior = &field;
                        spatial.reference = graph.exteriorReference[(size_t)node][(size_t)key][(size_t)i];
                    }
                }
            }
            return spatial;
        };
        // A photo that joins the pair enters with no weight: its gains take their target at once instead of slewing
        // from the values of its last turn (or from unity), which the growing weight would otherwise play.
        const float maxStep = motionMaxStep;
        const auto entering = [&](int node, bool audible) {
            motionMaxStep = audible && active && !control.heard[(size_t)node] ? std::numeric_limits<float>::max() : maxStep;
        };
        // R080-F8: a rendering photo without an exterior field is heard at the listener, not at its pose. The pair
        // interpolates along its chain (the line between the two node poses at the pair's weight), so the late field of
        // each photo's own grid moves it from that chain point to the listener: across the room beside an opening,
        // where the chain does not reach (one node plays there), it takes the whole step; on the chain, none. Bounded
        // (kMotionGraphFieldLower/Upper): the coarse grid of a closed key is sparse. An exterior field already places
        // its photo at the listener (as the anchors). Before the graph renders node 0 plays at the listener as before.
        const Vec3 from = poses.nodes[(size_t)control.pair[0]].pose, to = poses.nodes[(size_t)control.pair[1]].pose;
        const Vec3 chain = from + (to - from) * (double)control.position;
        struct Heard { Vec3 at; float lower = .126f, upper = 3.98f; const Vec3* reference = nullptr; };
        const auto heard = [&](const MotionPhoto& photo, const MotionSpatialView& spatial) {
            if (!active) return Heard{listener};
            if (spatial.exterior) return Heard{photo.listener};
            return Heard{listener, kMotionGraphFieldLower, kMotionGraphFieldUpper, &chain};
        };
        const bool useBase = !active || audibleNode(0);
        const auto baseView = view(0, 0);
        const auto base = heard(motionPhotos[bank], baseView);
        entering(0, useBase);
        motionUpdateGains(motionPhotos[bank], motionGains[bank], motionFields[bank], base.at, basePower,
                          set.alternate != 0, useBase, active ? &baseView : nullptr, base.lower, base.upper, base.reference);
        for (size_t k = 0; k < set.keys.size(); ++k) {
            auto& key = set.keys[k];
            if (!key) continue;
            const auto keyView = view(0, (int)k);
            const auto at = heard(key->photo, keyView);
            motionUpdateGains(key->photo, key->gains, key->fields, at.at,
                              key->sourcePower.empty() ? nullptr : key->sourcePower.data(), true, useBase,
                              active ? &keyView : nullptr, at.lower, at.upper, at.reference);
        }
        control.heard[0] = useBase;
        for (int node = 1; node < poses.nodeCount; ++node) {
            const bool audible = audibleNode(node);
            entering(node, audible);
            for (size_t k = 0; k < graph.keys[(size_t)node].size(); ++k) {
                const auto& key = graph.keys[(size_t)node][k];
                if (!key) continue;
                const auto keyView = view(node, (int)k);
                // A silent photo keeps its pose (motionUpdateGains returns before its fields).
                const auto at = audible ? heard(key->photo, keyView) : Heard{key->photo.listener};
                motionUpdateGains(key->photo, key->gains, key->fields, at.at,
                                  key->sourcePower.empty() ? nullptr : key->sourcePower.data(), true, audible,
                                  audible ? &keyView : nullptr, at.lower, at.upper, at.reference);
            }
            control.heard[(size_t)node] = audible;
        }
        motionMaxStep = maxStep;
    }

    void motionEqualize(const TailConv& t, const Slot& slot, int r, int bank) const noexcept {
        if (bank >= 0) motionEqualize(t, slot, r, motionGains[bank]);
    }

    // snap (R080-F6): a graph node photo that joins the pair this block starts at its target equalizer instead of
    // ramping from the values of its last turn.
    void motionEqualize(const TailConv& t, const Slot& slot, int r, const MotionGains& gains, bool snap = false) const noexcept {
        if (!slot.partitions) return;
        const auto& wins = gains.windows;
        size_t winIdx = 0;
        if (shared) {
            const int outCh = t.bakeSource >= 0 ? t.bakeSource : r;
            winIdx = (size_t)std::clamp(outCh, 0, R - 1);
        } else {
            const size_t sr = (size_t)std::max(0, t.bakeSource) * (size_t)R + (size_t)r;
            winIdx = wins.size() > sr ? sr : (size_t)std::clamp(t.bakeSource, 0, (int)wins.size() - 1);
        }
        const auto& target = wins[winIdx];
        auto& previous = slot.bakeEqGain[(size_t)r];
        if (snap) previous = target;
        eqOldWin = previous;
        eqNewWin = previous = target;
        eqSlot = &slot;
        eqR = r;
        eqPending = true;
    }

    void motionNeutralize(const Slot& slot, int r) const noexcept {
        if (!slot.partitions || slot.bakeEqGain.size() <= (size_t)r) return;
        auto& previous = slot.bakeEqGain[(size_t)r];
        MotionEnvelope neutral;
        for (auto& window : neutral) window.fill(1.f);
        if (previous == neutral) return;
        eqOldWin = previous;
        eqNewWin = previous = neutral;
        eqSlot = &slot;
        eqR = r;
        eqPending = true;
    }

    void motionAccumulateSlice(TailConv& t, int r, int q, bool fresh = false) const {
        const auto& slot = t.slot[fresh ? t.hoSlot : t.cur];
        const int first = fresh ? t.motionFreshSplit[q] : t.motionSplit[q];
        const int last = fresh ? t.motionFreshSplit[q + 1] : t.motionSplit[q + 1];
        const int head = q == 3 ? t.head : (t.head + 1) % t.P;
        const float* fdlRe = fresh ? t.freshRe.data() : t.fdlRe.data();
        const float* fdlIm = fresh ? t.freshIm.data() : t.fdlIm.data();
        const uint8_t* fdlNz = fresh ? t.freshNz.data() : t.fdlNz.data();
        float* preRe = fresh ? t.motionFreshPreRe.data() : t.motionPreRe.data();
        float* preIm = fresh ? t.motionFreshPreIm.data() : t.motionPreIm.data();
        motionAccumulateWindows(t, slot, r, first, last, q, fdlRe, fdlIm, fdlNz, head, t.P, preRe, preIm);
    }

    void motionAccumulateWindows(const TailConv& t, const Slot& slot, int r, int first, int last, int q,
                                 const float* fdlRe, const float* fdlIm, const uint8_t* fdlNz,
                                 int head, int partitions, float* preRe, float* preIm) const {
        int windowStart = 0;
        for (int w = 0; w < kBakeWinCount; ++w) {
            const int windowEnd = std::min(slot.partitions, eqWinEndK[(size_t)w]);
            const int lo = std::max(windowStart, first), hi = std::min(windowEnd, last);
            const size_t offset = ((size_t)r * kBakeWinCount + w) * t.bins;
            float* re = preRe + offset;
            float* im = preIm + offset;
            if (hi > lo)
                accumulateFdlRangeAdd(t, slot, r, lo, hi, fdlRe, fdlIm, fdlNz, head, re, im, partitions);
            if (q == 3 && windowStart == 0 && windowEnd > 0)
                accumulateFdlRangeAdd(t, slot, r, 0, 1, fdlRe, fdlIm, fdlNz, head, re, im, partitions);
            windowStart = windowEnd;
        }
    }

    // Shared feed: both photos have their own per-source, per-channel ramp and physical
    // normalization. The causal handover only scales each mixed feed once.
    void motionSharedFeed(int r, const std::vector<int>& sources, int ph, int n, int bank, float* out) noexcept {
        const auto& base = bank >= 0 ? motionPhotos[bank].feed : lateGuse;
        motionSharedFeed(r, sources, ph, n, base, bank >= 0 ? &motionGains[bank] : nullptr, out);
    }

    void motionSharedFeed(int r, const std::vector<int>& sources, int ph, int n,
                          const std::vector<float>& base, const MotionGains* gains, float* out) noexcept {
        std::fill_n(out, n, 0.f);
        for (int s : sources) {
            const size_t rs = (size_t)r * (size_t)S + (size_t)s;
            const float* anchor = &base[rs * 8];
            const size_t gainIdx = (gains && gains->feedStart.size() >= (size_t)R * (size_t)S)
                ? rs : (size_t)s;
            float g[NB], dg[NB];
            for (int band = 0; band < NB; ++band) {
                const float start = gains ? gains->feedStart[gainIdx][band] : 1.f;
                const float step = gains ? gains->feedStep[gainIdx][band] : 0.f;
                const float scale = gains && gains->absoluteFeed ? 1.f : anchor[band];
                g[band] = scale * (start + step * ph);
                dg[band] = scale * step;
            }
            const auto& ring = srcs[(size_t)s]->ring;
            const size_t first = (size_t)gcount & ringMask;
            int j = 0;
#if VERB_REQUIRE_AVX2
            if (first + (size_t)n <= ringMask + 1) {
                const auto vg = _mm256_setr_ps(g[0], g[1], g[2], g[3], g[4], g[5], g[6], 0.f);
                const auto vd = _mm256_setr_ps(dg[0], dg[1], dg[2], dg[3], dg[4], dg[5], dg[6], 0.f);
                const float* f = ring.data() + first * 8;
                for (; j + 4 <= n; j += 4, f += 32) {
                    const auto a = _mm256_fmadd_ps(vd, _mm256_set1_ps((float)j), vg);
                    const auto b = _mm256_fmadd_ps(vd, _mm256_set1_ps(float(j + 1)), vg);
                    const auto c = _mm256_fmadd_ps(vd, _mm256_set1_ps(float(j + 2)), vg);
                    const auto d = _mm256_fmadd_ps(vd, _mm256_set1_ps(float(j + 3)), vg);
                    const auto x = _mm256_hadd_ps(_mm256_mul_ps(a, _mm256_loadu_ps(f)), _mm256_mul_ps(b, _mm256_loadu_ps(f + 8)));
                    const auto y = _mm256_hadd_ps(_mm256_mul_ps(c, _mm256_loadu_ps(f + 16)), _mm256_mul_ps(d, _mm256_loadu_ps(f + 24)));
                    const auto sum = _mm256_hadd_ps(x, y);
                    const auto four = _mm_add_ps(_mm256_castps256_ps128(sum), _mm256_extractf128_ps(sum, 1));
                    _mm_storeu_ps(out + j, _mm_add_ps(_mm_loadu_ps(out + j), four));
                }
            }
#endif
            for (; j < n; ++j) {
                const float* f = ring.data() + (((size_t)gcount + j) & ringMask) * 8;
                float value = 0.f;
                for (int b = 0; b < NB; ++b)
                    value += f[b] * (g[b] + dg[b] * j);
                out[j] += value;
            }
        }
    }

    float motionInputWeight(const TailConv& t, int sample) const noexcept {
        const double u = std::min(1., double(gcount + sample - t.inputStart) / (t.inputFadeBlocks * B));
        return static_cast<float>(.5 - .5 * std::cos(kPi * u));
    }

    void motionSharedInput(int ph, int n) noexcept {
        const bool frozen = requestedFreeze.load(std::memory_order_relaxed);
        const bool stateDsp = motionStateDsp();
        const bool boundedPhoto = (motionActive >= 0 && motionPhotos[motionActive].sampleLimit)
            || (motionIncoming >= 0 && motionPhotos[motionIncoming].sampleLimit);
        uint64_t fadeStart = 0;
        int fadeBlocks = 0;
        for (auto& conv : sconv) {
            auto& t = *conv;
            const int r = t.bakeSource;
            const auto& sources = groupSources[(size_t)t.group];
            const int incoming = t.hoSlot >= 0 ? motionIncoming : -1;
            const int active = motionIncoming >= 0 && incoming < 0 ? motionIncoming : motionActive;
            float* old = motionFeedScratch.data();
            float* fresh = motionFeedScratch.data() + cfg.ctrlInterval;
            float* fade = boundedPhoto && incoming >= 0 ? fresh + cfg.ctrlInterval : nullptr;
            if (fade && (fadeBlocks != t.inputFadeBlocks || fadeStart != t.inputStart)) {
                fadeStart = t.inputStart;
                fadeBlocks = t.inputFadeBlocks;
                for (int j = 0; j < n; ++j) fade[j] = motionInputWeight(t, j);
            }
            const bool oldMuted = (fade && fade[0] == 1.f) || (active >= 0 && r >= motionPhotos[active].tailChannels(R));
            const bool freshMuted = incoming < 0 || r >= motionPhotos[incoming].tailChannels(R);
            if (!frozen) {
                if (!oldMuted) motionSharedFeed(r, sources, ph, n, active, old);
                if (!freshMuted) motionSharedFeed(r, sources, ph, n, incoming, fresh);
            }
            for (int j = 0; j < n; ++j) {
                const size_t sample = (gcount + j) % B;
                float w = 0.f;
                if (incoming >= 0) {
                    w = fade ? fade[j] : motionInputWeight(t, j);
                    t.freshIn[sample] = (frozen || freshMuted) ? 0.f : w * fresh[j];
                }
                t.inAcc[sample] = (frozen || oldMuted) ? 0.f : (1.f - w) * old[j];
            }
            if (stateDsp) motionStateSharedInput(t, sources, active, incoming, ph, n, frozen, fade);
        }
    }
