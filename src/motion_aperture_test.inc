// R080-F2: switching wall segments that touch are one opening for Motion (composite apertures).
// legacyMotionAnchors is findMotionAnchors exactly as it was before F2. It is the reference for the
// layouts that were already supported: they must stay the same bit for bit.
std::optional<MotionAnchorLayout> legacyMotionAnchors(const Scene& scene, Vec3 listener, bool* topologyLimited,
                                                      const char** topologyReason) {
    if (topologyLimited) *topologyLimited = false;
    if (topologyReason) *topologyReason = nullptr;
    if (scene.stateAxes.empty()) return {};
    const auto hasPlate = [](const Zone& zone) { return zone.z >= 0.; };
    const CeilingPlan plan(scene);
    const bool exterior = plan.polygons.size() == 1;
    const bool inFirst = !plan.polygons.empty() && pointInZone(plan.polygons[0], listener.x, listener.y);
    const bool inSecond = plan.polygons.size() >= 2 && pointInZone(plan.polygons[1], listener.x, listener.y);
    const bool validHeight = listener.z > 0. && listener.z < scene.height &&
        !std::any_of(scene.floorZones.begin(), scene.floorZones.end(), hasPlate) &&
        !std::any_of(scene.ceilZones.begin(), scene.ceilZones.end(), hasPlate);
    const bool supported = scene.ceilMat >= 0 && validHeight &&
        (exterior || (plan.polygons.size() == 2 && inFirst != inSecond));
    const size_t home = inFirst ? 0 : 1;
    const size_t away = 1 - home;
    const auto& axis = scene.stateAxes.front();
    std::vector<bool> opens(scene.walls.size());
    const bool zoned = scene.ceilMat < 0 && scene.ceilZones.size() == 1 && scene.ceilZones.front().mat >= 0;
    bool roofSolid = zoned && scene.mats[(size_t)scene.ceilZones.front().mat].tau[3] < .98;
    for (const auto& key : axis.keys) {
        if (key.overrides.empty()) continue;
        const auto variant = buildStateKeyScene(scene, axis.id, key.index);
        if (roofSolid) {
            const int m = variant.ceilZones.front().mat;
            roofSolid = m >= 0 && variant.mats[(size_t)m].tau[3] < .98;
        }
        for (size_t w = 0; w < variant.walls.size(); ++w) {
            const auto& mat = variant.mats[(size_t)variant.walls[w].mat];
            opens[w] = opens[w] || std::all_of(mat.tau.begin(), mat.tau.end(), [](double tau) { return tau >= .98; });
        }
    }

    std::optional<MotionAnchorLayout> result;
    const char* zonedReason = roofSolid ? "motion-door-unsealed-room" : "motion-door-missing-room-roof";
    int switching = 0;
    for (size_t i = 0; i < scene.walls.size(); ++i) {
        const auto& wall = scene.walls[i];
        const double bottom = std::max(0., wall.z0), top = std::min(scene.height, wall.z1);
        if (!opens[i] || scene.mats[(size_t)wall.mat].tau[3] >= .98 || top - bottom < .20) continue;
        const double dx = wall.bx - wall.ax, dy = wall.by - wall.ay;
        const double width = std::hypot(dx, dy);
        if (width < .15) continue;
        ++switching;
        if (!supported && !(roofSolid && validHeight)) continue;

        MotionAnchorLayout layout;
        layout.opening = {(wall.ax + wall.bx) * .5, (wall.ay + wall.by) * .5,
                          std::clamp(listener.z, bottom + .10, top - .10)};
        layout.normal = {-dy / width, dx / width, 0.};
        layout.tangent = {dx / width, dy / width, 0.};
        layout.width = width;
        layout.bottom = bottom;
        layout.top = top;
        if (zoned) {
            for (size_t f = 0; f < plan.polygons.size(); ++f) {
                const auto& face = plan.polygons[f];
                auto candidate = layout;
                if (!placeExteriorMotionAnchors(scene, face, plan.bounds[f], listener, candidate) ||
                    !motionRoofMatches(scene.ceilZones.front(), face, candidate) ||
                    !closedMotionZonedPerimeter(scene, face)) continue;
                const auto first = candidate.perimeter.begin();
                const auto end = first + candidate.perimeterCount;
                if (std::none_of(first, end, [&](const MotionAnchorLayout::WallPlane& plane) {
                    return dot(plane.inward, candidate.normal) < -.999 &&
                        std::abs(dot(candidate.opening - plane.point, plane.inward)) <= .002;
                })) continue;
                candidate.zonedRoof = true;
                result = candidate;
                break;
            }
            continue;
        }
        if (exterior) {
            if (!scene.ceilingInfinite && closedMotionPerimeter(scene, plan.polygons.front()) &&
                placeExteriorMotionAnchors(scene, plan.polygons.front(), plan.bounds.front(), listener, layout))
                result = layout;
            continue;
        }
        if (layout.depth(listener) > 0.) layout.normal = layout.normal * -1.;
        const auto onSide = [&](size_t room, double sign) {
            for (const auto& p : plan.polygons[room].poly)
                if (sign * layout.depth({p.first, p.second, listener.z}) < -.002) return false;
            return true;
        };
        if (!onSide(home, -1.) || !onSide(away, 1.)) continue;

        const double nearDepth = std::clamp(.18 * width, .15, .36);
        layout.crossing = std::clamp(.07 * width, .05, .12);
        layout.poses[1] = layout.opening - layout.normal * nearDepth;
        layout.poses[2] = layout.opening + layout.normal * nearDepth;
        const auto inside = [&](size_t room, Vec3 p) { return pointInZone(plan.polygons[room], p.x, p.y); };
        if (!inside(home, layout.poses[1]) || !inside(away, layout.poses[2])) continue;

        const auto center = [&](size_t room) {
            const auto& b = plan.bounds[room];
            return Vec3{(b.x0 + b.x1) * .5, (b.y0 + b.y1) * .5, listener.z};
        };
        layout.poses[0] = layout.depth(listener) < -nearDepth - .20 ? listener : center(home);
        layout.poses[3] = center(away);
        if (!inside(home, layout.poses[0]) || !inside(away, layout.poses[3]) ||
            layout.depth(layout.poses[0]) > -nearDepth - .20 || layout.depth(layout.poses[3]) < nearDepth + .20) continue;
        for (size_t k = 0; k < layout.poses.size(); ++k) layout.depths[k] = layout.depth(layout.poses[k]);
        result = layout;
    }
    if (switching > 1) result.reset(); // More than one switching opening needs a graph.
    if (switching > 0 && !result) {
        if (topologyLimited) *topologyLimited = true;
        if (topologyReason) *topologyReason = switching == 1 && scene.ceilMat < 0 && validHeight &&
            scene.ceilZones.size() <= 1 ? zonedReason : "motion-door-topology-single-anchor";
    }
    return result;
}

