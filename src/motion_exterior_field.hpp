#pragma once

#include "motion_anchors.hpp"
#include "motion_grid.hpp"

namespace verb {

// Source-conditioned late amplitude in the authored listener plane. The
// photos supply the impulse shapes; the field tracks their window energies.
struct MotionExteriorField {
    static constexpr size_t columns = 17, rows = 16, cells = columns * rows;
    std::array<double, columns> across{};
    std::array<double, rows> depth{};
    std::vector<MotionEnvelope> amplitudes;

    void place(const MotionAnchorLayout& layout) noexcept {
        const double side = std::max(layout.width, layout.roomHalfWidth / 1.5);
        // Sample the aperture and the side-wall projections more densely.
        constexpr std::array<double, columns> offsets{{-6., -4., -3., -2., -1.5, -1., -.5, -.25, 0.,
                                                        .25, .5, 1., 1.5, 2., 3., 4., 6.}};
        for (size_t i = 0; i < columns; ++i) across[i] = side * offsets[i];
        const double room = layout.roomDepth, opening = layout.width;
        depth = {{-room - 6. * opening, -room - opening, -room, -.75 * room, -.5 * room,
                  -.25 * room, -.05 * room, 0., .125 * opening, .25 * opening,
                  .5 * opening, opening, 1.5 * opening, 2.25 * opening, 3. * opening, 6. * opening}};
    }

    struct Sample {
        size_t cell = 0;
        float across = 0.f, depth = 0.f, falloff = 1.f;
    };

    Sample locate(const MotionAnchorLayout& layout, Vec3 listener) const noexcept {
        const double a = dot(listener - layout.opening, layout.tangent);
        const double d = layout.depth(listener);
        const auto bracket = [](const auto& coordinates, double position) {
            return (size_t)std::clamp(std::upper_bound(coordinates.begin(), coordinates.end(), position) - coordinates.begin(),
                                       std::ptrdiff_t{1}, (std::ptrdiff_t)coordinates.size() - 1) - 1;
        };
        const size_t i = bracket(across, a), j = bracket(depth, d);
        const auto fraction = [](const auto& axis, size_t index, double value) {
            return (float)std::clamp((value - axis[index]) / (axis[index + 1] - axis[index]), 0., 1.);
        };
        const double ad = a - std::clamp(a, across.front(), across.back());
        const double dd = d - std::clamp(d, depth.front(), depth.back());
        const double zd = std::max({0., -listener.z, listener.z - layout.ceiling});
        const float falloff = (float)(1. / (1. + std::sqrt(ad * ad + dd * dd + zd * zd) / (3. * layout.width)));
        return {j * columns + i, fraction(across, i, a), fraction(depth, j, d), falloff};
    }

    MotionEnvelope sample(size_t source, Sample at) const noexcept {
        const auto* cell = amplitudes.data() + source * cells + at.cell;
        const auto mix = [](float a, float b, float t) { return a + t * (b - a); };
        MotionEnvelope result{};
        for (int w = 0; w < kBakeWinCount; ++w)
            for (int b = 0; b < NB; ++b) {
                const float near = mix(cell[0][w][b], cell[1][w][b], at.across);
                const float far = mix(cell[columns][w][b], cell[columns + 1][w][b], at.across);
                result[w][b] = at.falloff * mix(near, far, at.depth);
            }
        return result;
    }
};

} // namespace verb
