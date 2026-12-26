void houseStatic(const Scene& house) {
    const auto outside = findMotionAnchors(house, {3., 7., house.listenerPos.z});
    check(outside && outside->exterior && outside->depth(outside->poses.front()) < 0. &&
          outside->depth(outside->poses[2]) > 0., "A preset authored with the listener outside still receives an indoor photo");
    const auto cfg = setup(true, false, 36000);
    Engine live(house, cfg);
    drainMotion(live);
    check(anchorsReady(live) && live.stateTailStatus().extraMemoryMB <= 256.,
          "House publishes four listener poses for both keys within the bank budget");

    constexpr std::array<std::array<double, 2>, 6> positions{{
        {3., 3.}, {3., 6.}, {3., 7.}, {3., 9.}, {3., 12.}, {6.5, 9.5}}};
    std::array<std::array<double, 2>, 2> home{}, away{}, referenceHome{}, referenceAway{};
    for (size_t i = 0; i < positions.size(); ++i) {
        const auto [px, py] = positions[i];
        live.setListener(px, py, house.listenerPos.z, house.listenerYaw);
        Engine fixed(atListener(house, py, px), setup(false, false, 36000));
        drain(fixed);
        for (int x : {0, 1}) {
            live.setSceneState(x);
            fixed.setSceneState(x);
            for (int mask : {3, 4}) {
                const auto a = response(live, mask), b = response(fixed, mask);
                bool match = true;
                for (size_t s = 0; s < a.size(); ++s) {
                    const double motion = total(a[s]), physics = total(b[s]);
                    const double delta = db(motion / physics);
                    double shape = 0.;
                    if (mask == 4) {
                        for (size_t w = 0; w < a[s].size(); ++w) {
                            const double share = b[s][w] / physics;
                            if (share <= .04) continue;
                            const double error = db((a[s][w] / motion) / share);
                            shape += share * error * error;
                        }
                        if (i == 0) {
                            home[(size_t)x][s] = motion;
                            referenceHome[(size_t)x][s] = physics;
                        }
                        if (i == 2) {
                            away[(size_t)x][s] = motion;
                            referenceAway[(size_t)x][s] = physics;
                        }
                    }
                    std::printf("house %.2f/%.2f key=%d mask=%d stem=%zu delta=%+.4f shape=%.4f dB\n",
                                px, py, x, mask, s, delta, std::sqrt(shape));
                    if (mask == 4 && shape > 16.) {
                        std::printf("window energy shares, Motion/Physics");
                        for (size_t w = 0; w < a[s].size(); ++w) std::printf(" %.4f/%.4f", a[s][w] / motion, b[s][w] / physics);
                        std::printf("\n");
                    }
                    match &= std::isfinite(delta) && std::abs(delta) <= (mask == 4 ? 4. : 2.) && shape <= 16.;
                }
                check(match, "House stems match Physics levels and significant windows");
            }
        }
    }
    const auto agrees = [](double m0, double m1, double p0, double p1) {
        return db(m0 / m1) < -6. && std::abs(db((m0 / m1) / (p0 / p1))) <= 4.;
    };
    check(agrees(away[0][0], home[0][0], referenceAway[0][0], referenceHome[0][0]) &&
          agrees(home[0][1], away[0][1], referenceHome[0][1], referenceAway[0][1]),
          "A closed door attenuates the opposite source as much as Physics in both directions");
    check(db(home[0][0] / home[1][0]) > -2. && db(away[0][1] / away[1][1]) > -2.,
          "A closed door preserves the same-side source");
    Engine offline(house, cfg);
    const bool copied = offline.copyTailForOffline(live);
    offline.setListener(positions.back()[0], positions.back()[1], house.listenerPos.z, house.listenerYaw);
    offline.setSceneState(1.);
    const auto a = response(live, 4), b = response(offline, 4);
    check(copied && std::abs(db(total(a[0]) / total(b[0]))) < .01 &&
          std::abs(db(total(a[1]) / total(b[1]))) < .01, "Offline rendering copies the house field and both stems");
}