bool sameBits(double a, double b) {
    return std::memcmp(&a, &b, sizeof a) == 0;
}

bool sameBits(Vec3 a, Vec3 b) {
    return sameBits(a.x, b.x) && sameBits(a.y, b.y) && sameBits(a.z, b.z);
}

bool sameLayout(const MotionAnchorLayout& a, const MotionAnchorLayout& b) {
    bool same = a.poseCount == b.poseCount && a.exterior == b.exterior && a.zonedRoof == b.zonedRoof &&
        sameBits(a.opening, b.opening) && sameBits(a.normal, b.normal) && sameBits(a.tangent, b.tangent) &&
        sameBits(a.crossing, b.crossing) && sameBits(a.width, b.width) && sameBits(a.bottom, b.bottom) &&
        sameBits(a.top, b.top) && a.perimeterCount == b.perimeterCount && sameBits(a.roomDepth, b.roomDepth) &&
        sameBits(a.roomHalfWidth, b.roomHalfWidth) && sameBits(a.ceiling, b.ceiling);
    for (size_t i = 0; i < a.poses.size(); ++i)
        same = same && sameBits(a.poses[i], b.poses[i]) && sameBits(a.depths[i], b.depths[i]);
    for (size_t i = 0; i < a.perimeter.size(); ++i)
        same = same && sameBits(a.perimeter[i].point, b.perimeter[i].point) &&
            sameBits(a.perimeter[i].inward, b.perimeter[i].inward);
    return same;
}

