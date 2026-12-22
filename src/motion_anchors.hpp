#pragma once

#include "scene.hpp"

#include <optional>

namespace verb {

struct MotionAnchorLayout {
    static constexpr int count = 4;
    int poseCount = count;
    bool exterior = false;
    bool zonedRoof = false;
    std::array<Vec3, count> poses{};
    Vec3 opening{}, normal{}, tangent{};
    std::array<double, count> depths{};
    double crossing = 0.;
    double width = 0., bottom = 0., top = 0.;
    struct WallPlane { Vec3 point, inward; };
    std::array<WallPlane, 16> perimeter{};
    size_t perimeterCount = 0;
    double roomDepth = 0., roomHalfWidth = 0., ceiling = 0.;

    double depth(Vec3 p) const noexcept { return dot(p - opening, normal); }

    void keepRoomPoses() noexcept {
        poses[1] = exterior ? poses[2] : poses.back();
        poseCount = 2;
    }

    struct Sample { float position = 0.f, shadow = 0.f; };

    Sample sample(Vec3 listener) const noexcept {
        const double actual = depth(listener);
        if (exterior) {
            double outside = std::max(-listener.z, listener.z - ceiling);
            for (size_t i = 0; i < perimeterCount; ++i)
                outside = std::max(outside, -dot(listener - perimeter[i].point, perimeter[i].inward));
            const double side = std::max(0., std::abs(dot(listener - opening, tangent)) - .5 * width);
            const double distance = std::hypot(std::max(actual, outside), side);
            const double t = std::clamp(outside / crossing, 0., 1.);
            const float blend = (float)(t * t * (3. - 2. * t));
            if (poseCount == 2) return {blend, 0.f};
            if (outside <= 0.) {
                const double inward = (actual - depths[0]) / (depths[1] - depths[0]);
                return {(float)std::clamp(std::max(inward, 1. + outside / crossing), 0., 1.), 0.f};
            }
            const double far = (distance - depths[2]) / (depths[3] - depths[2]);
            return {1.f + blend * (1.f + (float)std::clamp(far, 0., 1.)), 0.f};
        }
        const double side = std::max(0., std::abs(dot(listener - opening, tangent)) - .5 * width);
        const double vertical = std::max({0., bottom - listener.z, listener.z - top});
        const double edge = std::clamp(std::hypot(side, vertical) / (.65 * width), 0., 1.);
        const double obscured = edge * edge * (3. - 2. * edge);
        // Near a solid part of the partition the deeper room response is a
        // closer match. Keep the small residual loss specific to far-side sources.
        const double room = actual < 0. ? depths.front() : depths.back();
        const double d = actual + obscured * (room - actual);
        const float shadow = (float)(.20 * obscured * std::max(0., 1. - std::abs(actual) / (3. * width)));
        if (poseCount == 2) {
            const double t = std::clamp(.5 + .5 * d / crossing, 0., 1.);
            return {(float)(t * t * (3. - 2. * t)), shadow};
        }
        if (d < -crossing) {
            const double t = (d - depths[0]) / (depths[1] - depths[0]);
            return {(float)std::clamp(t, 0., 1.), shadow};
        }
        if (d > crossing) {
            const double t = (d - depths[2]) / (depths[3] - depths[2]);
            return {2.f + (float)std::clamp(t, 0., 1.), shadow};
        }
        const double t = .5 + .5 * d / crossing;
        return {1.f + (float)(t * t * (3. - 2. * t)), shadow};
    }
};

// Require a real perimeter. CeilingPlan also returns faces closed by virtual
// edges, which must not be treated as acoustically closed exterior walls.
inline bool closedMotionPerimeter(const Scene& scene, const Zone& face) {
    const auto onWall = [](Vec3 p, const Wall& wall) {
        const Vec3 a{wall.ax, wall.ay, 0.}, b{wall.bx, wall.by, 0.};
        const Vec3 ab = b - a;
        const double u = std::clamp(dot(p - a, ab) / std::max(1.e-12, dot(ab, ab)), 0., 1.);
        return norm(p - (a + ab * u)) <= .002;
    };
    for (size_t i = 0; i < face.poly.size(); ++i) {
        const auto a = face.poly[i];
        const auto b = face.poly[(i + 1) % face.poly.size()];
        const Vec3 p{a.first, a.second, 0.}, q{b.first, b.second, 0.};
        const auto supports = [&](const Wall& wall) {
            return wall.z0 <= .002 && wall.z1 >= scene.height - .002
                && scene.mats[(size_t)wall.mat].tau[3] < .98 && onWall(p, wall) && onWall(q, wall);
        };
        if (!std::any_of(scene.walls.begin(), scene.walls.end(), supports)) return false;
    }
    return true;
}

inline bool placeExteriorMotionAnchors(const Scene& scene, const Zone& face,
                                       const CeilingPlan::Bounds& b, Vec3 listener,
                                       MotionAnchorLayout& layout) {
    const auto inside = [&](Vec3 p) { return pointInZone(face, p.x, p.y); };
    const double nearDepth = std::clamp(.18 * layout.width, .15, .36);
    if (inside(layout.opening + layout.normal * nearDepth)) layout.normal = layout.normal * -1.;
    layout.poses[1] = layout.opening - layout.normal * nearDepth;
    layout.poses[2] = layout.opening + layout.normal * std::max(.5, .5 * layout.width);
    layout.poses[3] = layout.opening + layout.normal * std::max(3., 3. * layout.width);
    if (!inside(layout.poses[1]) || inside(layout.poses[2])) return false;
    const Vec3 centre{(b.x0 + b.x1) * .5, (b.y0 + b.y1) * .5, layout.opening.z};
    if (face.poly.size() > layout.perimeter.size()) return false;
    for (size_t i = 0; i < face.poly.size(); ++i) {
        const auto& p = face.poly[i];
        const auto& q = face.poly[(i + 1) % face.poly.size()];
        const Vec3 point{p.first, p.second, 0.};
        Vec3 inward = unit(Vec3{p.second - q.second, q.first - p.first, 0.});
        if (dot(centre - point, inward) < 0.) inward = inward * -1.;
        for (const auto& vertex : face.poly)
            if (dot(Vec3{vertex.first, vertex.second, 0.} - point, inward) < -.002) return false;
        if (layout.depth(point) > .002) return false;
        layout.roomDepth = std::max(layout.roomDepth, -layout.depth(point));
        layout.roomHalfWidth = std::max(layout.roomHalfWidth, std::abs(dot(point - layout.opening, layout.tangent)));
        layout.perimeter[layout.perimeterCount++] = {point, inward};
    }
    layout.poses[0] = inside(listener) && layout.depth(listener) < -nearDepth - .20 ? listener : centre;
    if (!inside(layout.poses[0]) || layout.depth(layout.poses[0]) > -nearDepth - .20) return false;
    layout.exterior = true;
    layout.ceiling = scene.height;
    layout.crossing = std::clamp(.12 * layout.width, .10, .30);
    for (size_t k = 0; k < layout.poses.size(); ++k) layout.depths[k] = layout.depth(layout.poses[k]);
    return true;
}

// The plan splits the contour at wall endpoints. For each resulting edge,
// contiguous vertical pieces (for example a door leaf and its transom) can
// form a full-height boundary together. Virtual plan edges cannot cover it.
inline bool closedMotionZonedPerimeter(const Scene& scene, const Zone& face) {
    constexpr double tolerance = .002;
    std::vector<std::pair<double, double>> heights;
    for (size_t i = 0; i < face.poly.size(); ++i) {
        const auto [px, py] = face.poly[i];
        const auto [qx, qy] = face.poly[(i + 1) % face.poly.size()];
        heights.clear();
        for (const auto& wall : scene.walls) {
            if (scene.mats[(size_t)wall.mat].tau[3] >= .98) continue;
            const Vec3 start{wall.ax, wall.ay, 0.}, end{wall.bx, wall.by, 0.};
            const Vec3 edge = end - start;
            const double lengthSquared = dot(edge, edge);
            if (lengthSquared < 1.e-12) continue;
            const auto covers = [&](Vec3 p) {
                const double u = std::clamp(dot(p - start, edge) / lengthSquared, 0., 1.);
                return norm(p - (start + edge * u)) <= tolerance;
            };
            if (covers({px, py, 0.}) && covers({qx, qy, 0.})) heights.emplace_back(wall.z0, wall.z1);
        }
        std::sort(heights.begin(), heights.end());
        double covered = 0.;
        for (const auto& [bottom, top] : heights) {
            if (bottom > covered + tolerance) break;
            covered = std::max(covered, top);
        }
        if (covered < scene.height - tolerance) return false;
    }
    return true;
}

// The roof must cover precisely this convex face. Allow different vertex
// counts along straight edges, but require every roof edge to lie on the
// perimeter and every corner of the face to be covered.
inline bool motionRoofMatches(const Zone& roof, const Zone& face, const MotionAnchorLayout& layout) {
    constexpr double tolerance = .002;
    for (size_t i = 0; i < roof.poly.size(); ++i) {
        const auto [px, py] = roof.poly[i];
        const auto [qx, qy] = roof.poly[(i + 1) % roof.poly.size()];
        bool onBoundary = false;
        for (size_t w = 0; w < layout.perimeterCount; ++w) {
            const auto& wall = layout.perimeter[w];
            const double p = dot(Vec3{px, py, 0.} - wall.point, wall.inward);
            const double q = dot(Vec3{qx, qy, 0.} - wall.point, wall.inward);
            if (p < -tolerance || q < -tolerance) return false;
            onBoundary |= std::abs(p) <= tolerance && std::abs(q) <= tolerance;
        }
        if (!onBoundary) return false;
    }
    for (const auto& p : face.poly) {
        bool covered = false;
        for (size_t i = 0; i < roof.poly.size(); ++i) {
            const auto [ax, ay] = roof.poly[i];
            const auto [bx, by] = roof.poly[(i + 1) % roof.poly.size()];
            const Vec3 edge{bx - ax, by - ay, 0.}, delta{p.first - ax, p.second - ay, 0.};
            const double u = std::clamp(dot(delta, edge) / std::max(1.e-12, dot(edge, edge)), 0., 1.);
            covered |= norm(delta - edge * u) <= tolerance;
        }
        if (!covered) return false;
    }
    return true;
}

// R080-F2: the controlled openings of a scene, in the base plan including the door leaf. A wall
// switches when its base material is solid (tau[3] < .98) and every band opens (tau >= .98) in some
// key of the first axis. Switching segments that touch form one opening: collinear pieces whose
// spans along the line touch or overlap while their heights touch or overlap (a double-leaf door, a
// leaf with its transom). Separate openings, even in the same partition, stay separate apertures.
// R080-F4: shared by findMotionAnchors and buildMotionPoseGraph.
struct MotionApertureScan {
    bool zoned = false;     // no global ceiling and one material ceiling zone: a roof
    bool roofSolid = false; // that roof stays solid in every key
    std::vector<std::vector<size_t>> apertures; // wall indices; by first segment, segments by index
};

inline MotionApertureScan scanMotionApertures(const Scene& scene) {
    MotionApertureScan scan;
    const auto& axis = scene.stateAxes.front();
    std::vector<bool> opens(scene.walls.size());
    scan.zoned = scene.ceilMat < 0 && scene.ceilZones.size() == 1 && scene.ceilZones.front().mat >= 0;
    bool roofSolid = scan.zoned && scene.mats[(size_t)scene.ceilZones.front().mat].tau[3] < .98;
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
    scan.roofSolid = roofSolid;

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
    std::vector<size_t> aperture(segments.size(), segments.size());
    for (size_t i = 0; i < segments.size(); ++i) {
        size_t& index = aperture[root(i)];
        if (index == segments.size()) {
            index = scan.apertures.size();
            scan.apertures.emplace_back();
        }
        scan.apertures[index].push_back(segments[i]);
    }
    return scan;
}

// Plan span and heights of one aperture. One segment is used as drawn. Several give the span along
// the first one and the union of heights.
struct MotionApertureSpan {
    double ax = 0., ay = 0., bx = 0., by = 0., z0 = 0., z1 = 0.;
};

inline MotionApertureSpan motionApertureSpan(const Scene& scene, const std::vector<size_t>& members) {
    const auto& first = scene.walls[members.front()];
    MotionApertureSpan span{first.ax, first.ay, first.bx, first.by, first.z0, first.z1};
    if (members.size() > 1) {
        const Vec3 a{span.ax, span.ay, 0.}, along = unit(Vec3{span.bx - span.ax, span.by - span.ay, 0.});
        double from = 1.e30, to = -1.e30;
        for (size_t m : members) {
            const auto& piece = scene.walls[m];
            for (const Vec3 end : {Vec3{piece.ax, piece.ay, 0.}, Vec3{piece.bx, piece.by, 0.}}) {
                from = std::min(from, dot(end - a, along));
                to = std::max(to, dot(end - a, along));
            }
            span.z0 = std::min(span.z0, piece.z0);
            span.z1 = std::max(span.z1, piece.z1);
        }
        const Vec3 start = a + along * from, end = a + along * to;
        span.ax = start.x;
        span.ay = start.y;
        span.bx = end.x;
        span.by = end.y;
    }
    return span;
}

// The opening of an aperture: its centre at the listener height within the span, plan normal and
// tangent, width and heights. The normal keeps the sign of the drawn segment.
inline MotionAnchorLayout motionApertureFrame(const Scene& scene, const MotionApertureSpan& span, Vec3 listener) {
    const double bottom = std::max(0., span.z0), top = std::min(scene.height, span.z1);
    const double dx = span.bx - span.ax, dy = span.by - span.ay;
    const double width = std::hypot(dx, dy);
    MotionAnchorLayout layout;
    layout.opening = {(span.ax + span.bx) * .5, (span.ay + span.by) * .5,
                      std::clamp(listener.z, bottom + .10, top - .10)};
    layout.normal = {-dy / width, dx / width, 0.};
    layout.tangent = {dx / width, dy / width, 0.};
    layout.width = width;
    layout.bottom = bottom;
    layout.top = top;
    return layout;
}

// Use the base plan including the door leaf, independently of the audible key.
inline std::optional<MotionAnchorLayout> findMotionAnchors(const Scene& scene, Vec3 listener,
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
    const auto scan = scanMotionApertures(scene);
    const bool zoned = scan.zoned;
    const bool roofSolid = scan.roofSolid;

    std::optional<MotionAnchorLayout> result;
    const char* zonedReason = roofSolid ? "motion-door-unsealed-room" : "motion-door-missing-room-roof";
    int switching = 0;
    for (const auto& members : scan.apertures) {
        MotionAnchorLayout layout = motionApertureFrame(scene, motionApertureSpan(scene, members), listener);
        const double width = layout.width;
        ++switching;
        if (!supported && !(roofSolid && validHeight)) continue;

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

// R080-F4: listener pose graph for Motion with several openings (B-lite step 1: geometry only; the
// worker, bank and audio controller do not use it yet).
//
// A node is a listener pose: a room pose (the listener in its own room, the plan centre elsewhere),
// a pose at a threshold, or a pose outside. An edge is a pair of nodes the tail is mixed between, with
// the aperture that created it. Every aperture keeps the four poses of the one-opening layout as a
// chain of nodes: near room, near threshold, far threshold (0.5w outside for an exterior opening),
// far room (3w outside). Room nodes are shared by the chains of a room; outside nodes belong to their
// opening. The listener always mixes two nodes of one edge, with the t of MotionAnchorLayout::sample.
//
// B-lite limits: at most kMaxMotionApertures openings and kMaxMotionPoses nodes; the rooms form a tree
// when parallel openings between the same two spaces (rooms, or a room and the outside) count once;
// several openings under the global ceiling only. One opening gives exactly the findMotionAnchors
// layout. Nodes and edges live in fixed arrays so a later release can add nodes.
inline constexpr int kMaxMotionApertures = 3;
inline constexpr int kMaxMotionPoses = 8;
inline constexpr int kMaxMotionPoseEdges = kMaxMotionApertures * (MotionAnchorLayout::count - 1);
inline constexpr int kMaxMotionRooms = kMaxMotionApertures + 1;

enum class MotionPoseKind : unsigned char { Room, Threshold, Outside };

// Why a scene has no pose graph. None without nodes: the scene has no switching opening.
enum class MotionGraphReason : unsigned char { None, GraphLimit, Cycle, RoomOutsidePlan, NotSupported };

inline const char* motionGraphReasonCode(MotionGraphReason reason) noexcept {
    switch (reason) {
    case MotionGraphReason::GraphLimit: return "motion-door-topology-graph-limit";
    case MotionGraphReason::Cycle: return "motion-door-topology-graph-cycle";
    case MotionGraphReason::RoomOutsidePlan: return "motion-door-topology-graph-room-outside-plan";
    case MotionGraphReason::NotSupported: return "motion-door-topology-graph-not-supported";
    case MotionGraphReason::None: break;
    }
    return nullptr;
}

struct MotionPoseNode {
    Vec3 pose{};
    MotionPoseKind kind = MotionPoseKind::Room;
    int room = -1;     // graph room the pose lies in; -1 outside
    int aperture = -1; // the aperture of a threshold or outside node; -1 for a room
};

struct MotionPoseEdge {
    int a = -1, b = -1; // nodes; a is on the side of the root room
    int aperture = -1;
};

struct MotionGraphAperture {
    MotionAnchorLayout layout;    // sample() of this opening; layout.poses[k] == nodes[chain[k]].pose
    std::array<int, MotionAnchorLayout::count> chain{{-1, -1, -1, -1}};    // node of each pose
    std::array<int, MotionAnchorLayout::count - 1> edges{{-1, -1, -1}};    // edge chain[k] - chain[k + 1]
    int nearRoom = -1, farRoom = -1; // graph rooms; the near one is on the side of the root, -1 outside
    MotionApertureSpan span{};
};

// Where the listener is: mix (1 - t) of node a with t of node b, as MotionAnchorLayout::sample gives
// along the chain of one aperture (position = lower pose + t).
struct MotionPoseLocation {
    int a = -1, b = -1;
    float t = 0.f;
    float shadow = 0.f;
    float position = 0.f;
    int edge = -1, aperture = -1;
    int room = -1; // graph room of the listener, -1 outside every room
};

struct MotionPoseGraph {
    MotionGraphReason reason = MotionGraphReason::None;
    const char* singleOpeningReason = nullptr; // findMotionAnchors' code when one opening is rejected
    int apertureTotal = 0;                     // switching openings of the scene, also beyond the limit
    int nodeCount = 0, edgeCount = 0, apertureCount = 0, roomCount = 0;
    int root = -1; // room node of the root room: the listener's, else the room of the first exterior opening
    std::array<MotionPoseNode, kMaxMotionPoses> nodes{};
    std::array<MotionPoseEdge, kMaxMotionPoseEdges> edges{};
    std::array<MotionGraphAperture, kMaxMotionApertures> apertures{}; // in scene order (scanMotionApertures)
    std::array<Zone, kMaxMotionRooms> rooms{};  // CeilingPlan faces, graph room order
    std::array<int, kMaxMotionRooms> roomFace{}; // index of each room in CeilingPlan::polygons

    bool ok() const noexcept { return nodeCount > 0; }

    int roomAt(Vec3 p) const noexcept {
        for (int r = 0; r < roomCount; ++r)
            if (pointInZone(rooms[(size_t)r], p.x, p.y)) return r;
        return -1;
    }

    // Plan distance from p to the opening of aperture i.
    double openingDistance(int i, Vec3 p) const noexcept {
        const auto& layout = apertures[(size_t)i].layout;
        const double side = std::max(0., std::abs(dot(p - layout.opening, layout.tangent)) - .5 * layout.width);
        return std::hypot(layout.depth(p), side);
    }

    // The listener on the chain of aperture i: the pair of neighbouring poses and t, as the audio
    // controller pairs the anchors of one opening.
    MotionPoseLocation along(int i, Vec3 listener) const noexcept {
        const auto& aperture = apertures[(size_t)i];
        const auto sample = aperture.layout.sample(listener);
        const int lower = std::min((int)sample.position, aperture.layout.poseCount - 2);
        MotionPoseLocation at;
        at.a = aperture.chain[(size_t)lower];
        at.b = aperture.chain[(size_t)lower + 1];
        at.t = sample.position - (float)lower;
        at.shadow = sample.shadow;
        at.position = sample.position;
        at.edge = aperture.edges[(size_t)lower];
        at.aperture = i;
        return at;
    }

    // Position -> room -> the opening of that room the listener is furthest into (the least weight on
    // the room node; equal weights: the nearest opening, then the lower index) -> edge and t. Outside
    // every room: the nearest exterior opening (any opening if there is none). Deterministic: every
    // choice runs in index order. One aperture: the same as its layout.sample().
    MotionPoseLocation locate(Vec3 listener) const noexcept {
        MotionPoseLocation best;
        if (!ok()) return best;
        const int room = roomAt(listener);
        bool exterior = false;
        for (int i = 0; i < apertureCount; ++i) exterior = exterior || apertures[(size_t)i].farRoom < 0;
        float bestWeight = 0.f;
        double bestDistance = 0.;
        for (int pass = 0; pass < 2 && best.aperture < 0; ++pass) {
            for (int i = 0; i < apertureCount; ++i) {
                const auto& aperture = apertures[(size_t)i];
                const bool candidate = pass == 1 || (room >= 0 ? aperture.nearRoom == room || aperture.farRoom == room
                                                               : !exterior || aperture.farRoom < 0);
                if (!candidate) continue;
                const auto at = along(i, listener);
                float weight = 0.f;
                if (room >= 0 && pass == 0) {
                    const auto& a = nodes[(size_t)at.a];
                    const auto& b = nodes[(size_t)at.b];
                    if (a.kind == MotionPoseKind::Room && a.room == room) weight += 1.f - at.t;
                    if (b.kind == MotionPoseKind::Room && b.room == room) weight += at.t;
                }
                const double distance = openingDistance(i, listener);
                if (best.aperture < 0 || weight < bestWeight || (weight == bestWeight && distance < bestDistance)) {
                    best = at;
                    bestWeight = weight;
                    bestDistance = distance;
                }
            }
        }
        best.room = room;
        return best;
    }

    // The two-pose profiles (AmbiX, Stereo 88.2/96 kHz): keep the room poses of each opening, as
    // MotionAnchorLayout::keepRoomPoses, so a chain becomes near room - far room (or 0.5w outside).
    // Kept nodes keep their order; one edge per aperture.
    void keepRoomPoses() noexcept {
        for (int i = 0; i < apertureCount; ++i)
            if (apertures[(size_t)i].layout.poseCount != MotionAnchorLayout::count) return;
        std::array<bool, kMaxMotionPoses> kept{};
        for (int i = 0; i < apertureCount; ++i) {
            auto& aperture = apertures[(size_t)i];
            const int far = aperture.chain[aperture.layout.exterior ? 2 : 3];
            aperture.layout.keepRoomPoses();
            aperture.chain = {{aperture.chain[0], far, -1, -1}};
            kept[(size_t)aperture.chain[0]] = kept[(size_t)far] = true;
        }
        std::array<int, kMaxMotionPoses> index{};
        int count = 0;
        for (int n = 0; n < nodeCount; ++n) {
            index[(size_t)n] = kept[(size_t)n] ? count : -1;
            if (kept[(size_t)n]) nodes[(size_t)count++] = nodes[(size_t)n];
        }
        for (int n = count; n < nodeCount; ++n) nodes[(size_t)n] = {};
        nodeCount = count;
        root = index[(size_t)root];
        for (auto& edge : edges) edge = {};
        edgeCount = 0;
        for (int i = 0; i < apertureCount; ++i) {
            auto& aperture = apertures[(size_t)i];
            aperture.chain[0] = index[(size_t)aperture.chain[0]];
            aperture.chain[1] = index[(size_t)aperture.chain[1]];
            aperture.edges = {{edgeCount, -1, -1}};
            edges[(size_t)edgeCount++] = {aperture.chain[0], aperture.chain[1], i};
        }
    }
};

// Build the pose graph of the scene for the authored listener (the World's lengthProbe, as
// findMotionAnchors). Either a graph within the B-lite limits or a reason, never a partial graph.
inline MotionPoseGraph buildMotionPoseGraph(const Scene& scene, Vec3 listener) {
    MotionPoseGraph graph;
    if (scene.stateAxes.empty()) return graph;
    const auto scan = scanMotionApertures(scene);
    graph.apertureTotal = (int)scan.apertures.size();
    if (scan.apertures.empty()) return graph;
    const auto refuse = [&](MotionGraphReason reason) {
        MotionPoseGraph refused;
        refused.reason = reason;
        refused.apertureTotal = graph.apertureTotal;
        refused.singleOpeningReason = graph.singleOpeningReason;
        return refused;
    };
    if (graph.apertureTotal > kMaxMotionApertures) return refuse(MotionGraphReason::GraphLimit);
    const CeilingPlan plan(scene);
    // The plan face containing p: -1 none, -2 several.
    const auto faceAt = [&](Vec3 p) {
        int found = -1;
        for (size_t f = 0; f < plan.polygons.size(); ++f) {
            if (!pointInZone(plan.polygons[f], p.x, p.y)) continue;
            if (found >= 0) return -2;
            found = (int)f;
        }
        return found;
    };
    const auto roomOf = [&](int face) {
        if (face < 0) return -1;
        for (int r = 0; r < graph.roomCount; ++r)
            if (graph.roomFace[(size_t)r] == face) return r;
        if (graph.roomCount == kMaxMotionRooms) return -2;
        graph.rooms[(size_t)graph.roomCount] = plan.polygons[(size_t)face];
        graph.roomFace[(size_t)graph.roomCount] = face;
        return graph.roomCount++;
    };
    const auto addNode = [&](Vec3 pose, MotionPoseKind kind, int room, int aperture) {
        graph.nodes[(size_t)graph.nodeCount] = {pose, kind, room, aperture};
        return graph.nodeCount++;
    };
    const auto addEdges = [&](int i) {
        auto& aperture = graph.apertures[(size_t)i];
        for (int k = 0; k + 1 < aperture.layout.poseCount; ++k) {
            aperture.edges[(size_t)k] = graph.edgeCount;
            graph.edges[(size_t)graph.edgeCount++] = {aperture.chain[(size_t)k], aperture.chain[(size_t)k + 1], i};
        }
    };
    const int listenerFace = faceAt(listener);

    if (graph.apertureTotal == 1) {
        // One opening: the layout of findMotionAnchors, unchanged, as the chain of four nodes.
        const auto layout = findMotionAnchors(scene, listener, nullptr, &graph.singleOpeningReason);
        if (!layout) return refuse(listenerFace == -1 && plan.polygons.size() >= 2
            ? MotionGraphReason::RoomOutsidePlan : MotionGraphReason::NotSupported);
        auto& aperture = graph.apertures[0];
        aperture.layout = *layout;
        aperture.span = motionApertureSpan(scene, scan.apertures.front());
        aperture.nearRoom = std::max(-1, roomOf(faceAt(layout->poses[1])));
        aperture.farRoom = layout->exterior ? -1 : std::max(-1, roomOf(faceAt(layout->poses[2])));
        const auto outer = layout->exterior ? MotionPoseKind::Outside : MotionPoseKind::Threshold;
        aperture.chain[0] = addNode(layout->poses[0], MotionPoseKind::Room, aperture.nearRoom, -1);
        aperture.chain[1] = addNode(layout->poses[1], MotionPoseKind::Threshold, aperture.nearRoom, 0);
        aperture.chain[2] = addNode(layout->poses[2], outer, aperture.farRoom, 0);
        aperture.chain[3] = layout->exterior ? addNode(layout->poses[3], MotionPoseKind::Outside, -1, 0)
                                             : addNode(layout->poses[3], MotionPoseKind::Room, aperture.farRoom, -1);
        graph.apertureCount = 1;
        graph.root = aperture.chain[0];
        addEdges(0);
        return graph;
    }

    // Several openings: rooms are faces of the plan, under the global ceiling.
    const auto hasPlate = [](const Zone& zone) { return zone.z >= 0.; };
    const bool validHeight = listener.z > 0. && listener.z < scene.height &&
        !std::any_of(scene.floorZones.begin(), scene.floorZones.end(), hasPlate) &&
        !std::any_of(scene.ceilZones.begin(), scene.ceilZones.end(), hasPlate);
    if (!validHeight || scene.ceilMat < 0) return refuse(MotionGraphReason::NotSupported);
    const int count = graph.apertureTotal;
    struct Opening {
        MotionAnchorLayout layout;
        MotionApertureSpan span;
        double nearDepth = 0.;
        int minus = -1, plus = -1; // plan face behind and in front of the drawn normal
    };
    std::array<Opening, kMaxMotionApertures> openings{};
    for (int i = 0; i < count; ++i) {
        auto& opening = openings[(size_t)i];
        opening.span = motionApertureSpan(scene, scan.apertures[(size_t)i]);
        opening.layout = motionApertureFrame(scene, opening.span, listener);
        opening.nearDepth = std::clamp(.18 * opening.layout.width, .15, .36);
        opening.minus = faceAt(opening.layout.opening - opening.layout.normal * opening.nearDepth);
        opening.plus = faceAt(opening.layout.opening + opening.layout.normal * opening.nearDepth);
    }
    for (int i = 0; i < count; ++i)
        if (openings[(size_t)i].minus == -1 && openings[(size_t)i].plus == -1)
            return refuse(MotionGraphReason::RoomOutsidePlan);
    for (int i = 0; i < count; ++i) {
        const auto& opening = openings[(size_t)i];
        if (opening.minus == -2 || opening.plus == -2 || opening.minus == opening.plus)
            return refuse(MotionGraphReason::NotSupported);
    }

    // Rooms joined by two paths. The outside is one space here: openings between the same two spaces
    // are parallel (one wall with a door and a window, two exits of one room) and count once.
    std::vector<int> set(plan.polygons.size() + 1);
    for (size_t s = 0; s < set.size(); ++s) set[s] = (int)s;
    const auto find = [&](int s) {
        while (set[(size_t)s] != s) s = set[(size_t)s] = set[(size_t)set[(size_t)s]];
        return s;
    };
    std::array<std::pair<int, int>, kMaxMotionApertures> joined{};
    int pairs = 0, internal = 0;
    for (int i = 0; i < count; ++i) {
        int u = openings[(size_t)i].minus + 1, v = openings[(size_t)i].plus + 1;
        internal += u > 0 && v > 0;
        if (u > v) std::swap(u, v);
        if (std::find(joined.begin(), joined.begin() + pairs, std::pair<int, int>{u, v}) != joined.begin() + pairs)
            continue;
        joined[(size_t)pairs++] = {u, v};
        if (find(u) == find(v)) return refuse(MotionGraphReason::Cycle);
        set[(size_t)find(u)] = find(v);
    }
    std::vector<int> faces;
    for (int i = 0; i < count; ++i)
        for (int face : {openings[(size_t)i].minus, openings[(size_t)i].plus})
            if (face >= 0 && std::find(faces.begin(), faces.end(), face) == faces.end()) faces.push_back(face);
    if ((int)faces.size() + 2 * internal + 3 * (count - internal) > kMaxMotionPoses)
        return refuse(MotionGraphReason::GraphLimit);

    // The root room: the listener's; outside, the room of the first exterior opening.
    int rootFace = listenerFace;
    if (rootFace == -2) return refuse(MotionGraphReason::NotSupported);
    if (rootFace == -1) {
        for (int i = count - 1; i >= 0; --i)
            if (openings[(size_t)i].minus < 0 || openings[(size_t)i].plus < 0)
                rootFace = std::max(openings[(size_t)i].minus, openings[(size_t)i].plus);
        if (rootFace == -1) return refuse(MotionGraphReason::RoomOutsidePlan);
    }
    if (std::find(faces.begin(), faces.end(), rootFace) == faces.end()) return refuse(MotionGraphReason::NotSupported);

    // Breadth first from the root: each opening joins its near room (towards the root) to the far
    // room or the outside. Openings of a room in index order.
    roomOf(rootFace);
    std::array<int, kMaxMotionApertures> order{};
    std::array<bool, kMaxMotionApertures> placed{};
    int ordered = 0;
    for (int head = 0; head < graph.roomCount; ++head) {
        const int face = graph.roomFace[(size_t)head];
        for (int i = 0; i < count; ++i) {
            auto& opening = openings[(size_t)i];
            if (placed[(size_t)i] || (opening.minus != face && opening.plus != face)) continue;
            placed[(size_t)i] = true;
            order[(size_t)ordered++] = i;
            auto& aperture = graph.apertures[(size_t)i];
            aperture.nearRoom = head;
            aperture.farRoom = roomOf(opening.minus == face ? opening.plus : opening.minus);
            if (aperture.farRoom == -2) return refuse(MotionGraphReason::NotSupported);
            // The normal points from the near room to the far room or the outside.
            if (opening.plus == face) opening.layout.normal = opening.layout.normal * -1.;
        }
    }
    if (ordered < count) return refuse(MotionGraphReason::NotSupported); // rooms joined only outside

    // Thresholds as the one-opening layouts place them.
    for (int i = 0; i < count; ++i) {
        auto& opening = openings[(size_t)i];
        auto& layout = opening.layout;
        auto& aperture = graph.apertures[(size_t)i];
        const int nearFace = graph.roomFace[(size_t)aperture.nearRoom];
        const auto& face = plan.polygons[(size_t)nearFace];
        if (aperture.farRoom < 0) {
            if (scene.ceilingInfinite || !closedMotionZonedPerimeter(scene, face) ||
                !placeExteriorMotionAnchors(scene, face, plan.bounds[(size_t)nearFace], listener, layout) ||
                faceAt(layout.poses[2]) != -1 || faceAt(layout.poses[3]) != -1)
                return refuse(MotionGraphReason::NotSupported);
            continue;
        }
        const int farFace = graph.roomFace[(size_t)aperture.farRoom];
        const auto onSide = [&](int room, double sign) {
            for (const auto& p : plan.polygons[(size_t)room].poly)
                if (sign * layout.depth({p.first, p.second, listener.z}) < -.002) return false;
            return true;
        };
        if (!onSide(nearFace, -1.) || !onSide(farFace, 1.)) return refuse(MotionGraphReason::NotSupported);
        layout.crossing = std::clamp(.07 * layout.width, .05, .12);
        layout.poses[1] = layout.opening - layout.normal * opening.nearDepth;
        layout.poses[2] = layout.opening + layout.normal * opening.nearDepth;
    }

    // One pose per room, deep enough behind every threshold of the room: the listener in its own
    // room, the centre of the plan bounds elsewhere (or when the listener is too close to an opening).
    std::array<Vec3, kMaxMotionRooms> roomPose{};
    for (int r = 0; r < graph.roomCount; ++r) {
        const auto deep = [&](Vec3 p) {
            if (!pointInZone(graph.rooms[(size_t)r], p.x, p.y)) return false;
            for (int i = 0; i < count; ++i) {
                const auto& aperture = graph.apertures[(size_t)i];
                const double depth = openings[(size_t)i].layout.depth(p), margin = openings[(size_t)i].nearDepth + .20;
                if ((aperture.nearRoom == r && depth > -margin) || (aperture.farRoom == r && depth < margin)) return false;
            }
            return true;
        };
        const auto& b = plan.bounds[(size_t)graph.roomFace[(size_t)r]];
        roomPose[(size_t)r] = graph.roomFace[(size_t)r] == listenerFace && deep(listener)
            ? listener : Vec3{(b.x0 + b.x1) * .5, (b.y0 + b.y1) * .5, listener.z};
        if (!deep(roomPose[(size_t)r])) return refuse(MotionGraphReason::NotSupported);
    }

    // Nodes in tree order: the root room, then per opening its thresholds and its far room (a parallel
    // opening reuses the room) or the two outside poses.
    std::array<int, kMaxMotionRooms> roomNode{};
    roomNode.fill(-1);
    roomNode[0] = graph.root = addNode(roomPose[0], MotionPoseKind::Room, 0, -1);
    for (int k = 0; k < ordered; ++k) {
        const int i = order[(size_t)k];
        auto& aperture = graph.apertures[(size_t)i];
        auto& layout = openings[(size_t)i].layout;
        const bool exterior = aperture.farRoom < 0;
        layout.poses[0] = roomPose[(size_t)aperture.nearRoom];
        if (!exterior) layout.poses[3] = roomPose[(size_t)aperture.farRoom];
        for (size_t p = 0; p < layout.poses.size(); ++p) layout.depths[p] = layout.depth(layout.poses[p]);
        aperture.layout = layout;
        aperture.span = openings[(size_t)i].span;
        aperture.chain[0] = roomNode[(size_t)aperture.nearRoom];
        aperture.chain[1] = addNode(layout.poses[1], MotionPoseKind::Threshold, aperture.nearRoom, i);
        if (exterior) {
            aperture.chain[2] = addNode(layout.poses[2], MotionPoseKind::Outside, -1, i);
            aperture.chain[3] = addNode(layout.poses[3], MotionPoseKind::Outside, -1, i);
        } else {
            aperture.chain[2] = addNode(layout.poses[2], MotionPoseKind::Threshold, aperture.farRoom, i);
            int& far = roomNode[(size_t)aperture.farRoom];
            if (far < 0) far = addNode(layout.poses[3], MotionPoseKind::Room, aperture.farRoom, -1);
            aperture.chain[3] = far;
        }
        addEdges(i);
    }
    graph.apertureCount = count;
    return graph;
}

} // namespace verb