PathResult houseWalk(Engine& engine, const Scene& scene, bool reverse, int automation, int mask, bool tone) {
    constexpr int walkSeconds = 8;
    constexpr int blocks = walkSeconds * second;
    const auto start = scene.listenerPos;
    const auto x = [&](double u) { return automation < 2 ? (double)automation : u; };
    const auto move = [&](double u) {
        engine.setListener(start.x, start.y + 4. * (reverse ? 1. - u : u), start.z, scene.listenerYaw);
        engine.setSceneState(x(u));
    };
    move(0.);
    engine.setSoloMask(mask);
    Audio audio(engine, hostBlock);
    audio.tick(engine, 2 * second);
    PathResult result;
    std::array<int, 12> counts{};
    std::array<std::vector<float>, 2> samples;
    uint32_t seed = 78103u;
    for (int b = -2 * second; b < blocks + 2 * second; ++b) {
        const double u = std::clamp((double)b / blocks, 0., 1.);
        move(u);
        for (int n = 0; n < hostBlock; ++n) {
            const double phase = 2. * kPi * ((b + 2 * second) * hostBlock + n) / 240.;
            seed = seed * 1664525u + 1013904223u;
            const float sample = tone ? (float)(.06 * std::sin(3. * phase) + .03 * std::sin(10. * phase) + .04 * std::sin(35. * phase))
                : .24f * ((seed >> 8) / 16777216.f - .5f);
            for (auto& in : audio.in) in[(size_t)n] = sample;
        }
        audio.tick(engine);
        if (b < -second || (b >= blocks && b < blocks + second)) continue;
        const size_t bin = b < 0 ? 0u : b >= blocks ? 11u : 1u + (size_t)(10 * b / blocks);
        ++counts[bin];
        for (size_t s = 0; s < result.levels.size(); ++s) {
            if (tone && b >= -2 && b < blocks) samples[s].insert(samples[s].end(), audio.out[2 * s].begin(), audio.out[2 * s].end());
            for (size_t r = 0; r < 2; ++r)
                for (float sample : audio.out[2 * s + r]) result.levels[s][bin] += (double)sample * sample;
        }
    }
    for (size_t s = 0; s < result.levels.size(); ++s) {
        for (size_t i = 0; i < counts.size(); ++i) result.levels[s][i] = db(result.levels[s][i] / (counts[i] * hostBlock));
        std::vector<double> band;
        for (size_t i = 0; i + 240 <= samples[s].size(); i += 120) band.push_back(bandEnergy(samples[s], i));
        double ratio = 1.;
        for (size_t i = 2; i + 2 < band.size(); ++i)
            ratio = std::max(ratio, band[i] / std::max({1.e-28, band[i - 2], band[i + 2]}));
        result.spikes[s] = db(ratio);
    }
    return result;
}

void houseMotion(const Scene& house) {
    Engine engine(house, setup(true, false, 36000));
    drainMotion(engine);
    const auto photos = engine.tailRefreshCount();
    for (bool reverse : {false, true}) {
        for (int automation : {0, 1, 2}) {
            const auto tail = houseWalk(engine, house, reverse, automation, 4, true);
            const auto full = houseWalk(engine, house, reverse, automation, 0, true);
            std::printf("house walk reverse=%d automation=%d HF tail %.3f/%.3f full %.3f/%.3f dB\n",
                        reverse, automation, tail.spikes[0], tail.spikes[1], full.spikes[0], full.spikes[1]);
            check(*std::max_element(tail.spikes.begin(), tail.spikes.end()) <= 6.02 &&
                  *std::max_element(full.spikes.begin(), full.spikes.end()) <= 6.02,
                  "Both moving stems pass the C1b 4–8 kHz, 5 ms spike threshold");
        }
        const auto noise = houseWalk(engine, house, reverse, 0, 4, false);
        bool trends = true;
        for (size_t s = 0; s < noise.levels.size(); ++s) {
            auto levels = noise.levels[s];
            if (reverse) std::reverse(levels.begin(), levels.end());
            const double sign = s ? 1. : -1.;
            for (size_t i = 1; i < levels.size(); ++i)
                trends &= sign * (levels[i] - levels[i - 1]) >= -2.;
            trends &= sign * (levels.back() - levels.front()) > 8.;
            std::printf("house closed reverse=%d stem=%zu levels_dB", reverse, s);
            for (double level : levels) std::printf(" %.4f", level);
            std::printf("\n");
        }
        check(trends, "Closed door crossing is monotone within 2 dB of local variation");
    }
    check(engine.tailRefreshCount() == photos, "House path and state automation reuse the prepared photos");

    std::istringstream multiple(std::string(verb::test::motionHouse) +
        "#@verbroom-editor-v2 stateSet 1 1 group \"Side\" open\n");
    auto unsupported = parseScene(multiple, "House with two independent holes");
    unsupported.length = .2;
    auto fallbackConfig = setup(true, false, 4000);
    fallbackConfig.motionGraphBank = false; // 0.8.0: no pose graph
    Engine fallback(unsupported, fallbackConfig);
    drainMotion(fallback);
    const auto status = fallback.stateTailStatus();
    check(status.phase == StateTailPhase::Unavailable && status.motionAnchorCount == 1 && status.motionAnchorsLimited &&
          std::string_view(status.reasonCode) == "motion-door-topology-single-anchor",
          "Without the pose graph two openings report the one-photo fallback");

    // 0.8.1: the pose graph (on by default) follows the listener through both openings of the house.
    Engine walking(unsupported, setup(true, false, 4000));
    drainMotion(walking);
    Audio silence(walking, hostBlock);
    for (int i = 0; i < 64; ++i) {
        const auto info = walking.motionGraphBankInfo();
        if (!info.planned || info.built || info.limited) break;
        walking.runWorkerStep();
        silence.tick(walking, 8);
    }
    const auto info = walking.motionGraphBankInfo();
    const auto graph = walking.stateTailStatus();
    std::printf("house two holes graph built=%d nodes=%d phase=%d anchors=%d reason=%s\n", info.built, info.nodes,
                (int)graph.phase, graph.motionAnchorCount, graph.reasonCode);
    check(info.built && graph.phase == StateTailPhase::Ready && graph.motionAnchorCount == info.nodes && info.nodes > 1 &&
          !graph.motionAnchorsLimited && std::string_view(graph.reasonCode).empty(),
          "With the pose graph two openings of the house are followed (Ready, one anchor per node)");
}
