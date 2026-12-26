#pragma once

#include "scene.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace verb {

// Ordered by the axis's key positions, as in evaluateStateAxis().
struct StateWeights {
    std::array<float, kMaxStateKeys> w{{1.f, 0.f, 0.f}};
    int selected = 0;
};

inline StateWeights selectStateWeights(const StateAxis& axis, double x, unsigned readyMask) noexcept {
    const auto pair = evaluateStateAxis(axis, x);
    int key = pair.weightB > pair.weightA ? pair.keyB : pair.keyA;
    if (!(readyMask & (1u << key))) {
        double distance = 2.;
        x = clampTo(x, 0., 1., 0.);
        for (int i = 0; i < (int)axis.keys.size(); ++i) {
            const double d = std::abs(axis.keys[(size_t)i].pos - x);
            if ((readyMask & (1u << i)) && d < distance) {
                key = i;
                distance = d;
            }
        }
        if (distance == 2.) key = 0;
    }
    StateWeights weights;
    weights.w.fill(0.f);
    weights.w[(size_t)key] = 1.f;
    weights.selected = key;
    return weights;
}

inline StateWeights mixStateWeights(const StateAxis& axis, double x, unsigned readyMask) noexcept {
    const auto pair = evaluateStateAxis(axis, x);
    const unsigned needed = (1u << pair.keyA) | (1u << pair.keyB);
    if (pair.weightB == 0. || pair.weightA == 0. || (readyMask & needed) != needed)
        return selectStateWeights(axis, x, readyMask);
    StateWeights weights;
    weights.w.fill(0.f);
    const float b = (float)pair.weightB;
    weights.w[(size_t)pair.keyA] = 1.f - b;
    weights.w[(size_t)pair.keyB] = b;
    weights.selected = b > .5f ? pair.keyB : pair.keyA;
    return weights;
}

inline std::array<float, 2> statePairGains(float b, float rho) noexcept {
    const float a = 1.f - b;
    if (a == 0.f || b == 0.f || rho == 1.f) return {{a, b}};
    const float norm = 1.f / std::sqrt(a * a + b * b + 2.f * rho * a * b);
    return {{a * norm, b * norm}};
}

enum class StateTailRender { Key, Mix, Collapsed, Transition };
enum class StateTailPhase { Preparing, Ready, Stale, Unavailable };

struct StateTailStatus {
    StateTailPhase phase = StateTailPhase::Unavailable;
    const char* reasonCode = "state-no-axis";
    double extraMemoryMB = 0.;
    int keyCount = 0;
    int selectedKey = 0;
    bool tailFixedInMotion = false;
    bool bakePaused = false;
    int motionAnchorCount = 0; // 1 for the ordinary Motion photo, >1 for spatial interpolation
    bool motionAnchorsLimited = false;
    double motionAnchorMemoryMB = 0.; // extra photos of the active generation
    // R081-F2: the pose-graph bank of the active Motion generation is planned and still being built; until it is
    // complete the generation plays node 0, as without the bank. 0 when no bank is being built (none planned, built,
    // limited or failed); else the nodes of the plan and those traced so far (node 0, the base set, counts as traced).
    // Display only: the phase does not depend on it, so the offline render, Freeze, the saved state and the IR export
    // behave as before.
    int motionGraphNodes = 0;
    int motionGraphNodesReady = 0;
    struct Key {
        int index = 0;
        double position = 0.;
        bool ready = false;
        double motionMemoryMB = 0.; // key at the base listener pose, excluding aliases
    };
    std::array<Key, kMaxStateKeys> keys{};
};

inline constexpr std::size_t kStateBankMemoryBudget = 256u * 1024u * 1024u;

} // namespace verb
