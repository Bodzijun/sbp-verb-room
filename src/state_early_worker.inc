    template<class T>
    static size_t memoryFor(const std::vector<T>& values) noexcept { return values.capacity() * sizeof(T); }

    static size_t stateZoneBytes(const std::vector<Zone>& zones) noexcept {
        size_t bytes = memoryFor(zones);
        for (const auto& zone : zones)
            bytes += memoryFor(zone.poly) + zone.editor.name.capacity() + zone.editor.group.capacity() + 2;
        return bytes;
    }

    static size_t stateSceneBytes(const Scene& scene) noexcept {
        size_t bytes = memoryFor(scene.mats) + memoryFor(scene.walls) + memoryFor(scene.sources)
            + memoryFor(scene.receivers) + memoryFor(scene.portals)
            + stateZoneBytes(scene.floorZones) + stateZoneBytes(scene.ceilZones);
        for (const auto& material : scene.mats) bytes += material.name.capacity() + 1;
        for (const auto& wall : scene.walls) bytes += wall.editor.name.capacity() + wall.editor.group.capacity() + 2;
        for (const auto* points : {&scene.sources, &scene.receivers})
            for (const auto& point : *points) bytes += point.name.capacity() + point.instrument.capacity() + 2;
        return bytes + scene.clutter.material.capacity()
            + scene.floorEditor.name.capacity() + scene.floorEditor.group.capacity()
            + scene.ceilEditor.name.capacity() + scene.ceilEditor.group.capacity() + 5;
    }

    static size_t stateEarlyWorldBytes(const World& world) noexcept {
        const auto& g = world.geo;
        size_t bytes = sizeof(World) + stateSceneBytes(world.sc) + stateSceneBytes(world.lengthProbe)
            + memoryFor(world.refl) + memoryFor(world.floorZoneRefl) + memoryFor(world.ceilZoneRefl)
            + stateZoneBytes(g.ceilingPlan.polygons) + memoryFor(g.ceilingPlan.bounds)
            + memoryFor(g.plates) + memoryFor(g.screenRims) + memoryFor(g.freeScreenWalls)
            + memoryFor(g.litRimsBySurface) + memoryFor(g.plateJoined) + memoryFor(g.wallBottomJoined)
            + memoryFor(g.wallTopJoined) + memoryFor(g.jStart) + memoryFor(g.jRays)
            + memoryFor(g.shells) + memoryFor(g.wallCache) + memoryFor(g.plateStateOverridden)
            + memoryFor(g.welds) + memoryFor(g.weldsOfSurface) + memoryFor(g.legWelds)
            + memoryFor(g.stateMask.walls) + memoryFor(g.stateMask.wallNoShell)
            + memoryFor(g.stateMask.floorZones) + memoryFor(g.stateMask.ceilZones);
        for (const auto& list : g.litRimsBySurface) bytes += memoryFor(list);
        for (const auto& list : g.plateJoined) bytes += memoryFor(list);
        for (const auto& list : g.weldsOfSurface) bytes += memoryFor(list);
        return bytes;
    }

    // Preflight geometry before constructing the auxiliary World. Material
    // changes can add CeilingPlan faces or welds even if the authored edges
    // match, so the live world's capacity alone is not a sufficient estimate.
    static size_t stateEarlyWorldBound(const World& base) noexcept {
        const size_t walls = base.sc.walls.size(), ends = walls * 2;
        size_t vertices = 0;
        for (const auto* zones : {&base.sc.floorZones, &base.sc.ceilZones})
            for (const auto& zone : *zones) vertices += zone.poly.size();
        if (vertices > kStateBankMemoryBudget / sizeof(Geo::Weld) / 2) return kStateBankMemoryBudget;
        const size_t horizontal = ends + vertices;
        const size_t verticalCuts = 4 * Geo::Weld::kMax + 16;
        const size_t welds = ends * verticalCuts + horizontal * (ends + vertices + 2);
        const size_t weldBytes = 2 * welds * (sizeof(Geo::Weld) + 8 * sizeof(Vec3) + 2 * Geo::Weld::kMax * sizeof(int));
        const size_t ceilingBytes = ends * ends * (sizeof(Zone) + sizeof(CeilingPlan::Bounds) + 8 * sizeof(Vec3));
        const size_t rimBytes = 2 * vertices * (sizeof(Geo::Rim) + (size_t)base.geo.nSurf() * sizeof(int));
        return stateEarlyWorldBytes(base) + 3 * stateSceneBytes(base.sc) + weldBytes + ceilingBytes + rimBytes;
    }

    static size_t stateEarlyScratchBytes(int walls) noexcept {
        const size_t nodes = 2u * walls, live = std::min(size_t{160}, nodes);
        return nodes * (sizeof(DiffractionScratch::Node) + 2 * sizeof(int) + 2 * NB * sizeof(float))
            + live * live * (3 * sizeof(uint8_t) + 3 * sizeof(float) + sizeof(double) + sizeof(int));
    }

    void disableStateEarly(StateBank& bank) noexcept {
        bank.earlyMemoryLimited = true;
        bank.earlyDisabled.store(true, std::memory_order_release);
    }

    bool reclaimDisabledEarly(StateBank& bank) noexcept {
        if (!bank.earlyMemoryLimited || !bank.early) return true;
        if (bank.pendingEarly.exchange(nullptr, std::memory_order_acq_rel)
            || bank.retiredEarly.exchange(nullptr, std::memory_order_acq_rel)) {
            bank.early.reset();
            bank.earlyBytes = 0;
        }
        return !bank.early;
    }

    void prepareStateEarly(StateBank& bank) {
        const auto& base = *bank.world;
        const auto& axis = base.lengthProbe.stateAxes.front();
        const auto count = std::count_if(axis.keys.begin(), axis.keys.end(),
            [](const StateKey& key) { return !key.overrides.empty(); });
        if (!count) return;
        const size_t links = (size_t)S * (coincidentOmni ? 1 : RM);
        const int surfaces = base.geo.nSurf();
        size_t paths = 2, level = 1;
        for (int order = 1; order <= cfg.erOrder; ++order) {
            level *= (size_t)(order == 1 ? surfaces : surfaces - 1);
            paths = std::min(size_t{2048}, paths + level);
        }
        const size_t pathBytes = links * (paths * sizeof(Found) + sizeof(size_t) + sizeof(float))
            + (size_t)S * (sizeof(double) + sizeof(uint64_t));
        const size_t solverBytes = links * ((size_t)surfaces * (4 * sizeof(SoftMemo) + sizeof(AmpMemo)) + 2 * sizeof(DiffMemo))
            + stateEarlyScratchBytes(base.geo.W);
        const size_t common = sizeof(StateEarlyBank) + (size_t)S * 2 * sizeof(unsigned)
            + pathBytes + 2 * paths * sizeof(Found);
        const size_t keyCapacity = sizeof(StateEarlyKey) + pathBytes + solverBytes;
        const size_t available = bank.memoryLimit - std::min(bank.memoryLimit, bank.bytes);
        if (common + (size_t)count * (keyCapacity + stateEarlyWorldBound(base)) > available) {
            disableStateEarly(bank);
            return;
        }
        auto early = std::make_unique<StateEarlyBank>();
        early->paths[0].prepare(links, S, paths);
        early->pathMasks.resize(S);
        early->settledMasks.resize(S);
        early->mixed.reserve(2 * paths);
        size_t bytes = common;
        for (size_t k = 1; k < axis.keys.size(); ++k) {
            if (axis.keys[k].overrides.empty()) continue;
            if (!running || !stateBankCurrent(bank)) return;
            auto key = std::make_unique<StateEarlyKey>();
            const auto authored = buildStateKeyScene(base.lengthProbe, axis.id, axis.keys[k].index);
            key->world = std::make_unique<World>(authored, maxWalls, base.tailAbsorption, -1., &base.geo.stateMask);
            key->world->serial = base.serial;
            key->solve.world = key->world.get();
            key->solve.prepare(links, surfaces, base.geo.W);
            early->paths[k].prepare(links, S, paths);
            bytes += keyCapacity + stateEarlyWorldBytes(*key->world);
            early->keys[k] = std::move(key);
            early->worldMask |= 1u << k;
        }
        if (bytes > available) {
            disableStateEarly(bank);
            return;
        }
        bank.earlyBytes = bytes;
        bank.early = std::move(early);
        bank.pendingEarly.store(bank.early.get(), std::memory_order_release);
    }