struct Topology {
    std::optional<MotionAnchorLayout> layout;
    bool limited = false;
    const char* reason = nullptr;
};

Topology anchorsOf(const Scene& scene, Vec3 listener, bool legacy) {
    Topology t;
    t.layout = legacy ? legacyMotionAnchors(scene, listener, &t.limited, &t.reason)
                      : findMotionAnchors(scene, listener, &t.limited, &t.reason);
    return t;
}

Scene parsed(const std::string& text, const std::string& name) {
    std::istringstream input(text);
    return parseScene(input, name);
}

// Replace each fragment that occurs exactly once in the text.
std::string edited(std::string text, std::initializer_list<std::pair<const char*, const char*>> edits) {
    for (const auto& [from, to] : edits) {
        const auto at = text.find(from);
        const bool once = at != std::string::npos && text.find(from, at + 1) == std::string::npos;
        if (!once) std::printf("fixture fragment not found exactly once: %s\n", from);
        check(once, "Fixture edit applies exactly once");
        if (once) text.replace(at, std::strlen(from), to);
    }
    return text;
}

namespace aperture = verb::test::aperture;
constexpr const char* doorWall = "wall 5 2.3 5 3.7 Wooden_door 0 2.2\n";
constexpr const char* doorTag = "#@verbroom-editor-v1 wall 9 \"Studio Door\" \"Studio_Door\" 0 0\n";

// C4: one doorway drawn as two leaves side by side.
std::string doubleLeaf() {
    return edited(aperture::studio, {
        {doorWall, "wall 5 2.3 5 3.0 Wooden_door 0 2.2\nwall 5 3.0 5 3.7 Wooden_door 0 2.2\n"},
        {doorTag, "#@verbroom-editor-v1 wall 9 \"Leaf A\" \"Studio_Door\" 0 0\n"
                  "#@verbroom-editor-v1 wall 10 \"Leaf B\" \"Studio_Door\" 0 0\n"}});
}

// C4b: the leaf and the transom above it open together: one full-height opening.
std::string leafAndTransom() {
    return edited(aperture::studio, {
        {doorTag, "#@verbroom-editor-v1 wall 9 \"Studio Door\" \"Studio_Door\" 0 0\n"
                  "#@verbroom-editor-v1 wall 8 \"Lintel\" \"Studio_Door\" 0 0\n"}});
}

// C5: a door and a window with solid wall between them in the same partition.
std::string doorAndWindow() {
    return edited(aperture::studio, {
        {"wall 5 0 5 2.3 Studio_partition\n",
         "wall 5 0 5 0.8 Studio_partition\nwall 5 0.8 5 1.8 Studio_partition 0 1.0\n"
         "wall 5 0.8 5 1.8 Window_glass 1.0 2.0\nwall 5 0.8 5 1.8 Studio_partition 2.0 3.2\n"
         "wall 5 1.8 5 2.3 Studio_partition\n"},
        {doorTag, "#@verbroom-editor-v1 wall 13 \"Studio Door\" \"Openings\" 0 0\n"
                  "#@verbroom-editor-v1 wall 8 \"Window\" \"Openings\" 0 0\n"},
        {"stateSet 1 1 group \"Studio_Door\"", "stateSet 1 1 group \"Openings\""}});
}

// C5b: the partition door and a window to the street open together.
std::string doorAndStreetWindow() {
    return edited(aperture::studio, {
        {"wall 0 6 0 0 Control_wall\n",
         "wall 0 6 0 3.5 Control_wall\nwall 0 3.5 0 2.5 Control_wall 0 1.0\n"
         "wall 0 3.5 0 2.5 Window_glass 1.0 2.0\nwall 0 3.5 0 2.5 Control_wall 2.0 3.2\n"
         "wall 0 2.5 0 0 Control_wall\n"},
        {doorTag, "#@verbroom-editor-v1 wall 13 \"Studio Door\" \"Openings\" 0 0\n"
                  "#@verbroom-editor-v1 wall 7 \"Street window\" \"Openings\" 0 0\n"},
        {"stateSet 1 1 group \"Studio_Door\"", "stateSet 1 1 group \"Openings\""}});
}

