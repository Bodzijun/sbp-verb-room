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

} // namespace verb
