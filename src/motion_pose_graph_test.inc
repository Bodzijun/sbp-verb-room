// R080-F4: the listener pose graph of Motion (B-lite step 1, geometry only). For one opening the graph
// must be the layout of findMotionAnchors and locate() the float result of MotionAnchorLayout::sample,
// bit for bit; scenes with several openings of R080-F1 give trees of rooms; other topologies give a
// reason. f2MotionAnchors is findMotionAnchors exactly as R080-F2 left it (before the aperture scan
// was shared with the graph); the refactored function must give the same layouts and codes.
std::optional<MotionAnchorLayout> f2MotionAnchors(const Scene& scene, Vec3 listener,
                                                           bool* topologyLimited = nullptr,
                                                           const char** topologyReason = nullptr) {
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

    // Switching segments that touch form one opening: collinear pieces whose spans along the line
    // touch or overlap while their heights touch or overlap (a double-leaf door, a leaf with its
    // transom). Separate openings, even in the same partition, still need a graph.
    constexpr double touching = .002;
    std::vector<size_t> segments;
    for (size_t i = 0; i < scene.walls.size(); ++i) {
        const auto& wall = scene.walls[i];
        const double bottom = std::max(0., wall.z0), top = std::min(scene.height, wall.z1);
        if (!opens[i] || scene.mats[(size_t)wall.mat].tau[3] >= .98 || top - bottom < .20) continue;
        if (std::hypot(wall.bx - wall.ax, wall.by - wall.ay) < .15) continue;
        segments.push_back(i);
    }
    std::vector<size_t> parent(segments.size());
    for (size_t i = 0; i < parent.size(); ++i) parent[i] = i;
    const auto root = [&](size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    for (size_t i = 0; i < segments.size(); ++i)
        for (size_t j = i + 1; j < segments.size(); ++j) {
            const auto& p = scene.walls[segments[i]];
            const auto& q = scene.walls[segments[j]];
            const Vec3 a{p.ax, p.ay, 0.}, b{p.bx, p.by, 0.}, c{q.ax, q.ay, 0.}, e{q.bx, q.by, 0.};
            const Vec3 along = unit(b - a), across{-along.y, along.x, 0.};
            if (std::abs(dot(c - a, across)) > touching || std::abs(dot(e - a, across)) > touching) continue;
            const double from = std::min(dot(c - a, along), dot(e - a, along));
            const double to = std::max(dot(c - a, along), dot(e - a, along));
            if (from > dot(b - a, along) + touching || to < -touching) continue;
            if (q.z0 > p.z1 + touching || p.z0 > q.z1 + touching) continue;
            parent[root(j)] = root(i);
        }
    std::vector<std::vector<size_t>> apertures;
    std::vector<size_t> aperture(segments.size(), segments.size());
    for (size_t i = 0; i < segments.size(); ++i) {
        size_t& index = aperture[root(i)];
        if (index == segments.size()) {
            index = apertures.size();
            apertures.emplace_back();
        }
        apertures[index].push_back(segments[i]);
    }

    int switching = 0;
    for (const auto& members : apertures) {
        // One segment is used as drawn. Several give the span along the first one and the union of heights.
        const auto& first = scene.walls[members.front()];
        double ax = first.ax, ay = first.ay, bx = first.bx, by = first.by, z0 = first.z0, z1 = first.z1;
        if (members.size() > 1) {
            const Vec3 a{ax, ay, 0.}, along = unit(Vec3{bx - ax, by - ay, 0.});
            double from = 1.e30, to = -1.e30;
            for (size_t m : members) {
                const auto& piece = scene.walls[m];
                for (const Vec3 end : {Vec3{piece.ax, piece.ay, 0.}, Vec3{piece.bx, piece.by, 0.}}) {
                    from = std::min(from, dot(end - a, along));
                    to = std::max(to, dot(end - a, along));
                }
                z0 = std::min(z0, piece.z0);
                z1 = std::max(z1, piece.z1);
            }
            const Vec3 start = a + along * from, end = a + along * to;
            ax = start.x;
            ay = start.y;
            bx = end.x;
            by = end.y;
        }
        const double bottom = std::max(0., z0), top = std::min(scene.height, z1);
        const double dx = bx - ax, dy = by - ay;
        const double width = std::hypot(dx, dy);
        ++switching;
        if (!supported && !(roofSolid && validHeight)) continue;

        MotionAnchorLayout layout;
        layout.opening = {(ax + bx) * .5, (ay + by) * .5,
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

const char* reasonOf(const MotionPoseGraph& graph) {
    const char* code = motionGraphReasonCode(graph.reason);
    return code ? code : "-";
}

const char* kindOf(MotionPoseKind kind) {
    return kind == MotionPoseKind::Room ? "Room" : kind == MotionPoseKind::Threshold ? "Threshold" : "Outside";
}

// The refactored findMotionAnchors (shared aperture scan) gives what R080-F2 gave, code included.
void sameAsF2(const std::string& name, const Scene& scene, Vec3 listener) {
    bool limitedNow = false, limitedF2 = false;
    const char *reasonNow = nullptr, *reasonF2 = nullptr;
    const auto now = findMotionAnchors(scene, listener, &limitedNow, &reasonNow);
    const auto f2 = f2MotionAnchors(scene, listener, &limitedF2, &reasonF2);
    const bool sameReason = (!reasonNow && !reasonF2) || (reasonNow && reasonF2 && std::strcmp(reasonNow, reasonF2) == 0);
    const bool same = (bool)now == (bool)f2 && (!now || sameLayout(*now, *f2)) && limitedNow == limitedF2 && sameReason;
    std::printf("pose-graph-scan,%s,layout=%d,reason=%s,same_as_F2=%d\n", name.c_str(), (bool)now,
                reasonNow ? reasonNow : "-", same);
    check(same, "The shared aperture scan keeps findMotionAnchors as in R080-F2");
}

// Positions along the normal (both rooms, the thresholds, the crossing and beyond the room poses),
// beside the opening and above and below it.
std::vector<Vec3> identityGrid(const MotionAnchorLayout& layout, double height) {
    std::vector<double> depths;
    const double from = layout.depths[0] - 1.5, to = layout.depths[3] + 1.5;
    for (int i = 0; i <= 47; ++i) depths.push_back(from + (to - from) * i / 47.);
    for (double depth : layout.depths) depths.push_back(depth);
    for (double depth : {0., layout.crossing, -layout.crossing, .5 * layout.crossing}) depths.push_back(depth);
    std::vector<double> sides{0.};
    for (double s : {.25, .5, .65, 1.5, 3.}) {
        sides.push_back(s * layout.width);
        sides.push_back(-s * layout.width);
    }
    std::vector<double> heights{layout.opening.z};
    if (layout.bottom > .1) heights.push_back(layout.bottom - .05);
    if (layout.top < height - .25) heights.push_back(layout.top + .2);
    std::vector<Vec3> points;
    for (double z : heights)
        for (double side : sides)
            for (double depth : depths) {
                auto p = layout.opening + layout.normal * depth + layout.tangent * side;
                p.z = z;
                points.push_back(p);
            }
    return points;
}

// graph.locate(p) against layout.sample(p): the same float position and shadow, the edge of the two
// neighbouring poses the controller would pair and the same weight on them.
size_t locateMismatches(const MotionPoseGraph& graph, const MotionAnchorLayout& layout, const std::vector<Vec3>& points) {
    size_t wrong = 0;
    for (const auto& p : points) {
        const auto sample = layout.sample(p);
        const auto at = graph.locate(p);
        const int lower = std::min((int)sample.position, layout.poseCount - 2);
        const bool same = std::memcmp(&sample.position, &at.position, sizeof(float)) == 0 &&
            std::memcmp(&sample.shadow, &at.shadow, sizeof(float)) == 0 && at.aperture == 0 &&
            at.a >= 0 && at.b >= 0 && sameBits(graph.nodes[(size_t)at.a].pose, layout.poses[(size_t)lower]) &&
            sameBits(graph.nodes[(size_t)at.b].pose, layout.poses[(size_t)lower + 1]) &&
            at.t == sample.position - (float)lower && at.edge == graph.apertures[0].edges[(size_t)lower];
        wrong += !same;
    }
    return wrong;
}

void graphIdentity(const std::string& name, const Scene& scene, Vec3 listener) {
    sameAsF2(name, scene, listener);
    const auto layout = findMotionAnchors(scene, listener);
    const auto graph = buildMotionPoseGraph(scene, listener);
    bool structure = layout && graph.ok() && graph.apertureCount == 1 && graph.nodeCount == 4 && graph.edgeCount == 3 &&
        graph.reason == MotionGraphReason::None && sameLayout(graph.apertures[0].layout, *layout) && graph.root == 0;
    if (structure)
        for (size_t k = 0; k < 4; ++k)
            structure = structure && graph.apertures[0].chain[k] == (int)k &&
                sameBits(graph.nodes[k].pose, layout->poses[k]);
    size_t points = 0, wrong = 0, reducedWrong = 0;
    if (structure) {
        const auto grid = identityGrid(*layout, scene.height);
        points = grid.size();
        wrong = locateMismatches(graph, *layout, grid);
        auto reducedLayout = *layout;
        reducedLayout.keepRoomPoses();
        auto reduced = graph;
        reduced.keepRoomPoses();
        const bool reducedShape = reduced.nodeCount == 2 && reduced.edgeCount == 1 &&
            sameLayout(reduced.apertures[0].layout, reducedLayout) &&
            sameBits(reduced.nodes[0].pose, reducedLayout.poses[0]) && sameBits(reduced.nodes[1].pose, reducedLayout.poses[1]);
        reducedWrong = reducedShape ? locateMismatches(reduced, reducedLayout, grid) : grid.size();
    }
    std::printf("pose-graph-identity,%s,exterior=%d,zoned=%d,nodes=%d,edges=%d,points=%zu,mismatch=%zu,"
                "two_pose_mismatch=%zu,bit_identical=%d\n", name.c_str(), layout ? (int)layout->exterior : -1,
                layout ? (int)layout->zonedRoof : -1, graph.nodeCount, graph.edgeCount, points, wrong, reducedWrong,
                structure && wrong == 0 && reducedWrong == 0);
    check(structure && points >= 40 && wrong == 0 && reducedWrong == 0,
          "One opening: graph.locate equals MotionAnchorLayout::sample bit for bit (four and two poses)");
}

// R080-F1 scenes beyond the F2 fixtures.
std::string chainSequence() {
    return edited(chain(), {
        {"#@verbroom-editor-v1 wall 11 \"Door A-B\" \"Chain_Doors\" 0 0\n",
         "#@verbroom-editor-v1 wall 11 \"Door A-B\" \"Door_AB\" 0 0\n"},
        {"#@verbroom-editor-v1 wall 15 \"Door B-C\" \"Chain_Doors\" 0 0\n",
         "#@verbroom-editor-v1 wall 15 \"Door B-C\" \"Door_BC\" 0 0\n"},
        {"stateAxis 1 \"Door\"", "stateAxis 1 \"Doors\""},
        {"#@verbroom-editor-v2 stateKey 1 1 \"Open\" pos 1\n",
         "#@verbroom-editor-v2 stateKey 1 1 \"AB open\" pos 0.5\n#@verbroom-editor-v2 stateKey 1 2 \"Both open\" pos 1\n"},
        {"#@verbroom-editor-v2 stateSet 1 1 group \"Chain_Doors\" Open_aperture\n",
         "#@verbroom-editor-v2 stateSet 1 1 group \"Door_AB\" Open_aperture\n"
         "#@verbroom-editor-v2 stateSet 1 2 group \"Door_AB\" Open_aperture\n"
         "#@verbroom-editor-v2 stateSet 1 2 group \"Door_BC\" Open_aperture\n"}});
}

std::string houseTwoExits() {
    return edited(verb::test::motionHouse, {
        {"wall 0 0 6 0 shell\n", "wall 0 0 2 0 shell\nwall 2 0 4 0 leaf\nwall 4 0 6 0 shell\n"},
        {"#@verbroom-editor-v1 wall 3 \"\" \"Door\" 0 0\n#@verbroom-editor-v1 wall 5 \"\" \"Side\" 0 0\n",
         "#@verbroom-editor-v1 wall 1 \"Back door\" \"Doors\" 0 0\n#@verbroom-editor-v1 wall 5 \"Front door\" \"Doors\" 0 0\n"},
        {"stateAxis 1 \"Door\"", "stateAxis 1 \"Doors\""},
        {"stateSet 1 1 group \"Door\" open", "stateSet 1 1 group \"Doors\" open"}});
}

// Four separate exits of one house: beyond the B-lite limit of three openings.
std::string houseFourExits() {
    return edited(houseTwoExits(), {
        {"wall 6 0 6 6 shell\n", "wall 6 0 6 2 shell\nwall 6 2 6 4 leaf\nwall 6 4 6 6 shell\n"},
        {"wall 0 6 0 0 shell\n", "wall 0 6 0 4 shell\nwall 0 4 0 2 leaf\nwall 0 2 0 0 shell\n"},
        {"#@verbroom-editor-v1 wall 5 \"Front door\" \"Doors\" 0 0\n",
         "#@verbroom-editor-v1 wall 4 \"East door\" \"Doors\" 0 0\n#@verbroom-editor-v1 wall 7 \"Front door\" \"Doors\" 0 0\n"
         "#@verbroom-editor-v1 wall 10 \"West door\" \"Doors\" 0 0\n"}});
}

// Three rooms A (0..5, 0..5), B (5..10, 0..5) and C (0..10, 5..10), a door between each pair: a cycle.
constexpr char threeRoomRing[] = R"room(sr 48000
length 1.2
height 3
order 2
detect_radius .45
material shell .18 .2 .24 .3 .38 .42 .48 .1 .5
transmit shell 23 25 27 29 30 31 32
material leaf .1 .1 .12 .14 .16 .18 .2 .1 .4
transmit leaf 12 14 16 18 20 22 24
material open 0 0 0 0 0 0 0 0 0
transmit open 0 0 0 0 0 0 0
floor shell
ceiling shell
wall 0 0 10 0 shell
wall 10 0 10 10 shell
wall 10 10 0 10 shell
wall 0 10 0 0 shell
wall 5 0 5 2 shell
wall 5 2 5 3 leaf
wall 5 3 5 5 shell
wall 0 5 2 5 shell
wall 2 5 3 5 leaf
wall 3 5 7 5 shell
wall 7 5 8 5 leaf
wall 8 5 10 5 shell
listener 2.5 2.5 1.5 0
source Far 7.5 7.5 1.5 0 0 0 0
receiver L 2.45 2.5 1.5 35 .3 0 0
receiver R 2.55 2.5 1.5 145 .3 0 0
#@verbroom-editor-v1 wall 5 "A-B" "Doors" 0 0
#@verbroom-editor-v1 wall 8 "A-C" "Doors" 0 0
#@verbroom-editor-v1 wall 10 "B-C" "Doors" 0 0
#@verbroom-editor-v2 stateAxis 1 "Doors" interp linear minMs 50
#@verbroom-editor-v2 stateKey 1 0 "Closed" pos 0
#@verbroom-editor-v2 stateKey 1 1 "Open" pos 1
#@verbroom-editor-v2 stateSet 1 1 group "Doors" open
)room";

// The same rooms as a tree with three openings (A-B, A-C and C to the outside): ten nodes.
std::string threeOpeningTree() {
    return edited(threeRoomRing, {
        {"wall 7 5 8 5 leaf\n", "wall 7 5 8 5 shell\n"},
        {"wall 10 10 0 10 shell\n", "wall 10 10 6 10 shell\nwall 6 10 4 10 leaf\nwall 4 10 0 10 shell\n"},
        {"#@verbroom-editor-v1 wall 10 \"B-C\" \"Doors\" 0 0\n", "#@verbroom-editor-v1 wall 3 \"C out\" \"Doors\" 0 0\n"},
        {"#@verbroom-editor-v1 wall 5 \"A-B\"", "#@verbroom-editor-v1 wall 7 \"A-B\""},
        {"#@verbroom-editor-v1 wall 8 \"A-C\"", "#@verbroom-editor-v1 wall 10 \"A-C\""}});
}

void describeGraph(const std::string& name, const MotionPoseGraph& graph) {
    std::printf("pose-graph,%s,apertures=%d/%d,rooms=%d,nodes=%d,edges=%d,root=%d,reason=%s\n", name.c_str(),
                graph.apertureCount, graph.apertureTotal, graph.roomCount, graph.nodeCount, graph.edgeCount, graph.root,
                reasonOf(graph));
    for (int n = 0; n < graph.nodeCount; ++n) {
        const auto& node = graph.nodes[(size_t)n];
        std::printf("pose-graph-node,%s,%d,%s,room=%d,aperture=%d,pose=%.3f/%.3f/%.3f\n", name.c_str(), n, kindOf(node.kind),
                    node.room, node.aperture, node.pose.x, node.pose.y, node.pose.z);
    }
    for (int e = 0; e < graph.edgeCount; ++e) {
        const auto& edge = graph.edges[(size_t)e];
        std::printf("pose-graph-edge,%s,%d,%d-%d,aperture=%d\n", name.c_str(), e, edge.a, edge.b, edge.aperture);
    }
    for (int i = 0; i < graph.apertureCount; ++i) {
        const auto& aperture = graph.apertures[(size_t)i];
        const auto& layout = aperture.layout;
        std::printf("pose-graph-aperture,%s,%d,rooms=%d->%d,chain=%d-%d-%d-%d,width=%.3f,opening=%.3f/%.3f/%.3f,"
                    "normal=%.3f/%.3f,crossing=%.3f,exterior=%d\n", name.c_str(), i, aperture.nearRoom, aperture.farRoom,
                    aperture.chain[0], aperture.chain[1], aperture.chain[2], aperture.chain[3], layout.width,
                    layout.opening.x, layout.opening.y, layout.opening.z, layout.normal.x, layout.normal.y, layout.crossing,
                    layout.exterior);
    }
}

std::array<double, kMaxMotionPoses> nodeWeights(const MotionPoseLocation& at) {
    std::array<double, kMaxMotionPoses> w{};
    w[(size_t)at.a] += 1. - at.t;
    w[(size_t)at.b] += at.t;
    return w;
}

double weightJump(const MotionPoseLocation& p, const MotionPoseLocation& q) {
    const auto a = nodeWeights(p), b = nodeWeights(q);
    double sum = 0.;
    for (size_t n = 0; n < a.size(); ++n) sum += std::abs(a[n] - b[n]);
    return sum;
}

void printLocation(const std::string& name, const char* label, Vec3 p, const MotionPoseLocation& at) {
    std::printf("pose-graph-locate,%s,%s,p=%.3f/%.3f/%.3f,room=%d,aperture=%d,edge=%d,a=%d,b=%d,t=%.4f,position=%.4f,"
                "shadow=%.4f\n", name.c_str(), label, p.x, p.y, p.z, at.room, at.aperture, at.edge, at.a, at.b, at.t,
                at.position, at.shadow);
}

// Key points of R080-F1 5.4 for every opening: the room poses, +-0.5w and +-1.5w on the normal, two
// points 1.5w beside the opening at 0.5w depth on the near side. Each point is printed; at +-0.5w on
// the normal the listener is placed on the edge of that opening.
void keyPoints(const std::string& name, const MotionPoseGraph& graph, bool strict = true) {
    bool own = true;
    for (int i = 0; i < graph.apertureCount; ++i) {
        const auto& layout = graph.apertures[(size_t)i].layout;
        const auto at = [&](double depth, double side) {
            return layout.opening + layout.normal * depth + layout.tangent * side;
        };
        const double w = layout.width;
        const std::array<std::pair<const char*, Vec3>, 8> points{{
            {"near room pose", layout.poses[0]}, {"-1.5w", at(-1.5 * w, 0.)}, {"-0.5w", at(-.5 * w, 0.)},
            {"+0.5w", at(.5 * w, 0.)}, {"+1.5w", at(1.5 * w, 0.)}, {"far pose", layout.poses[3]},
            {"side -1.5w", at(-.5 * w, -1.5 * w)}, {"side +1.5w", at(-.5 * w, 1.5 * w)}}};
        for (const auto& [label, p] : points) {
            const auto location = graph.locate(p);
            char text[64];
            std::snprintf(text, sizeof text, "aperture %d %s", i, label);
            printLocation(name, text, p, location);
            if (std::strcmp(label, "-0.5w") == 0 || std::strcmp(label, "+0.5w") == 0) own = own && location.aperture == i;
        }
    }
    if (strict) check(own, "Half a width in front of and behind an opening the listener is on that opening's edge");
    else std::printf("pose-graph-own-edge,%s,%d\n", name.c_str(), own);
}

struct WalkResult {
    bool monotonic = true;
    double maxJump = 0.;
    int switches = 0;
    std::vector<int> apertures;
};

// Walk from p to q: within each run on one opening the position moves one way; where the opening
// changes, bisect to the switch and compare the node weights on both sides of it.
// The literal rule for comparison: the nearest opening of the listener's room (outside every room the
// nearest exterior opening), by plan distance, then the lower index.
MotionPoseLocation locateNearest(const MotionPoseGraph& graph, Vec3 p) {
    const int room = graph.roomAt(p);
    bool exterior = false;
    for (int i = 0; i < graph.apertureCount; ++i) exterior = exterior || graph.apertures[(size_t)i].farRoom < 0;
    int best = -1;
    double bestDistance = 0.;
    for (int pass = 0; pass < 2 && best < 0; ++pass)
        for (int i = 0; i < graph.apertureCount; ++i) {
            const auto& aperture = graph.apertures[(size_t)i];
            const bool candidate = pass == 1 || (room >= 0 ? aperture.nearRoom == room || aperture.farRoom == room
                                                           : !exterior || aperture.farRoom < 0);
            const double distance = graph.openingDistance(i, p);
            if (candidate && (best < 0 || distance < bestDistance)) {
                best = i;
                bestDistance = distance;
            }
        }
    auto at = graph.along(best, p);
    at.room = room;
    return at;
}

using Locator = MotionPoseLocation (*)(const MotionPoseGraph&, Vec3);

MotionPoseLocation locateGraph(const MotionPoseGraph& graph, Vec3 p) {
    return graph.locate(p);
}

// A sweep along walls between openings is not a passage: its monotonicity is not checked.
WalkResult walk(const std::string& name, const MotionPoseGraph& graph, Vec3 p, Vec3 q, bool sweep = false,
                Locator locate = locateGraph, int steps = 4000) {
    const bool quiet = locate != locateGraph;
    WalkResult result;
    const auto point = [&](double u) { return p + (q - p) * u; };
    auto previous = locate(graph, p);
    int direction = 0;
    result.apertures.push_back(previous.aperture);
    for (int s = 1; s <= steps; ++s) {
        const double u = (double)s / steps;
        const auto now = locate(graph, point(u));
        if (now.aperture != previous.aperture) {
            double lo = (double)(s - 1) / steps, hi = u;
            for (int k = 0; k < 80; ++k) {
                const double mid = .5 * (lo + hi);
                if (locate(graph, point(mid)).aperture == previous.aperture) lo = mid;
                else hi = mid;
            }
            const auto left = locate(graph, point(lo)), right = locate(graph, point(hi));
            const double jump = weightJump(left, right);
            const auto at = point(hi);
            if (!quiet) std::printf("pose-graph-switch,%s,aperture %d->%d,at=%.4f/%.4f,left a=%d b=%d t=%.6f,right a=%d b=%d t=%.6f,"
                        "weight_jump=%.3g\n", name.c_str(), left.aperture, right.aperture, at.x, at.y, left.a, left.b,
                        left.t, right.a, right.b, right.t, jump);
            result.maxJump = std::max(result.maxJump, jump);
            ++result.switches;
            result.apertures.push_back(now.aperture);
            direction = 0;
        } else if (now.position != previous.position) {
            const int sign = now.position > previous.position ? 1 : -1;
            if (direction == 0) direction = sign;
            else if (sign != direction && !sweep) {
                result.monotonic = false;
                if (!quiet) std::printf("pose-graph-walk,%s,not monotonic at u=%.5f,position %.6f -> %.6f\n", name.c_str(), u,
                            previous.position, now.position);
            }
        }
        previous = now;
    }
    std::string runs;
    for (int aperture : result.apertures) runs += std::to_string(aperture) + " ";
    if (!quiet) std::printf("pose-graph-walk,%s,from=%.2f/%.2f,to=%.2f/%.2f,apertures=%s,switches=%d,monotonic=%s,max_weight_jump=%.3g\n",
                name.c_str(), p.x, p.y, q.x, q.y, runs.c_str(), result.switches,
                sweep ? "not checked" : result.monotonic ? "1" : "0", result.maxJump);
    return result;
}

struct GraphCase {
    const char* name;
    std::string text;
    int nodes, edges, apertures, rooms;
    std::vector<std::array<Vec3, 2>> walks; // through the openings; continuous at every switch
    std::vector<std::array<Vec3, 2>> sweeps; // along walls between openings: switches reported
    int minSwitches = 1; // walks that change the opening (none for parallel openings walked one by one)
};

void graphCase(const GraphCase& c) {
    const auto scene = parsed(c.text, c.name);
    sameAsF2(c.name, scene, scene.listenerPos);
    const auto graph = buildMotionPoseGraph(scene, scene.listenerPos);
    describeGraph(c.name, graph);
    const bool shape = graph.ok() && graph.reason == MotionGraphReason::None && graph.nodeCount == c.nodes &&
        graph.edgeCount == c.edges && graph.apertureCount == c.apertures && graph.roomCount == c.rooms && graph.root == 0;
    check(shape, "The scene gives the expected pose graph");
    if (!graph.ok()) return;
    bool chains = true;
    for (int i = 0; i < graph.apertureCount; ++i) {
        const auto& aperture = graph.apertures[(size_t)i];
        for (size_t k = 0; k < 4; ++k)
            chains = chains && sameBits(graph.nodes[(size_t)aperture.chain[k]].pose, aperture.layout.poses[k]);
        for (size_t k = 0; k < 3; ++k) {
            const auto& edge = graph.edges[(size_t)aperture.edges[k]];
            chains = chains && edge.a == aperture.chain[k] && edge.b == aperture.chain[k + 1] && edge.aperture == i;
        }
    }
    check(chains, "Each opening's chain of nodes holds its four poses and three edges");

    const auto again = buildMotionPoseGraph(scene, scene.listenerPos);
    bool same = again.nodeCount == graph.nodeCount && again.edgeCount == graph.edgeCount;
    for (int n = 0; same && n < graph.nodeCount; ++n)
        same = sameBits(again.nodes[(size_t)n].pose, graph.nodes[(size_t)n].pose) &&
            again.nodes[(size_t)n].kind == graph.nodes[(size_t)n].kind && again.nodes[(size_t)n].room == graph.nodes[(size_t)n].room;
    for (int e = 0; same && e < graph.edgeCount; ++e)
        same = again.edges[(size_t)e].a == graph.edges[(size_t)e].a && again.edges[(size_t)e].b == graph.edges[(size_t)e].b;
    check(same, "Building the graph twice gives the same graph");

    keyPoints(c.name, graph);
    bool monotonic = true;
    double jump = 0.;
    int switches = 0;
    double nearestJump = 0.;
    for (const auto& [from, to] : c.walks) {
        const auto result = walk(c.name, graph, from, to);
        monotonic = monotonic && result.monotonic;
        jump = std::max(jump, result.maxJump);
        switches += result.switches;
        nearestJump = std::max(nearestJump, walk(c.name, graph, from, to, false, locateNearest).maxJump);
    }
    std::printf("pose-graph-continuity,%s,walks=%zu,switches=%d,max_weight_jump=%.3g,nearest_rule_max_weight_jump=%.3g\n",
                c.name, c.walks.size(), switches, jump, nearestJump);
    check(monotonic, "Along a walk through the openings t moves one way on each opening");
    check(switches >= c.minSwitches && jump <= 1.e-9,
          "Walking through the openings the node weights stay continuous where the edge changes");
    double sweepJump = 0., sweepNearest = 0.;
    for (const auto& [from, to] : c.sweeps) {
        sweepJump = std::max(sweepJump, walk(std::string(c.name) + " sweep", graph, from, to, true).maxJump);
        sweepNearest = std::max(sweepNearest, walk(c.name, graph, from, to, true, locateNearest).maxJump);
    }
    if (!c.sweeps.empty())
        std::printf("pose-graph-sweep,%s,max_weight_jump=%.3g,nearest_rule_max_weight_jump=%.3g\n", c.name, sweepJump,
                    sweepNearest);

    auto reduced = graph;
    reduced.keepRoomPoses();
    int roomNodes = 0;
    for (int n = 0; n < graph.nodeCount; ++n) roomNodes += graph.nodes[(size_t)n].kind == MotionPoseKind::Room;
    int exterior = 0;
    for (int i = 0; i < graph.apertureCount; ++i) exterior += graph.apertures[(size_t)i].farRoom < 0;
    const auto two = reduced.locate(scene.listenerPos);
    std::printf("pose-graph-two-pose,%s,nodes=%d,edges=%d,listener a=%d b=%d t=%.4f\n", c.name, reduced.nodeCount,
                reduced.edgeCount, two.a, two.b, two.t);
    check(reduced.nodeCount == roomNodes + exterior && reduced.edgeCount == graph.apertureCount,
          "The two-pose profile keeps the room nodes and one pose outside each exterior opening");
}

void refused(const std::string& name, const Scene& scene, Vec3 listener, MotionGraphReason expected) {
    const auto graph = buildMotionPoseGraph(scene, listener);
    std::printf("pose-graph-refused,%s,apertures=%d,reason=%s,expected=%s,nodes=%d,single_opening_reason=%s\n", name.c_str(),
                graph.apertureTotal, reasonOf(graph), motionGraphReasonCode(expected), graph.nodeCount,
                graph.singleOpeningReason ? graph.singleOpeningReason : "-");
    check(!graph.ok() && graph.reason == expected && graph.nodeCount == 0 && graph.edgeCount == 0,
          "An unsupported topology gives its reason and no graph");
}

void poseGraph(const Scene& room) {
    const auto start = Clock::now();
    // 1. One opening: the graph is the layout of findMotionAnchors.
    const auto library = parsed(verbp::studioDoorStatesRoom().text, "Studio door");
    graphIdentity("library Studio door", library, library.listenerPos);
    graphIdentity("library Studio door with two sources", room, room.listenerPos);
    if (std::ifstream("out/R070/T0/scenes/S1_Closed.txt")) {
        std::vector<Scene> refs;
        const auto s1 = loadT0States("S1", refs);
        graphIdentity("T0 S1", s1, s1.listenerPos);
    } else {
        std::printf("pose-graph-identity,T0 S1,skipped (out/R070/T0 absent)\n");
    }
    const auto house = parsed(verb::test::motionHouse, "House");
    graphIdentity("house fixture", house, house.listenerPos);
    graphIdentity("house fixture, listener outside", house, {3., 7., house.listenerPos.z});
    const auto street = loadStreet();
    graphIdentity("street D8", street.scene, street.scene.listenerPos);
    const auto reference = parsed(aperture::studio, "R0 one door");
    graphIdentity("R0 one door", reference, reference.listenerPos);
    graphIdentity("R0, listener in the far room", reference, {8.5, 3., reference.listenerPos.z});
    graphIdentity("C4 double leaf", parsed(doubleLeaf(), "C4"), reference.listenerPos);
    graphIdentity("C4b leaf and transom", parsed(leafAndTransom(), "C4b"), reference.listenerPos);
    for (const char* path : {"test/house.verbroom", "test/Studio door (Scene States_test).verbroom"}) {
        const auto text = presetSceneText(path);
        if (text.empty()) {
            std::printf("pose-graph-identity,%s,skipped (preset absent)\n", path);
            continue;
        }
        const auto preset = parsed(text, path);
        graphIdentity(path, preset, preset.listenerPos);
    }
    const std::array<std::pair<const char*, std::string>, 2> study{{
        {"F1_C2b_chain3_sequence.txt", chainSequence()}, {"F1_C3_house_two_exits.txt", houseTwoExits()}}};
    for (const auto& [file, text] : study) {
        std::ifstream f1(std::string("out/R080/F1/scenes/") + file);
        if (!f1) continue;
        const bool same = serializeScene(parseScene(f1, file), 17) == serializeScene(parsed(text, file), 17);
        std::printf("pose-graph-fixture,%s,same_as_F1=%d\n", file, same);
        check(same, "Test fixture matches the R080-F1 scene");
    }

    // 2. Several openings.
    const double z = 1.4;
    graphCase({"C1 two halls and a corridor", aperture::corridor, 7, 6, 2, 3,
               {{Vec3{5.8, 4., z}, Vec3{28., 4., z}}, {Vec3{1., 3.5, z}, Vec3{20., 4.5, z}}},
               {{Vec3{8.15, 2.9, z}, Vec3{10.35, 5.1, z}}}});
    graphCase({"C2a chain of rooms", chain(), 7, 6, 2, 3,
               {{Vec3{1., 3., z}, Vec3{17.5, 3., z}}, {Vec3{1., 2.8, z}, Vec3{17.5, 3.3, z}}},
               {{Vec3{5.3, .2, z}, Vec3{9.7, 5.8, z}}}});
    graphCase({"C2b chain, three keys", chainSequence(), 7, 6, 2, 3,
               {{Vec3{1., 3., z}, Vec3{17.5, 3., z}}}, {}});
    graphCase({"C3 house with two exits", houseTwoExits(), 7, 6, 2, 1,
               {{Vec3{3., 12., 1.5}, Vec3{3., -6., 1.5}}, {Vec3{2.6, 10., 1.5}, Vec3{3.4, -4., 1.5}}},
               {{Vec3{.1, 3., 1.5}, Vec3{5.9, 3., 1.5}}, {Vec3{-3., 3., 1.5}, Vec3{9., 3., 1.5}},
                {Vec3{-6., -6., 1.5}, Vec3{12., 12., 1.5}}, {Vec3{.1, .5, 1.5}, Vec3{.1, 5.5, 1.5}},
                {Vec3{-3., 9., 1.5}, Vec3{-3., -3., 1.5}}}});
    graphCase({"C5 door and window in one partition", doorAndWindow(), 6, 6, 2, 2,
               {{Vec3{1., 3., z}, Vec3{11., 3., z}}, {Vec3{1., 1.3, z}, Vec3{11., 1.3, z}}},
               {{Vec3{4.9, .2, z}, Vec3{4.9, 5.8, z}}, {Vec3{4.6, .2, z}, Vec3{4.6, 5.8, z}},
                {Vec3{6.5, 1.3, z}, Vec3{.5, 2.6, z}}}, 0});
    graphCase({"C5b door and street window", doorAndStreetWindow(), 7, 6, 2, 2,
               {{Vec3{-4., 3., z}, Vec3{11., 3., z}}},
               {{Vec3{.2, .2, z}, Vec3{4.8, 5.8, z}}, {Vec3{4.85, .2, z}, Vec3{4.85, 5.8, z}}}});

    // 3. Honest refusals.
    refused("four exits of one house", parsed(houseFourExits(), "4 exits"), house.listenerPos, MotionGraphReason::GraphLimit);
    const auto ring = parsed(threeRoomRing, "ring");
    sameAsF2("three rooms in a ring", ring, ring.listenerPos);
    refused("three rooms in a ring", ring, ring.listenerPos, MotionGraphReason::Cycle);
    refused("three openings in a tree (ten nodes)", parsed(threeOpeningTree(), "tree"), ring.listenerPos,
            MotionGraphReason::GraphLimit);
    const auto corridor = parsed(aperture::corridor, "C1");
    sameAsF2("C1, listener outside the plan", corridor, {-3., 4., 1.4});
    refused("C1, listener outside the plan", corridor, {-3., 4., 1.4}, MotionGraphReason::RoomOutsidePlan);
    sameAsF2("R0, listener outside the plan", reference, {-3., 3., 1.4});
    refused("R0, listener outside the plan", reference, {-3., 3., 1.4}, MotionGraphReason::RoomOutsidePlan);

    // 4. The negatives of the earlier tests. The engine keeps the one-photo fallback for them (it does
    // not use the graph); the graph's answer is recorded.
    auto side = parsed(std::string(verb::test::motionHouse) + "#@verbroom-editor-v2 stateSet 1 1 group \"Side\" open\n",
                       "House with two independent holes");
    sameAsF2("house Side", side, side.listenerPos);
    const auto sideGraph = buildMotionPoseGraph(side, side.listenerPos);
    describeGraph("house Side", sideGraph);
    if (sideGraph.ok()) keyPoints("house Side", sideGraph, false);
    auto streetDoor = street.scene;
    streetDoor.walls[0].editor.group = "Studio_Door";
    sameAsF2("street walls[0] in the door group", streetDoor, streetDoor.listenerPos);
    refused("street walls[0] in the door group", streetDoor, streetDoor.listenerPos, MotionGraphReason::NotSupported);
    std::printf("pose-graph,seconds=%.1f\n", std::chrono::duration<double>(Clock::now() - start).count());
}