// C2a: rooms A-B-C in a row, both doors in one group.
std::string chain() {
    return edited(aperture::studio, {
        {"seed 101\n", "seed 105\n"},
        {"wall 5 0 12 0 Live_wall\nwall 12 0 12 6 Live_wall\nwall 12 6 5 6 Live_wall\n",
         "wall 5 0 10 0 Live_wall\nwall 10 0 18 0 Hall_wall\nwall 18 0 18 6 Hall_wall\n"
         "wall 18 6 10 6 Hall_wall\nwall 10 6 5 6 Live_wall\n"},
        {doorWall, "wall 5 2.3 5 3.7 Wooden_door 0 2.2\nwall 10 0 10 2.3 Studio_partition\n"
                   "wall 10 3.7 10 6 Studio_partition\nwall 10 2.3 10 3.7 Studio_partition 2.2 3.2\n"
                   "wall 10 2.3 10 3.7 Wooden_door 0 2.2\n"},
        {"source Live_Src 8.5 3.0 1.5 180 0 0 0\n", "source Hall_Src 14.0 3.0 1.5 180 0 0 0\n"},
        {doorTag, "#@verbroom-editor-v1 wall 11 \"Door A-B\" \"Chain_Doors\" 0 0\n"
                  "#@verbroom-editor-v1 wall 15 \"Door B-C\" \"Chain_Doors\" 0 0\n"},
        {"stateSet 1 1 group \"Studio_Door\"", "stateSet 1 1 group \"Chain_Doors\""}});
}

// sceneText of a saved .verbroom preset, or an empty string when the file is not there.
std::string presetSceneText(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    const std::string data{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const std::string key = "sceneText=\"";
    const auto start = data.find(key);
    if (start == std::string::npos) return {};
    const auto end = data.find('"', start + key.size());
    const auto raw = data.substr(start + key.size(), end - start - key.size());
    std::string text;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] != '&') {
            text += raw[i];
            continue;
        }
        const auto semicolon = raw.find(';', i);
        const auto entity = raw.substr(i + 1, semicolon - i - 1);
        if (entity == "amp") text += '&';
        else if (entity == "lt") text += '<';
        else if (entity == "gt") text += '>';
        else if (entity == "quot") text += '"';
        else if (entity == "apos") text += '\'';
        else if (!entity.empty() && entity[0] == '#')
            text += (char)(entity.size() > 1 && (entity[1] == 'x' || entity[1] == 'X')
                ? std::stoi(entity.substr(2), nullptr, 16) : std::stoi(entity.substr(1)));
        i = semicolon;
    }
    return text;
}

void unchangedLayout(const std::string& name, const Scene& scene, Vec3 listener) {
    const auto now = anchorsOf(scene, listener, false), before = anchorsOf(scene, listener, true);
    const bool same = now.layout && before.layout && sameLayout(*now.layout, *before.layout) &&
        now.limited == before.limited && !now.reason && !before.reason;
    std::printf("aperture-unchanged,%s,layout=%d,poses=%d,width=%.3f,bit_identical=%d\n", name.c_str(),
                (bool)now.layout, now.layout ? now.layout->poseCount : 0, now.layout ? now.layout->width : 0., same);
    check(same, "A supported door keeps its Motion layout bit for bit");
}

void stillSingleAnchor(const std::string& name, const Scene& scene) {
    const auto now = anchorsOf(scene, scene.listenerPos, false), before = anchorsOf(scene, scene.listenerPos, true);
    const auto expected = [](const Topology& t) {
        return !t.layout && t.limited && t.reason && std::strcmp(t.reason, "motion-door-topology-single-anchor") == 0;
    };
    std::printf("aperture-negative,%s,reason=%s,legacy=%s\n", name.c_str(), now.reason ? now.reason : "-",
                before.reason ? before.reason : "-");
    check(expected(now) && expected(before), "Separate openings keep the one-photo fallback");
}

