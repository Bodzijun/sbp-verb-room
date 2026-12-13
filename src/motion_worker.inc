    static void initMotionSlotEq(Slot& slot, int receivers) {
        slot.bakeEqGain.assign((size_t)receivers, {});
        for (auto& envelope : slot.bakeEqGain)
            for (auto& window : envelope) window.fill(1.f);
        slot.bakeEqLp.assign((size_t)receivers, {});
        slot.bakeEqSeen.assign((size_t)receivers, ~0ull);
    }

    void prepareMotionSlot(TailConv& t, int index) {
        auto& slot = t.slot[index];
        const size_t scratch = (size_t)t.R * kBakeWinCount * t.bins;
        if (t.motionPreRe.empty()) {
            t.motionPreRe.resize(scratch);
            t.motionPreIm.resize(scratch);
        }
        if (t.motionFreshPreRe.empty()) {
            t.motionFreshPreRe.resize(scratch);
            t.motionFreshPreIm.resize(scratch);
        }
        if (shared) initMotionSlotEq(slot, 1);
        std::fill(t.freshPrev.begin(), t.freshPrev.end(), 0.f);
        std::fill(t.freshIn.begin(), t.freshIn.end(), 0.f);
        std::fill(t.freshNz.begin(), t.freshNz.end(), uint8_t(0));
    }

    void motionPreparePose(const World& world, MotionPhoto& photo, double (&lst)[4],
                           std::vector<std::array<double, 4>>& poses, std::vector<Transducer>& receivers,
                           const Vec3* anchor = nullptr) {
        const auto& scene = world.sc;
        Vec3 listener = scene.listenerPos;
        if (!scene.hasListener) {
            listener = {};
            for (const auto& receiver : scene.receivers) listener = listener + receiver.pos;
            listener = listener * (1. / R);
        }
        if (anchor) listener = *anchor;
        lst[0] = listener.x; lst[1] = listener.y; lst[2] = listener.z;
        lst[3] = scene.hasListener ? scene.listenerYaw : yaw0;
        SurfaceSideHist listenerSide;
        resolvePose4(world.geo, world.serial, listenerSide, lst, lst);
        photo.listener = {lst[0], lst[1], lst[2]};
        photo.sources = scene.sources;
        poses.resize((size_t)S);
        for (int s = 0; s < S; ++s) {
            auto& source = photo.sources[(size_t)s];
            auto& pose = poses[(size_t)s];
            pose = {source.pos.x, source.pos.y, source.pos.z, source.azimuthDeg};
            SurfaceSideHist side;
            resolvePose4(world.geo, world.serial, side, pose.data(), pose.data());
            source.pos = {pose[0], pose[1], pose[2]};
        }
        resolvedReceivers(world.geo, lst, receivers, !shared);
    }

    std::shared_ptr<const MotionGrid> motionBuildGrid(const World& world, const MotionPhoto& photo,
                                                      const std::vector<Transducer>& receivers,
                                                      const std::function<bool()>& cancelled) {
        if (p7Enabled) p7.motionGridBuilds.fetch_add(1, std::memory_order_relaxed);
        Vec3 emitterAnchor = photo.sources.empty() ? photo.listener : photo.sources.front().pos;
        if (shared && photo.sources.size() > 1) {
            Vec3 sum{};
            for (const auto& src : photo.sources) sum = sum + src.pos;
            const Vec3 centroid = sum * (1. / static_cast<double>(photo.sources.size()));
            if (isInsideEnclosure(world.geo, centroid)) {
                emitterAnchor = centroid;
            } else {
                double bestDist = 1e30;
                for (const auto& src : photo.sources) {
                    const double d = norm(src.pos - centroid);
                    if (d < bestDist) { bestDist = d; emitterAnchor = src.pos; }
                }
            }
        }
        return std::make_shared<MotionGrid>(world.geo, emitterAnchor, photo.listener,
            cfg.erOrder, std::clamp(cfg.tailRays, 4000, 16000), tailExecution(cancelled), receivers);
    }

    void motionPrepareFields(MotionPhoto& photo) const {
        photo.listenerChannelEnvelopes.resize((size_t)R);
        photo.listenerEnvelope = photo.grid->listenerFieldAndChannels(
            photo.listener, photo.listenerChannelEnvelopes.data(), R);
        photo.envelopes.reserve((size_t)S);
        photo.channelEnvelopes.resize((size_t)S * (size_t)R);
        for (int s = 0; s < S; ++s) {
            const auto& source = photo.sources[(size_t)s];
            MotionEnvelope* chBase = &photo.channelEnvelopes[(size_t)s * (size_t)R];
            auto envelope = photo.grid->sourceFieldAndChannels(source.pos, chBase, R);
            photo.grid->applyCloseness(envelope, source, photo.listener, chBase, R);
            photo.envelopes.push_back(envelope);
        }
    }

    void storeSharedMotionWindows(MotionPhoto& photo, const std::vector<TailHist>& hist) const {
        for (int s = 0; s < S; ++s) {
            const auto& h = hist[(size_t)s];
            if ((int)h.h.size() < R) continue;
            for (int r = 0; r < R; ++r)
                for (int b = 0; b < NB; ++b) {
                    const auto& bins = h.h[(size_t)r][(size_t)b];
                    for (size_t k = 0; k < bins.size(); ++k) {
                        const double tSec = ((double)k + 0.5) * h.binDur;
                        int w = 0;
                        while (w + 1 < kBakeWinCount && tSec >= kBakeWinEndSec[w]) ++w;
                        photo.photoWinEnergy[(size_t)s * (size_t)R + (size_t)r][w][b] += static_cast<float>(bins[k]);
                    }
                }
        }
    }

    void buildBaseMotionPhoto(const World& world, MotionPhoto& photo, const std::vector<Transducer>& receivers,
                              const std::function<bool()>& cancelled, size_t* budget) {
        const auto& scene = world.sc;
        if (shared) {
            if (!sharedRebuild(false, nullptr, cancelled, false, 0, &photo, nullptr, nullptr, budget))
                throw std::runtime_error("Motion photo superseded");
        } else {
            Scene sceneAtPhoto = scene;
            sceneAtPhoto.length = photo.length;
            photo.slots.reserve((size_t)S);
            for (int s = 0; s < S; ++s) {
                const auto& t = motionConv(s);
                const int slot = (t.curAtomic.load(std::memory_order_acquire) + 1) % 3;
                buildTail(s, sceneAtPhoto, photo.sources[(size_t)s], receivers, slot, world.serial,
                          cancelled, false, false, true, nullptr, budget, nullptr, &photo);
                photo.slots.push_back(slot);
            }
        }
        if (cancelled()) throw std::runtime_error("Motion photo superseded");
        photo.photoWinEnergy.assign((size_t)S * (size_t)R, MotionEnvelope{});
        if (!shared) {
            for (int s = 0; s < S; ++s) {
                const auto& t = motionConv(s);
                const auto& slot = t.slot[photo.slots[(size_t)s]];
                if (slot.bakeWinEnergy.size() >= (size_t)kBakeWinCount * (size_t)R * NB) {
                    for (int r = 0; r < R; ++r)
                        for (int w = 0; w < kBakeWinCount; ++w)
                            for (int b = 0; b < NB; ++b)
                                photo.photoWinEnergy[(size_t)s * (size_t)R + (size_t)r][w][b] =
                                    static_cast<float>(slot.bakeWinEnergy[((size_t)w * (size_t)R + (size_t)r) * NB + b]);
                }
            }
        } else if (srcHist.size() >= (size_t)S) storeSharedMotionWindows(photo, srcHist);
    }

    size_t motionPhotoBound(const World& world) const noexcept {
        size_t result = MotionGrid::memoryBound(world.sc.walls.size(), std::min(R, kMaxMotionChannels))
            + (size_t)(R + S + 2 * R * S) * sizeof(MotionEnvelope)
            + (size_t)S * sizeof(Transducer)
            + (size_t)(shared ? R : S) * sizeof(int) + (shared ? (size_t)R * S * 8 * sizeof(float) : 0u);
        for (const auto& source : world.sc.sources)
            result += source.name.capacity() + source.instrument.capacity() + 2;
        return result;
    }

    size_t motionPhotoBytes(const MotionPhoto& photo) const noexcept {
        return motionFieldBytes(photo) + memoryFor(photo.slots);
    }

    size_t motionFieldBytes(const MotionPhoto& photo) const noexcept {
        size_t bytes = photo.grid ? photo.grid->memoryBytes() : 0u;
        bytes += memoryFor(photo.listenerChannelEnvelopes) + memoryFor(photo.sources)
            + memoryFor(photo.envelopes) + memoryFor(photo.channelEnvelopes)
            + memoryFor(photo.photoWinEnergy) + memoryFor(photo.feed);
        for (const auto& source : photo.sources)
            bytes += source.name.capacity() + source.instrument.capacity() + 2;
        return bytes;
    }

    size_t motionBaseBytes(const MotionPhoto& photo) const noexcept {
        size_t bytes = sizeof(MotionPhoto) + motionPhotoBytes(photo);
        for (size_t i = 0; i < photo.slots.size(); ++i) {
            const auto& slot = motionConv((int)i).slot[photo.slots[i]];
            bytes += memoryFor(slot.re) + memoryFor(slot.im);
        }
        return bytes;
    }

    // Count both resident banks, including the previous bank until reclamation.
    // Stock Motion's buffers and the key-0 fallback
    // are already provisioned by the engine; a state set also charges its base photo.
    size_t motionStateBytes() const noexcept {
        size_t bytes = 0;
        for (int i = 0; i < 2; ++i)
            if (motionStateSets[i]) {
                const auto& set = *motionStateSets[i];
                bytes += set.bytes + (set.alternate ? motionBaseBytes(motionPhotos[i]) : 0u);
            }
        return bytes;
    }

    size_t motionLaneCount() const noexcept {
        // Capacity follows a live stem split without a rebuild or callback allocation.
        return shared ? (size_t)R * EngineConfig::maxGroups : (size_t)S;
    }

    size_t motionPowerCacheSize() const noexcept {
        return shared && R > 1 && R <= kMaxMotionChannels ? (size_t)S : 0u;
    }

    size_t motionKeyOverhead(const World& world) const noexcept {
        const size_t rows = shared ? motionLaneCount() : (size_t)S * R;
        const size_t bins = (size_t)((B + 16) & ~15);
        const size_t eq = 2 * sizeof(MotionEnvelope) + sizeof(uint64_t);
        const size_t gains = (shared ? (size_t)R : rows) * sizeof(MotionEnvelope)
            + (shared ? (size_t)S * R * 3 * sizeof(std::array<float, NB>) : 0u);
        return sizeof(MotionStateKey) + motionPhotoBound(world) + gains
            + (size_t)(shared ? R : S) * sizeof(Slot) + (size_t)S * sizeof(MotionFieldCache::Source)
            + motionPowerCacheSize() * sizeof(MotionSourcePower)
            + motionLaneCount() * sizeof(MotionStateLane)
            + rows * (2 * kBakeWinCount * bins * sizeof(float) + eq)
            + (shared ? motionLaneCount() * (2 * B * sizeof(float) + 1) : 0u);
    }

    void reserveMotionSpectra(size_t& remaining, size_t samples, bool withHistory, int tailChannels) const {
        const size_t history = withHistory ? (size_t)tailChannels * EngineConfig::maxGroups : 0u;
        const size_t rows = (size_t)tailChannels + history;
        reserveStateSpectra(remaining, samples, rows);
        if (withHistory) {
            const size_t flags = history * std::min((size_t)tailPartitionsMax, (samples - 1) / (size_t)B);
            if (flags > remaining) throw StateMemoryBudgetExceeded{};
            remaining -= flags;
        }
    }

    void initializeMotionKey(MotionStateKey& key) {
        auto& gains = key.gains;
        gains.windows.resize(shared ? (size_t)R : (size_t)S * R);
        if (shared) {
            gains.feed.resize((size_t)R * S);
            gains.feedStart.resize((size_t)R * S);
            gains.feedStep.resize((size_t)R * S);
        }
        resetMotionGains(gains, &key.photo);
        key.fields.source.resize((size_t)S);
        key.sourcePower.resize(motionPowerCacheSize());
        key.lanes.resize(motionLaneCount());
        for (size_t row = 0; row < key.lanes.size(); ++row) {
            if (shared && row % R >= (size_t)key.photo.tailChannels(R)) continue;
            auto& lane = key.lanes[row];
            auto& spectrum = key.tail.slots[shared ? row % R : row];
            const int receivers = shared ? 1 : R;
            Slot& slot = shared ? lane.projection : spectrum;
            if (shared) {
                slot.shareImpulse(spectrum);
                const size_t p = (size_t)std::max(1, spectrum.partitions);
                const size_t bins = (size_t)((B + 16) & ~15);
                lane.re.resize(p * bins);
                lane.im.resize(lane.re.size());
                lane.nonzero.resize(p);
                lane.prev.resize((size_t)B);
                lane.input.resize((size_t)B);
            }
            initMotionSlotEq(slot, receivers);
            const size_t scratch = (size_t)receivers * kBakeWinCount * ((B + 16) & ~15);
            lane.preRe.resize(scratch);
            lane.preIm.resize(scratch);
        }
    }

    std::unique_ptr<MotionStateKey> cloneMotionStateKey(const MotionStateKey& key) {
        auto copy = std::make_unique<MotionStateKey>();
        copy->photo = key.photo;
        copy->tail.samples = key.tail.samples;
        copy->tail.slots.resize(key.tail.slots.size());
        for (size_t i = 0; i < key.tail.slots.size(); ++i) {
            const auto& slot = key.tail.slots[i];
            auto& target = copy->tail.slots[i];
            target.samples = slot.samples;
            target.partitions = slot.partitions;
            target.re = slot.re;
            target.im = slot.im;
        }
        initializeMotionKey(*copy);
        return copy;
    }

    void cloneMotionAnchors(MotionStateSet& set, const MotionAnchorBank& anchors) {
        set.anchors = std::make_unique<MotionAnchorBank>();
        auto& copy = *set.anchors;
        copy.layout = anchors.layout;
        copy.exteriorFields = anchors.exteriorFields;
        copy.keyCorrelation = anchors.keyCorrelation;
        copy.anchorCorrelation = anchors.anchorCorrelation;
        copy.gains.resize((size_t)B);
        copy.bytes = sizeof(MotionAnchorBank) + memoryFor(copy.gains);
        copy.bytes += memoryFor(copy.exteriorFields);
        for (const auto& field : copy.exteriorFields) copy.bytes += memoryFor(field.amplitudes);
        if (anchors.liveFeed) {
            copy.liveFeed = std::make_unique<MotionAnchorBank::SourceFeed[]>((size_t)S);
            copy.bytes += (size_t)S * sizeof(MotionAnchorBank::SourceFeed);
            for (int s = 0; s < S; ++s)
                for (int a = 0; a < copy.layout.poseCount; ++a)
                    for (size_t k = 0; k < kMaxStateKeys; ++k) {
                        if (const auto value = anchors.liveFeed[s].frames[(size_t)a][k].read())
                            copy.liveFeed[s].frames[(size_t)a][k].write(*value);
                    }
        }
        for (int anchor = 1; anchor < copy.layout.poseCount; ++anchor) {
            const size_t a = (size_t)anchor - 1;
            copy.keyGains[a].resize((size_t)B);
            copy.bytes += memoryFor(copy.keyGains[a]);
            for (size_t k = 0; k < copy.keys[a].size(); ++k) {
                if (const auto& key = anchors.keys[a][k]) {
                    copy.keys[a][k] = cloneMotionStateKey(*key);
                    copy.bytes += motionKeyBytes(*copy.keys[a][k]);
                }
            }
        }
        set.bytes += copy.bytes;
    }

    size_t motionKeyBytes(const MotionStateKey& key) const noexcept {
        size_t bytes = sizeof(key) + motionFieldBytes(key.photo) + memoryFor(key.tail.slots)
            + memoryFor(key.gains.windows) + memoryFor(key.gains.feed) + memoryFor(key.gains.feedStart)
            + memoryFor(key.gains.feedStep) + memoryFor(key.fields.source) + memoryFor(key.lanes)
            + memoryFor(key.sourcePower);
        const auto eqBytes = [](const Slot& slot) {
            return memoryFor(slot.bakeEqGain) + memoryFor(slot.bakeEqLp) + memoryFor(slot.bakeEqSeen);
        };
        for (const auto& slot : key.tail.slots)
            bytes += memoryFor(slot.re) + memoryFor(slot.im) + eqBytes(slot);
        for (const auto& lane : key.lanes)
            bytes += memoryFor(lane.re) + memoryFor(lane.im) + memoryFor(lane.nonzero)
                + memoryFor(lane.prev) + memoryFor(lane.input) + memoryFor(lane.preRe)
                + memoryFor(lane.preIm) + eqBytes(lane.projection);
        return bytes;
    }

    bool hasAmbisonicMotionReceivers() const noexcept {
        if (!coincidentOmni) return false;
        for (const auto& receiver : rcvLocal)
            if (receiver.pos.x != 0. || receiver.pos.y != 0. || receiver.pos.z != 0.) return false;
        if (R == 9 || R == 16) {
            for (int r = 0; r < R; ++r)
                if (rcvLocal[(size_t)r].shIndex != r) return false;
            return true;
        }
        if (R != 4) return false;
        for (int r = 0; r < R; ++r)
            if (rcvLocal[(size_t)r].shIndex != -1 || rcvLocal[(size_t)r].pattern != (r == 0 ? 0. : 1.))
                return false;
        const auto& y = rcvLocal[1];
        const auto& z = rcvLocal[2];
        const auto& x = rcvLocal[3];
        return y.elevationDeg == 0. && x.elevationDeg == 0. && z.elevationDeg == 90.
            && std::abs(std::remainder(y.azimuthDeg - x.azimuthDeg - 90., 360.)) < 1.e-6;
    }

    bool motionSceneStatesCpuLimited(const World& world) const noexcept {
        if ((!shared && !world.exteriorMotionDoor()) || !world.pauseBake || sr < 88200. || cfg.motionCallbackFrames <= 0) return false;
        if (R == 4 && ambisonicReceivers) return cfg.motionCallbackFrames <= 128;
        return cfg.motionCallbackFrames < 512 && (R == 2 || ambisonicReceivers);
    }

    double motionPhotoLength(const World& world, const MotionPhoto& photo, const double* listener,
                             const std::vector<Transducer>& receivers, const std::function<bool()>& cancelled,
                             const std::vector<std::array<double, 4>>& poses) {
        if (!photo.sampleLimit) return settledTailLength(world, listener, receivers, cancelled, &poses);
        const double maxLength = photo.sampleLimit / sr;
        // A length probe can only extend the authored minimum. Skip it when the cap already applies.
        if (maxLength <= std::max(.2, world.lengthProbe.length)) return maxLength;
        return std::min(maxLength, settledTailLength(world, listener, receivers, cancelled, &poses));
    }

    std::unique_ptr<MotionStateKey> buildMotionStateKey(const World& base, int index, size_t remaining,
                                                        const std::function<bool()>& cancelled, const MotionPhoto& basePhoto,
                                                        const Vec3* anchor = nullptr) {
        const auto& axis = base.lengthProbe.stateAxes.front();
        auto authored = buildStateKeyScene(base.lengthProbe, axis.id, axis.keys[(size_t)index].index);
        World world(authored, maxWalls, base.tailAbsorption);
        world.serial = base.serial;
        const size_t overhead = motionKeyOverhead(world);
        if (overhead > remaining) throw StateMemoryBudgetExceeded{};
        size_t spectra = remaining - overhead;
        const size_t rows = shared ? (size_t)basePhoto.tailChannels(R) * (1u + EngineConfig::maxGroups) : (size_t)S * R;
        auto key = std::make_unique<MotionStateKey>();
        auto& photo = key->photo;
        photo.scene = world.serial;
        photo.sampleLimit = basePhoto.sampleLimit;
        photo.channelLimit = basePhoto.channelLimit;
        photo.zonedFeed = basePhoto.zonedFeed;
        double lst[4];
        std::vector<std::array<double, 4>> poses;
        std::vector<Transducer> receivers;
        motionPreparePose(world, photo, lst, poses, receivers, anchor);
        photo.length = motionPhotoLength(world, photo, lst, receivers, cancelled, poses);
        if (stateSpectrumBytes((size_t)std::ceil(photo.length * sr), rows) > spectra)
            throw StateMemoryBudgetExceeded{};
        photo.grid = motionBuildGrid(world, photo, receivers, cancelled);
        if (cancelled()) throw std::runtime_error("Motion key superseded");
        motionPrepareFields(photo);
        photo.photoWinEnergy.resize((size_t)S * R);
        key->tail.slots.resize((size_t)(shared ? R : S));
        if (shared) {
            if (!sharedRebuild(true, nullptr, cancelled, false, 0, &photo, &key->tail, &world, &spectra))
                throw std::runtime_error("Motion key superseded");
        } else {
            Scene sceneAtPhoto = world.sc;
            sceneAtPhoto.length = photo.length;
            for (int s = 0; s < S; ++s)
                buildTail(s, sceneAtPhoto, photo.sources[(size_t)s], receivers, 0, world.serial,
                          cancelled, false, false, true, &key->tail.slots[(size_t)s], &spectra,
                          photo.photoWinEnergy.data() + (size_t)s * R, &photo);
        }
        for (const auto& slot : key->tail.slots)
            key->tail.samples = std::max(key->tail.samples, slot.samples);
        initializeMotionKey(*key);
        if (motionKeyBytes(*key) > remaining) throw StateMemoryBudgetExceeded{};
        return key;
    }

    void correlateMotionKeys(MotionStateSet& set, const MotionPhoto& base) const {
        const auto spectrum = [&](int key, int voice) -> const Slot& {
            if (const auto& state = set.keys[(size_t)key]) return state->tail.slots[(size_t)voice];
            return motionConv(voice).slot[base.slots[(size_t)voice]];
        };
        for (size_t i = 1; i < set.world->sc.stateAxes.front().keys.size(); ++i) {
            if (!set.keys[i - 1] && !set.keys[i]) continue;
            set.correlation[i - 1] = tailSpectrumCorrelation([&](int voice) {
                return std::tie(spectrum((int)i - 1, voice), spectrum((int)i, voice));
            });
        }
    }

    MotionExteriorField buildMotionExteriorField(const World& world, const MotionPhoto& photo,
                                                  const MotionAnchorLayout& layout,
                                                  const std::function<bool()>& cancelled) {
        MotionExteriorField field;
        field.place(layout);
        std::vector<Transducer> probes;
        probes.reserve(field.cells);
        for (double depth : field.depth)
            for (double across : field.across) {
                Transducer probe;
                // The exact threshold belongs to the indoor wall-side history.
                const double offset = depth == 0. ? -.002 : depth;
                probe.pos = layout.opening + layout.normal * offset + layout.tangent * across;
                probe.pattern = 0.;
                probes.push_back(std::move(probe));
            }
        field.amplitudes.resize((size_t)S * field.cells);
        Scene scene = world.sc;
        scene.length = photo.length;
        const int rays = 2 * std::clamp(cfg.tailRays, 4000, 48000);
        const auto execution = tailExecution(cancelled, 4u);
        for (int s = 0; s < S; ++s) {
            scene.seed = world.sc.seed + 131 * s;
            const auto hist = traceTailWindows(scene, photo.sources[(size_t)s], probes, cfg.erOrder,
                                               rays, kBakeWinEndSec, kBakeWinCount, execution, 0.);
            if (cancelled()) throw std::runtime_error("Motion exterior field superseded");
            for (size_t i = 0; i < field.cells; ++i)
                for (int b = 0; b < NB; ++b)
                    for (int w = 0; w < kBakeWinCount; ++w)
                        field.amplitudes[(size_t)s * field.cells + i][w][b] = (float)std::sqrt(hist.h[i][b][w]);
        }
        return field;
    }

    void buildMotionAnchorBank(MotionStateSet& set, MotionPhoto& base, const MotionAnchorLayout& layout,
                               size_t remaining, const std::function<bool()>& cancelled) {
        if (sizeof(MotionAnchorBank) + layout.poseCount * (size_t)B * sizeof(std::array<float, 2>) > remaining)
            throw StateMemoryBudgetExceeded{};
        auto bank = std::make_unique<MotionAnchorBank>();
        bank->layout = layout;
        bank->gains.resize((size_t)B);
        size_t bytes = sizeof(MotionAnchorBank) + memoryFor(bank->gains);
        const size_t keyCount = set.world->sc.stateAxes.front().keys.size();
        if (base.zonedFeed) {
            const size_t feedBytes = (size_t)S * sizeof(MotionAnchorBank::SourceFeed);
            if (feedBytes > remaining - bytes) throw StateMemoryBudgetExceeded{};
            bank->liveFeed = std::make_unique<MotionAnchorBank::SourceFeed[]>((size_t)S);
            bytes += feedBytes;
        }
        if (layout.exterior) {
            const size_t fieldBytes = keyCount * (sizeof(MotionExteriorField) + (size_t)S *
                                                   MotionExteriorField::cells * sizeof(MotionEnvelope));
            if (fieldBytes > remaining - bytes) throw StateMemoryBudgetExceeded{};
            remaining -= fieldBytes;
        }
        const auto spectrum = [&](size_t anchor, size_t key, int voice) -> const Slot& {
            if (anchor == 0) {
                if (const auto& state = set.keys[key]) return state->tail.slots[(size_t)voice];
                return motionConv(voice).slot[base.slots[(size_t)voice]];
            }
            const auto& keys = bank->keys[anchor - 1];
            return (keys[key] ? keys[key] : keys[0])->tail.slots[(size_t)voice];
        };
        int partitions = set.partitions;
        for (size_t anchor = 1; anchor < (size_t)layout.poseCount; ++anchor) {
            auto& keys = bank->keys[anchor - 1];
            auto& gains = bank->keyGains[anchor - 1];
            gains.resize((size_t)B);
            bytes += memoryFor(gains);
            for (size_t k = 0; k < keyCount; ++k) {
                if (k && !set.keys[k]) continue;
                if (cancelled()) throw std::runtime_error("Motion anchors superseded");
                if (bytes >= remaining) throw StateMemoryBudgetExceeded{};
                keys[k] = buildMotionStateKey(*set.world, (int)k, remaining - bytes, cancelled, base, &layout.poses[anchor]);
                bytes += motionKeyBytes(*keys[k]);
                for (const auto& slot : keys[k]->tail.slots) partitions = std::max(partitions, slot.partitions);
            }
            const auto correlate = [&](size_t a, size_t k, size_t b, size_t l) {
                return tailSpectrumCorrelation([&](int voice) {
                    return std::tie(spectrum(a, k, voice), spectrum(b, l, voice));
                });
            };
            for (size_t k = 0; k < keyCount; ++k) {
                bank->anchorCorrelation[anchor - 1][k] = correlate(anchor - 1, k, anchor, k);
                if (k) bank->keyCorrelation[anchor - 1][k - 1] = correlate(anchor, k - 1, anchor, k);
            }
        }
        if (bytes > remaining) throw StateMemoryBudgetExceeded{};
        if (layout.exterior) {
            const auto& world = *set.world;
            const auto& axis = world.lengthProbe.stateAxes.front();
            bank->exteriorFields.reserve(keyCount);
            for (size_t k = 0; k < keyCount; ++k) {
                if (k && !set.keys[k]) {
                    bank->exteriorFields.emplace_back();
                    continue;
                }
                auto& photo = k ? set.keys[k]->photo : base;
                if (k) {
                    const auto authored = buildStateKeyScene(world.lengthProbe, axis.id, axis.keys[k].index);
                    World keyWorld(authored, maxWalls, world.tailAbsorption);
                    bank->exteriorFields.push_back(buildMotionExteriorField(keyWorld, photo, layout, cancelled));
                } else {
                    bank->exteriorFields.push_back(buildMotionExteriorField(world, photo, layout, cancelled));
                }
            }
            bytes += memoryFor(bank->exteriorFields);
            for (size_t k = 0; k < keyCount; ++k) {
                const auto& field = bank->exteriorFields[k];
                if (field.amplitudes.empty()) continue;
                bytes += memoryFor(field.amplitudes);
                const auto setReference = [&](MotionPhoto& photo) {
                    photo.exteriorKey = (int)k;
                    photo.exteriorReference = field.locate(layout, photo.listener);
                };
                setReference(k ? set.keys[k]->photo : base);
                for (int anchor = 1; anchor < layout.poseCount; ++anchor)
                    if (auto& key = bank->keys[(size_t)anchor - 1][k]) setReference(key->photo);
            }
        }
        bank->bytes = bytes;
        set.bytes += bytes;
        set.partitions = partitions;
        set.anchors = std::move(bank);
    }

    void reclaimMotionState(int bank) {
        if (!motionStateSets[bank]) return;
        std::lock_guard<std::mutex> lock(irSnapshotMx);
        if (motionStateSets[bank]->alternate) {
            const auto& slots = motionPhotos[bank].slots;
            for (size_t i = 0; i < slots.size(); ++i) {
                auto& conv = motionConv((int)i);
                if (slots[i] == conv.curAtomic.load(std::memory_order_acquire)) continue;
                auto& slot = conv.slot[slots[i]];
                std::vector<float>().swap(slot.re);
                std::vector<float>().swap(slot.im);
                slot.partitions = 0;
            }
        }
        motionStateSets[bank].reset();
    }

    void discardStagedMotionSpectra() {
        std::lock_guard<std::mutex> lock(irSnapshotMx);
        for (int i = 0; i < (shared ? R : S); ++i) {
            auto& conv = motionConv(i);
            const int cur = conv.curAtomic.load(std::memory_order_acquire);
            auto& slot = conv.slot[shared ? (cur == 0 ? 1 : 0) : (cur + 1) % 3];
            std::vector<float>().swap(slot.re);
            std::vector<float>().swap(slot.im);
            slot.partitions = 0;
        }
    }

    // Re-evaluate only a moved emitter's shared feed. The key spectra, room
    // geometry, and receiver anchors remain published throughout the update.
    void updateZonedMotionFeed(MotionStateSet& set, const MotionPhoto& base,
                               const std::function<bool()>& cancelled) {
        auto* bank = set.anchors.get();
        if (!bank || !bank->liveFeed) return;
        const auto& world = *set.world;
        for (int checked = 0; checked < S; ++checked) {
            const size_t s = bank->nextLiveSource;
            bank->nextLiveSource = (s + 1) % (size_t)S;
            auto& feed = bank->liveFeed[s];
            double pose[4];
            for (int i = 0; i < 4; ++i) pose[i] = params[s * 4 + (size_t)i].load();
            const auto position = Vec3{pose[0], pose[1], pose[2]};
            if (norm(position - base.sources[s].pos) < .002 ||
                (feed.measured && norm(position - feed.lastPosition) < .025)) continue;
            auto source = currentSource((int)s);
            source.azimuthDeg = pose[3];
            const auto& axis = world.sc.stateAxes.front();
            for (size_t k = 0; k < axis.keys.size(); ++k) {
                if (k && !set.keys[k]) continue;
                std::optional<World> variant;
                if (k) variant.emplace(buildStateKeyScene(world.lengthProbe, axis.id, axis.keys[k].index),
                                       maxWalls, world.tailAbsorption);
                const auto& keyWorld = variant ? *variant : world;
                Scene scene = keyWorld.sc;
                SurfaceSideHist side;
                source.pos = resolveWallLinePose(keyWorld.geo, position, side, world.serial);
                const auto& first = k ? set.keys[k]->photo : base;
                scene.length = std::max(first.length, world.lengthProbe.length);
                scene.seed += 131 * (int)s;
                std::vector<Transducer> receivers, pair;
                for (int anchor = 0; anchor < bank->layout.poseCount; ++anchor) {
                    const auto& photo = anchor ? bank->keys[(size_t)anchor - 1][k]->photo : first;
                    const auto p = photo.listener;
                    const double listener[4]{p.x, p.y, p.z, world.sc.listenerYaw};
                    resolvedReceivers(keyWorld.geo, listener, pair);
                    receivers.insert(receivers.end(), pair.begin(), pair.end());
                }
                constexpr double end = 0.; // a single integrated bin
                const auto hist = traceTailWindows(scene, source, receivers, cfg.erOrder, first.zonedRays,
                                                   &end, 1, TailExecution{nullptr, 1, cancelled}, 0.);
                if (cancelled()) return;
                for (int anchor = 0; anchor < bank->layout.poseCount; ++anchor) {
                    const auto& photo = anchor ? bank->keys[(size_t)anchor - 1][k]->photo : first;
                    MotionAnchorBank::StereoFeed gain{};
                    for (size_t r = 0; r < gain.size(); ++r)
                        for (int b = 0; b < NB; ++b)
                            gain[r][b] = (float)std::sqrt(hist.h[2 * (size_t)anchor + r][b][0]) *
                                         photo.zonedFeedNorm[r][b];
                    feed.frames[(size_t)anchor][k].write({source.pos, gain});
                }
            }
            feed.lastPosition = position;
            feed.measured = true;
            if (p7Enabled) p7.workerMotionEsts.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }

    // Called by the same coordinator as the legacy worker. The reference is
    // the authored, wall-resolved pose, so render speed and transport do not
    // change the pose or seed of a photo that is still being prepared.
    bool motionWorkerStep() {
        const auto request = motionRequest.load(std::memory_order_acquire);
        const int released = releasedMotionState.exchange(-1, std::memory_order_acq_rel);
        if (released >= 0) reclaimMotionState(released);
        if (!(request & 1)) {
            if (motionPending.load(std::memory_order_acquire) >= 0) return true;
            const int current = motionPublished.load(std::memory_order_acquire);
            if (current >= 0) {
                reclaimMotionState(1 - current);
                if (motionStateSets[current] && motionStateSets[current]->alternate) return true;
            }
            if (motionWorkerWasOn) {
                sLastGeom = 0;
                for (auto& source : srcs) source->lastGeom = 0;
                anchorValid = false;
                motionWorkerWasOn = false;
            }
            return false;
        }
        if (!motionWorkerWasOn) {
            const auto action = bakeAction.load(std::memory_order_acquire);
            stopBakeTasks();
            if (bakeRequested.load(std::memory_order_acquire))
                endBake(BakeState::Cancelled, 0, action);
        }
        motionWorkerWasOn = true;
        if (motionPending.load(std::memory_order_acquire) >= 0 || transState.load(std::memory_order_acquire) != 0)
            return true;
        if (shared && lateGseenPub.load(std::memory_order_acquire) != lateGserial.load(std::memory_order_acquire))
            return true;
        const int count = shared ? R : S;
        for (int i = 0; i < count; ++i) {
            const auto& t = motionConv(i);
            if (t.pending.load(std::memory_order_acquire) >= 0 ||
                t.publishedHandover.load(std::memory_order_acquire) >= 0) return true;
        }

        std::shared_ptr<World> world;
        {
            std::lock_guard<std::mutex> lock(worldMx);
            world = latest;
        }
        if (poseScaleReady.load(std::memory_order_acquire) != world->constructionPoseScale) return true;
        const int current = motionPublished.load(std::memory_order_acquire);
        if (current >= 0) reclaimMotionState(1 - current);
        if (current >= 0) {
            const auto& photo = motionPhotos[current];
            if (photo.request == request && photo.scene == world->serial && photo.quality == workerQuality) {
                if (auto* set = motionStateSets[current].get(); set && photo.zonedFeed) {
                    const auto cancelled = [&] {
                        return !running || motionRequest.load(std::memory_order_acquire) != request ||
                            geomSerial.load(std::memory_order_acquire) != world->serial ||
                            qualitySerial.load(std::memory_order_acquire) != workerQuality;
                    };
                    try { updateZonedMotionFeed(*set, photo, cancelled); }
                    catch (const std::exception&) {} // Keep the last complete feed if a trace cannot finish.
                }
                return true;
            }
        }
        const std::array<uint64_t, 3> generation{{world->serial, workerQuality, request}};
        if (rejectedMotionState == generation) return true;
        motionAnchorBudgetRejected = false;
        const auto cancelled = [&] {
            return !running || motionRequest.load(std::memory_order_acquire) != request ||
                geomSerial.load(std::memory_order_acquire) != world->serial ||
                qualitySerial.load(std::memory_order_acquire) != workerQuality;
        };
        if (cancelled()) return true;

        const int target = current == 0 ? 1 : 0;
        reclaimMotionState(target);
        MotionPhoto photo;
        photo.request = request;
        photo.scene = world->serial;
        photo.quality = workerQuality;
        const bool hasAxis = !world->sc.stateAxes.empty();
        const bool cpuLimited = hasAxis && motionSceneStatesCpuLimited(*world);
        bool stagedBase = false;
        try {
            if (hasAxis) {
                stateWorkerStep(); // independent early geometry can publish before the tail trace
                if (!stateBankOwner || !stateBankCurrent(*stateBankOwner)) return true;
            }
            double lst[4];
            std::vector<Transducer> receivers;
            std::vector<std::array<double, 4>> poses;
            auto layout = hasAxis && !cpuLimited ? world->motionDoor : std::nullopt;
            photo.zonedFeed = layout && layout->zonedRoof && shared && R == 2;
            const bool highRateStereo = (shared || world->exteriorMotionDoor()) && R == 2 && sr >= 88200.;
            const bool ambisonicMotionReceivers = ambisonicReceivers && (shared || world->exteriorMotionDoor());
            if (cpuLimited || (layout && (ambisonicMotionReceivers || highRateStereo))) {
                // Bound spectrum traffic in both steady playback and a two-generation handover.
                // Reserve the two room photos first on higher orders.
                if (R > 4) photo.channelLimit = 4;
                const bool highRate = sr >= 88200.;
                if (layout) layout->keepRoomPoses();
                const size_t channelSamples = (cpuLimited ? 64u : photo.channelLimit ? (highRate ? 80u : 112u)
                    : (highRate ? 96u : 144u)) * 1024u;
                // Independent stems each own a full spectrum. Budget their
                // convolution traffic against the same two-stem configuration.
                const size_t workRows = (size_t)photo.tailChannels(R) * (shared ? 2 : (size_t)std::max(2, S));
                photo.sampleLimit = std::max((size_t)(2 * B + 1), 2 * channelSamples / workRows);
            } else if (layout && layout->zonedRoof && R == 2) {
                // Keep the four poses within the stereo bank budget at ordinary rates.
                photo.sampleLimit = (size_t)(2. * sr);
            }
            motionPreparePose(*world, photo, lst, poses, receivers, layout ? &layout->poses[0] : nullptr);
            photo.length = motionPhotoLength(*world, photo, lst, receivers, cancelled, poses);
            bool baseBuilt = false;
            const auto buildBase = [&](size_t* budget) {
                if (p7Enabled) p7.motionPhotoBuilds.fetch_add(1, std::memory_order_relaxed);
                if (!workerGrid || workerGridScene != world->serial || workerGridQuality != workerTraceQuality ||
                    workerGrid->channels() != std::clamp(R, 1, kMaxMotionChannels)) {
                    auto grid = motionBuildGrid(*world, photo, receivers, cancelled);
                    if (cancelled()) throw std::runtime_error("Motion photo superseded");
                    workerGrid = std::move(grid);
                    workerGridScene = world->serial;
                    workerGridQuality = workerTraceQuality;
                }
                photo.grid = workerGrid;
                motionPrepareFields(photo);
                stagedBase = true;
                buildBaseMotionPhoto(*world, photo, receivers, cancelled, budget);
                baseBuilt = true;
            };
            std::unique_ptr<MotionStateSet> set;
            if (hasAxis && !cpuLimited) {
                try {
                    const auto& axis = world->sc.stateAxes.front();
                    const unsigned all = (1u << axis.keys.size()) - 1;
                    unsigned todo = 1;
                    for (size_t k = 1; k < axis.keys.size(); ++k)
                        if (!axis.keys[k].overrides.empty()) todo |= 1u << k;
                    const size_t live = current >= 0 && todo != 1 ? motionBaseBytes(motionPhotos[current])
                        + (motionStateSets[current] ? motionStateSets[current]->bytes : 0u) : 0u;
                    const size_t early = stateBankOwner ? stateBankBytes(*stateBankOwner) : 0u;
                    const size_t overhead = sizeof(MotionStateSet) + sizeof(MotionPhoto) + motionPhotoBound(*world)
                        + (size_t)B * sizeof(std::array<float, 2>) + motionPowerCacheSize() * sizeof(MotionSourcePower);
                    const size_t rows = shared ? (size_t)photo.tailChannels(R) : (size_t)S * R;
                    const size_t predictedBase = stateSpectrumBytes((size_t)std::ceil(photo.length * sr), rows);
                    if (todo != 1 && live + early + overhead + predictedBase > kStateBankMemoryBudget)
                        throw StateMemoryBudgetExceeded{};
                    size_t budget = todo == 1 ? kStateBankMemoryBudget : kStateBankMemoryBudget - live - early - overhead;
                    set = std::make_unique<MotionStateSet>();
                    set->world = world;
                    set->blockGains.resize((size_t)B);
                    set->bytes += memoryFor(set->blockGains);
                    const double x = statePosition.load(std::memory_order_relaxed);
                    const bool keyed = todo != 1;
                    if (keyed) {
                        set->basePower.resize(motionPowerCacheSize());
                        set->bytes += memoryFor(set->basePower);
                    }
                    while (todo) {
                        const int k = selectStateWeights(axis, x, todo).selected;
                        if (k == 0) {
                            buildBase(keyed ? &budget : nullptr);
                        } else {
                            const size_t reserved = baseBuilt ? 0u : predictedBase;
                            if (reserved > budget) throw StateMemoryBudgetExceeded{};
                            auto key = buildMotionStateKey(*world, k, budget - reserved, cancelled, photo);
                            const size_t bytes = motionKeyBytes(*key);
                            budget -= bytes;
                            set->bytes += bytes;
                            set->keyBytes[(size_t)k] = bytes;
                            set->keys[(size_t)k] = std::move(key);
                            set->alternate |= 1u << k;
                        }
                        todo &= ~(1u << k);
                        if (cancelled()) throw std::runtime_error("Motion state photos superseded");
                    }
                    set->ready = all;
                    const size_t resident = live + early + set->bytes + motionBaseBytes(photo);
                    if (keyed && resident > kStateBankMemoryBudget)
                        throw StateMemoryBudgetExceeded{};
                    correlateMotionKeys(*set, photo);
                    if (keyed && layout) {
                        const auto start = p7Enabled ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                        try {
                            buildMotionAnchorBank(*set, photo, *layout, kStateBankMemoryBudget - resident, cancelled);
                        } catch (const StateMemoryBudgetExceeded&) {
                            set->anchorsLimited = true;
                        } catch (const std::bad_alloc&) {
                            set->anchorsLimited = true;
                        }
                        if (p7Enabled) {
                            p7.motionAnchorBuilds.fetch_add(1, std::memory_order_relaxed);
                            p7.motionAnchorNs.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now() - start).count(), std::memory_order_relaxed);
                        }
                    }
                } catch (const StateMemoryBudgetExceeded&) {
                    motionStateFailure = "state-memory-budget";
                    rejectedMotionState = generation;
                    set.reset();
                } catch (const std::bad_alloc&) {
                    motionStateFailure = "state-memory-budget";
                    rejectedMotionState = generation;
                    set.reset();
                }
                if (set && set->anchorsLimited && current >= 0 && motionPhotos[current].request == request &&
                    motionStateSets[current] && motionStateSets[current]->anchors) {
                    motionStateFailure = "state-memory-budget";
                    rejectedMotionState = generation;
                    motionAnchorBudgetRejected = true;
                }
                if (rejectedMotionState == generation && current >= 0 && motionPhotos[current].request == request) {
                    if (stagedBase) discardStagedMotionSpectra();
                    return true; // retain the entire previously accepted set
                }
            }
            if (!baseBuilt) {
                // A failed reservation can leave partially staged per-source slots.
                photo.slots.clear();
                photo.envelopes.clear();
                buildBase(nullptr);
            }
            std::lock_guard<std::mutex> lock(irSnapshotMx);
            for (int i = 0; i < (shared ? groupRows : S); ++i) {
                auto& t = motionConv(i);
                const int index = photo.slots[(size_t)(shared ? t.bakeSource : i)];
                prepareMotionSlot(t, index);
                photo.samples = std::max(photo.samples, t.slot[index].samples);
                if (set) set->partitions = std::max(set->partitions, t.slot[index].partitions);
                if (set) for (const auto& key : set->keys)
                    if (key) set->partitions = std::max(set->partitions,
                        key->tail.slots[(size_t)(shared ? t.bakeSource : i)].partitions);
                if (t.group == 0)
                    handoverCorrelation(t, t.slot[t.curAtomic.load(std::memory_order_acquire)], t.slot[index]);
            }
            if (cancelled()) throw std::runtime_error("Motion photo superseded");
            motionPhotos[target] = std::move(photo);
            motionStateSets[target] = std::move(set);
            pendingMotionState.store(motionStateSets[target].get(), std::memory_order_release);
            motionPending.store(target, std::memory_order_release);
        } catch (const std::bad_alloc&) {
            if (hasAxis && stagedBase) discardStagedMotionSpectra();
            if (!cancelled() && hasAxis) {
                motionStateFailure = "state-memory-budget";
                rejectedMotionState = generation;
            }
        } catch (const std::runtime_error&) {
            // A cancelled trace never publishes its partially written slots.
            if (hasAxis && stagedBase) discardStagedMotionSpectra();
            ++stCancelled;
        }
        return true;
    }
