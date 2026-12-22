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
            if (offset == 0) motionGraphLatch(*set);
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
            if (const auto* graph = set->graphControl.bank) {
                for (int node = 1; node < graph->graph.nodeCount; ++node) {
                    const float localRho = b == a + 1 ? graph->keyCorrelation[(size_t)node][(size_t)a] : 1.f;
                    writeMotionPairGains(graph->keyGains[(size_t)node], offset, previous, next, localRho);
                }
            }
        }
    }

    // ---- R080-F6: the audio controller of a pose-graph bank (B-lite step 3) ----

    // The bank of the set, latched at the start of an FFT block (graphLive is set once by the worker). A bank that
    // joins a playing set is fed for the length of its photos before it renders: the shared lanes of the node photos
    // start empty. Per-source photos read the convolver's own input history and render at once.
    void motionGraphLatch(MotionStateSet& set) noexcept {
        auto& control = set.graphControl;
        const auto* live = set.graphLive.load(std::memory_order_acquire);
        if (live == control.bank || !live) return;
        control.bank = live;
        control.active = false;
        control.fresh = !control.started;
        control.warmUntil = gcount + (control.started && shared ? (uint64_t)std::max(0, live->partitions) * (uint64_t)B : 0u);
        control.switches = 0;
    }

    // The same openings in the same order (aperture indices of both graphs mean the same opening).
    static bool motionGraphSameOpenings(const MotionPoseGraph& graph, const MotionPoseGraph* other) noexcept {
        if (!other || other->apertureCount != graph.apertureCount) return false;
        const auto same = [](Vec3 p, Vec3 q) { return p.x == q.x && p.y == q.y && p.z == q.z; };
        for (int i = 0; i < graph.apertureCount; ++i) {
            const auto& a = graph.apertures[(size_t)i].layout;
            const auto& b = other->apertures[(size_t)i].layout;
            if (!same(a.opening, b.opening) || !same(a.normal, b.normal) || a.width != b.width) return false;
        }
        return true;
    }

    static int motionSetPartitions(const MotionStateSet& set) noexcept {
        const auto* graph = set.graphControl.bank;
        return graph ? std::max(set.partitions, graph->partitions) : set.partitions;
    }

    // A rendering graph away from its root node (leaving Motion returns to node 0 first, as the anchors to pose 0).
    static bool motionGraphAway(const MotionStateSet& set) noexcept {
        const auto& control = set.graphControl;
        return control.active && (control.pair[0] != 0 || control.pair[1] != 0);
    }

    static float motionGraphRoomWeight(const MotionPoseGraph& graph, const MotionPoseLocation& at, int room) noexcept {
        float weight = 0.f;
        const auto& a = graph.nodes[(size_t)at.a];
        const auto& b = graph.nodes[(size_t)at.b];
        if (a.kind == MotionPoseKind::Room && a.room == room) weight += 1.f - at.t;
        if (b.kind == MotionPoseKind::Room && b.room == room) weight += at.t;
        return weight;
    }

    // locate() with hysteresis on the opening: a stationary listener on the line where locate() changes the
    // opening keeps the committed one until the new opening's room-node weight is lower by kMotionGraphHysteresis
    // (outside every room, its distance shorter by kMotionGraphHysteresisM).
    static constexpr float kMotionGraphHysteresis = .05f;
    static constexpr double kMotionGraphHysteresisM = .05;
    static MotionPoseLocation motionGraphLocate(MotionGraphControl& control, const MotionPoseGraph& graph,
                                                Vec3 listener) noexcept {
        auto at = graph.locate(listener);
        const int held = control.aperture;
        if (held >= 0 && held < graph.apertureCount && at.aperture >= 0 && at.aperture != held) {
            const auto& aperture = graph.apertures[(size_t)held];
            bool exterior = false;
            for (int i = 0; i < graph.apertureCount; ++i) exterior = exterior || graph.apertures[(size_t)i].farRoom < 0;
            const int room = at.room;
            const bool candidate = room >= 0 ? aperture.nearRoom == room || aperture.farRoom == room
                                             : !exterior || aperture.farRoom < 0;
            if (candidate) {
                auto kept = graph.along(held, listener);
                kept.room = room;
                const bool keep = room >= 0
                    ? motionGraphRoomWeight(graph, at, room) > motionGraphRoomWeight(graph, kept, room) - kMotionGraphHysteresis
                    : graph.openingDistance(at.aperture, listener) > graph.openingDistance(held, listener) - kMotionGraphHysteresisM;
                if (keep) at = kept;
            }
        }
        if (at.aperture != control.aperture) {
            if (control.aperture >= 0) ++control.switches;
            control.aperture = at.aperture;
        }
        // The listener's shadow behind each opening: every node photo takes the one of its own opening.
        for (int i = 0; i < graph.apertureCount; ++i)
            control.shadows[(size_t)i] = i == at.aperture ? at.shadow : graph.apertures[(size_t)i].layout.sample(listener).shadow;
        return at;
    }

    // Hops from one node to another along next[][] (bounded by the node count; unreachable is far).
    static int motionGraphHops(const MotionGraphBank& bank, int from, int to) noexcept {
        int at = from, hops = 0;
        while (at != to) {
            const int hop = bank.next[(size_t)at][(size_t)to];
            if (hop < 0 || ++hops > kMaxMotionPoses) return 4 * kMaxMotionPoses;
            at = hop;
        }
        return hops;
    }

    // Two outside nodes of different exterior openings: the route through the house would be physically wrong
    // (R080-F4, 8): the pair slides directly between them.
    static bool motionGraphDirect(const MotionPoseGraph& graph, int a, int b) noexcept {
        const auto& x = graph.nodes[(size_t)a];
        const auto& y = graph.nodes[(size_t)b];
        return a != b && x.kind == MotionPoseKind::Outside && y.kind == MotionPoseKind::Outside && x.aperture != y.aperture;
    }

    static int motionGraphDistance(const MotionGraphBank& bank, int from, int to) noexcept {
        return motionGraphDirect(bank.graph, from, to) ? 1 : motionGraphHops(bank, from, to);
    }

    static int motionGraphHop(const MotionGraphBank& bank, int from, int to) noexcept {
        return motionGraphDirect(bank.graph, from, to) ? to : bank.next[(size_t)from][(size_t)to];
    }

    // Graph edge between two nodes (the preferred one among parallel edges), -1 if none.
    static int motionGraphEdge(const MotionPoseGraph& graph, int a, int b, int preferred) noexcept {
        if (preferred >= 0 && preferred < graph.edgeCount) {
            const auto& edge = graph.edges[(size_t)preferred];
            if ((edge.a == a && edge.b == b) || (edge.a == b && edge.b == a)) return preferred;
        }
        for (int e = 0; e < graph.edgeCount; ++e) {
            const auto& edge = graph.edges[(size_t)e];
            if ((edge.a == a && edge.b == b) || (edge.a == b && edge.b == a)) return e;
        }
        return -1;
    }

    // The pair of an FFT block (control.pair, control.position, control.aim) towards target (a, b, t): the same
    // segment slews within it; from inside another segment the pair first runs to the end that is nearer to the
    // target along the graph; from a node it takes the first hop towards the nearer target node.
    void motionGraphPlan(MotionGraphControl& control, int ta, int tb, float tt) noexcept {
        const auto& bank = *control.bank;
        const auto& graph = bank.graph;
        auto& pair = control.pair;
        const float u = control.position;
        const auto cost = [&](int node) {
            if (ta == tb) return (float)motionGraphDistance(bank, node, ta);
            return std::min((float)motionGraphDistance(bank, node, ta) + tt,
                            (float)motionGraphDistance(bank, node, tb) + (1.f - tt));
        };
        const auto set = [&](int a, int b, float position, float aim, int preferredEdge) {
            pair = {{a, b}};
            control.position = position;
            control.aim = aim;
            control.direct = a != b && motionGraphDirect(graph, a, b);
            control.edge = a == b || control.direct ? -1 : motionGraphEdge(graph, a, b, preferredEdge);
        };
        int at = -1;
        if (pair[0] == pair[1] || u <= 0.f) at = pair[0];
        else if (u >= 1.f) at = pair[1];
        if (at < 0) {
            // Inside a segment: the target segment itself (either orientation), else its better end.
            if (pair[0] == ta && pair[1] == tb) control.aim = tt;
            else if (pair[0] == tb && pair[1] == ta) control.aim = 1.f - tt;
            else control.aim = u + cost(pair[0]) <= (1.f - u) + cost(pair[1]) ? 0.f : 1.f;
            return;
        }
        if (ta == tb) {
            if (at == ta) set(at, at, 0.f, 0.f, -1);
            else set(at, motionGraphHop(bank, at, ta), 0.f, 1.f, -1);
            return;
        }
        if (at == ta) return set(at, tb, 0.f, tt, control.target.edge);
        if (at == tb) return set(at, ta, 0.f, 1.f - tt, control.target.edge);
        const float viaA = (float)motionGraphDistance(bank, at, ta) + tt;
        const float viaB = (float)motionGraphDistance(bank, at, tb) + (1.f - tt);
        set(at, motionGraphHop(bank, at, viaA <= viaB ? ta : tb), 0.f, 1.f, -1);
    }

    // One control period of the graph: target from locate() (cached by listener position), the pair at the start
    // of an FFT block, the slew of the pair's weight and its blend gains (rho of the edge or of the direct pair,
    // weighted by the keys, as the anchors).
    void motionGraphControl(MotionStateSet& set, Vec3 listener) noexcept {
        auto& control = set.graphControl;
        const int offset = (int)(gcount % B);
        if (offset == 0 && !control.active && control.bank && gcount >= control.warmUntil) {
            control.active = true;
            control.located = false;
            control.pair = {{0, 0}};
            control.position = control.aim = 0.f;
            control.direct = false;
            control.edge = -1;
            control.handoverNode = -1;
            control.entered = ~0u; // decided by the first plan below
            if (control.fresh) {
                // The bank came with the set (offline copy, all histories start together): start where the
                // listener is, as the anchors start at their target.
                control.lastListener = listener;
                control.target = motionGraphLocate(control, control.bank->graph, listener);
                control.located = true;
                if (control.target.a >= 0) {
                    control.pair = {{control.target.a, control.target.b}};
                    control.position = control.aim = control.target.t;
                    control.edge = control.target.edge;
                }
            }
        }
        if (!control.active) return;
        const auto& bank = *control.bank;
        const auto& graph = bank.graph;
        if (!control.located || control.lastListener.x != listener.x || control.lastListener.y != listener.y ||
            control.lastListener.z != listener.z) {
            control.lastListener = listener;
            control.target = motionGraphLocate(control, graph, listener);
            control.located = true;
        }
        int ta = control.target.a, tb = control.target.b;
        float tt = control.target.t;
        if (ta < 0 || tb < 0 || leaveMotionState) ta = tb = 0, tt = 0.f;
        else if (control.handoverNode >= 0) ta = tb = control.handoverNode, tt = 0.f;
        const float exact = std::round(tt);
        if (std::abs(tt - exact) < 1e-5f) tt = exact;
        if (tt <= 0.f) tb = ta, tt = 0.f;
        else if (tt >= 1.f) ta = tb, tt = 0.f;
        if (offset == 0) {
            const auto before = control.pair;
            const bool starting = control.entered == ~0u;
            motionGraphPlan(control, ta, tb, tt);
            // Nodes that join the pair with this block (their equalizers start at the target, see motionEqualize).
            control.entered = 0u;
            for (int node : control.pair)
                if (starting ? node != 0 || control.fresh : node != before[0] && node != before[1])
                    control.entered |= 1u << node;
        }
        else if (control.pair[0] == ta && control.pair[1] == tb) control.aim = tt;
        else if (control.pair[0] == tb && control.pair[1] == ta) control.aim = 1.f - tt;
        const auto [a, b] = control.pair;
        if (a == b) return;
        const float step = (float)(cfg.ctrlInterval / (.05 * sr));
        const float previous = control.position;
        const float next = std::clamp(control.aim, previous - step, previous + step);
        control.position = next;
        const auto& correlation = control.direct || control.edge < 0
            ? bank.switchCorrelation[(size_t)a][(size_t)b] : bank.edgeCorrelation[(size_t)control.edge];
        float rho = 0.f;
        for (size_t k = 0; k < correlation.size(); ++k) rho += correlation[k] * set.weights.w[k];
        writeMotionPairGains(bank.gains, offset, previous, next, std::clamp(rho, 0.f, 1.f));
    }

    // The spatial pair of a set (the anchors of one opening, or two nodes of a rendering graph), null without.
    static const std::array<int, 2>* motionSpatialPair(const MotionStateSet& set) noexcept {
        if (set.anchors) return &set.anchors->pair;
        if (set.graphControl.active) return &set.graphControl.pair;
        return nullptr;
    }

    static const std::vector<std::array<float, 2>>& motionSpatialGains(const MotionStateSet& set) noexcept {
        return set.anchors ? set.anchors->gains : set.graphControl.bank->gains;
    }

    static const std::vector<std::array<float, 2>>& motionSpatialKeyGains(const MotionStateSet& set, int node) noexcept {
        if (node == 0) return set.blockGains;
        return set.anchors ? set.anchors->keyGains[(size_t)node - 1] : set.graphControl.bank->keyGains[(size_t)node];
    }

    // Tests: the controller of the active generation, read between process() calls on their thread.
    Engine::MotionGraphPlay motionGraphPlayInfo() const {
        Engine::MotionGraphPlay play;
        const auto* set = motionState(motionActive);
        if (!set) return play;
        const auto& control = set->graphControl;
        play.bank = motionActive;
        play.live = set->graphLive.load(std::memory_order_acquire) != nullptr;
        play.latched = control.bank != nullptr;
        play.active = control.active;
        play.nodes = control.bank ? control.bank->graph.nodeCount : 0;
        play.a = control.pair[0];
        play.b = control.pair[1];
        play.position = control.position;
        play.direct = control.direct;
        play.edge = control.edge;
        play.aperture = control.aperture;
        play.targetA = control.target.a;
        play.targetB = control.target.b;
        play.targetT = control.target.t;
        play.warmUntil = control.warmUntil;
        play.handoverNode = control.handoverNode;
        play.switches = control.switches;
        return play;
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
        if (!set.anchors) {
            const auto& keys = set.graphControl.bank->keys[(size_t)anchor];
            return keys[key] ? keys[key].get() : keys[0].get();
        }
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
            if (const auto* spatial = motionSpatialPair(*set)) {
                samples = 0;
                for (int anchor : *spatial) {
                    for (int k : set->pair) {
                        if (set->weights.w[(size_t)k] == 0.f) continue;
                        const auto* photo = motionAnchorKey(*set, anchor, k);
                        samples = std::max(samples, photo ? photo->tail.samples : motionPhotos[motionActive].samples);
                    }
                }
                if (render == StateTailRender::Key && (*spatial)[0] != (*spatial)[1])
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
            // R080-F6: every node photo of a latched graph bank is fed, rendering or not (as the anchors).
            if (const auto* graph = state->graphControl.bank)
                for (int node = 1; node < graph->graph.nodeCount; ++node)
                    for (const auto& key : graph->keys[(size_t)node])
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
            if (const auto* spatial = state ? motionSpatialPair(*state) : nullptr) {
                const auto [a, b] = *spatial;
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

    void renderMotionStateKey(TailConv& t, int r, MotionRenderView v, float* out, bool snap = false) {
        VERB_PHASE_SCOPE(phaseFresh, KeyMacOld, KeyMacNew);
        motionEqualize(t, v.slot, r, v.gains, snap);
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
        const bool snap = !state.anchors && state.graphControl.active && (state.graphControl.entered >> anchor & 1u);
        renderMotionStateKey(t, r, motionRenderView(t, row, bank, a, fresh), blkA.data(), snap);
        if (a == b) {
            for (int i = 0; i < B; ++i)
                dst[i] += blendIndex >= 0 ? motionSpatialGains(state)[(size_t)i][(size_t)blendIndex] * blkA[i] : blkA[i];
            return;
        }
        renderMotionStateKey(t, r, motionRenderView(t, row, bank, b, fresh), blkB.data(), snap);
        const auto& gains = motionSpatialKeyGains(state, anchor);
        for (int i = 0; i < B; ++i) {
            const auto& w = gains[(size_t)i];
            const float sample = w[0] * blkA[i] + w[1] * blkB[i];
            dst[i] += blendIndex >= 0 ? motionSpatialGains(state)[(size_t)i][(size_t)blendIndex] * sample : sample;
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
            if (const auto* spatial = state ? motionSpatialPair(*state) : nullptr) {
                const auto [a, b] = *spatial;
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