void apertureLayouts(const Scene& room) {
    const auto library = parsed(verbp::studioDoorStatesRoom().text, "Studio door");
    unchangedLayout("library Studio door", library, library.listenerPos);
    unchangedLayout("library Studio door with two sources", room, room.listenerPos);
    const auto house = parsed(verb::test::motionHouse, "House");
    unchangedLayout("house fixture", house, house.listenerPos);
    unchangedLayout("house fixture, listener outside", house, {3., 7., house.listenerPos.z});
    const auto street = loadStreet();
    unchangedLayout("street D8", street.scene, street.scene.listenerPos);
    const auto reference = parsed(aperture::studio, "R0 one door");
    unchangedLayout("R0 one door", reference, reference.listenerPos);
    if (std::ifstream("out/R070/T0/scenes/S1_Closed.txt")) {
        std::vector<Scene> refs;
        const auto s1 = loadT0States("S1", refs);
        unchangedLayout("T0 S1", s1, s1.listenerPos);
    } else {
        std::printf("aperture-unchanged,T0 S1,skipped (out/R070/T0 absent)\n");
    }
    for (const char* path : {"test/house.verbroom", "test/Studio door (Scene States_test).verbroom"}) {
        const auto text = presetSceneText(path);
        if (text.empty()) {
            std::printf("aperture-unchanged,%s,skipped (preset absent)\n", path);
            continue;
        }
        std::printf("aperture-preset,%s,scene_text_hash=%016llx,bytes=%zu\n", path,
                    (unsigned long long)std::hash<std::string>{}(text), text.size());
        const auto preset = parsed(text, path);
        unchangedLayout(path, preset, preset.listenerPos);
    }

    // The derived fixtures are the scenes measured in R080-F1, when that study is present.
    const std::array<std::pair<const char*, std::string>, 7> study{{
        {"F1_R0_studio_ref.txt", aperture::studio}, {"F1_C4_double_leaf.txt", doubleLeaf()},
        {"F1_C4b_stacked_full_height.txt", leafAndTransom()}, {"F1_C5_door_window_partition.txt", doorAndWindow()},
        {"F1_C5b_door_and_exterior_window.txt", doorAndStreetWindow()}, {"F1_C2a_chain3_one_group.txt", chain()},
        {"F1_C1_corridor_S4.txt", aperture::corridor}}};
    for (const auto& [file, text] : study) {
        std::ifstream f1(std::string("out/R080/F1/scenes/") + file);
        if (!f1) continue;
        const bool same = serializeScene(parseScene(f1, file), 17) == serializeScene(parsed(text, file), 17);
        std::printf("aperture-fixture,%s,same_as_F1=%d\n", file, same);
        check(same, "Test fixture matches the R080-F1 scene");
    }

    const auto one = findMotionAnchors(reference, reference.listenerPos);
    check(one && one->poseCount == 4 && !one->exterior, "R0 has four poses through one door");
    if (!one) return;
    const auto leaves = parsed(doubleLeaf(), "C4 double leaf");
    const auto doubleNow = anchorsOf(leaves, leaves.listenerPos, false);
    const auto doubleBefore = anchorsOf(leaves, leaves.listenerPos, true);
    std::printf("aperture-composite,C4 double leaf,poses=%d,same_as_R0=%d,legacy=%s\n",
                doubleNow.layout ? doubleNow.layout->poseCount : 0, doubleNow.layout && sameLayout(*doubleNow.layout, *one),
                doubleBefore.reason ? doubleBefore.reason : "-");
    check(doubleNow.layout && !doubleNow.limited && !doubleNow.reason && sameLayout(*doubleNow.layout, *one),
          "Two leaves of one doorway give the layout of the single door");
    check(!doubleBefore.layout, "Before F2 the two leaves were rejected as two doors");

    const auto stacked = parsed(leafAndTransom(), "C4b leaf and transom");
    const auto stackedNow = anchorsOf(stacked, stacked.listenerPos, false);
    bool sameAsDoor = false;
    if (stackedNow.layout) {
        auto lowered = *stackedNow.layout;
        lowered.top = one->top;
        sameAsDoor = sameBits(stackedNow.layout->top, stacked.height) && sameLayout(lowered, *one);
    }
    std::printf("aperture-composite,C4b leaf and transom,poses=%d,top=%.3f,same_as_R0_except_top=%d\n",
                stackedNow.layout ? stackedNow.layout->poseCount : 0, stackedNow.layout ? stackedNow.layout->top : 0.,
                sameAsDoor);
    check(stackedNow.layout && !stackedNow.limited && sameAsDoor,
          "A leaf with its transom is one full-height opening with the door's layout");

    auto side = parsed(std::string(verb::test::motionHouse) + "#@verbroom-editor-v2 stateSet 1 1 group \"Side\" open\n",
                       "House with two independent holes");
    stillSingleAnchor("house Side", side);
    auto streetDoor = street.scene;
    streetDoor.walls[0].editor.group = "Studio_Door";
    stillSingleAnchor("street walls[0] in the door group", streetDoor);
    stillSingleAnchor("C1 two halls and a corridor", parsed(aperture::corridor, "C1"));
    stillSingleAnchor("C2a chain of rooms", parsed(chain(), "C2a"));
    stillSingleAnchor("C5 door and window in one partition", parsed(doorAndWindow(), "C5"));
    stillSingleAnchor("C5b door and street window", parsed(doorAndStreetWindow(), "C5b"));
}

// Motion with the double-leaf door against static Physics: identical at the authored listener and
// close while the listener walks through the doorway (the four poses of the single door).
void apertureMotion() {
    const auto start = Clock::now();
    const auto scene = parsed(doubleLeaf(), "C4 double leaf");
    const auto setup = [](bool motion) {
        auto cfg = config(false, 8000);
        cfg.motionTail = motion;
        cfg.maxEarlyDelaySec = .4;
        return cfg;
    };
    Engine motion(scene, setup(true));
    drainMotion(motion);
    const auto status = motion.stateTailStatus();
    std::printf("aperture-motion,status phase=%d anchors=%d limited=%d extraMB=%.3f reason=%s\n", (int)status.phase,
                status.motionAnchorCount, status.motionAnchorsLimited, status.extraMemoryMB, status.reasonCode);
    check(status.phase == StateTailPhase::Ready && status.motionAnchorCount == 4 && !status.motionAnchorsLimited &&
          status.extraMemoryMB <= 256., "The double-leaf door publishes four poses for both keys");
    constexpr std::array<std::array<double, 2>, 7> walk{{
        {2.5, 3.}, {4.3, 3.}, {4.75, 3.}, {5.25, 3.}, {5.7, 3.}, {7., 4.5}, {10.5, 3.}}};
    for (const auto [lx, ly] : walk) {
        const bool authored = lx == scene.listenerPos.x && ly == scene.listenerPos.y;
        motion.setListener(lx, ly, scene.listenerPos.z, scene.listenerYaw);
        Engine physics(atListener(scene, ly, lx), setup(false));
        drain(physics);
        for (double x : {0., 1.}) {
            motion.setSceneState(x);
            physics.setSceneState(x);
            for (int mask : {3, 4}) {
                const double a = total(response(motion, mask)[0]), b = total(response(physics, mask)[0]);
                const double delta = db(a / b);
                const double limit = authored ? .001 : mask == 4 ? 4. : 2.;
                std::printf("aperture-motion,listener=%.2f/%.2f,x=%.0f,%s,delta_dB=%+.4f,limit=%.3f\n", lx, ly, x,
                            mask == 4 ? "Tail" : "Direct+Early", delta, limit);
                check(std::isfinite(delta) && std::abs(delta) <= limit, authored
                      ? "Motion equals Physics at the authored listener" : "Motion follows Physics through the doorway");
            }
        }
    }
    std::printf("aperture-motion,seconds=%.1f\n", std::chrono::duration<double>(Clock::now() - start).count());
}
