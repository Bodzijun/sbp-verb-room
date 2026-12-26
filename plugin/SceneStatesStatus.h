// WebView contract 1.6 values supplied by the runtime Scene States status provider.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace verbp {

enum class SceneStatesPhase { Preparing = 0, Ready = 1, Stale = 2, Unavailable = 3 };
enum class SceneStateKeyState { Empty = 0, Preparing = 1, Ready = 2, Stale = 3, Error = 4, Unavailable = 5 };

inline const char* sceneStatesPhaseName(SceneStatesPhase p) {
    switch (p) {
    case SceneStatesPhase::Preparing: return "preparing";
    case SceneStatesPhase::Ready: return "ready";
    case SceneStatesPhase::Stale: return "stale";
    case SceneStatesPhase::Unavailable: return "unavailable";
    }
    return "unavailable";
}

inline const char* sceneStateKeyStateName(SceneStateKeyState s) {
    switch (s) {
    case SceneStateKeyState::Empty: return "empty";
    case SceneStateKeyState::Preparing: return "preparing";
    case SceneStateKeyState::Ready: return "ready";
    case SceneStateKeyState::Stale: return "stale";
    case SceneStateKeyState::Error: return "error";
    case SceneStateKeyState::Unavailable: return "unavailable";
    }
    return "unavailable";
}

struct SceneStateKeyStatus {
    int index = 0;
    SceneStateKeyState state = SceneStateKeyState::Unavailable;
    std::string error;  // empty when no error
};

struct SceneStatesStatus {
    SceneStatesPhase phase = SceneStatesPhase::Ready;
    std::vector<SceneStateKeyStatus> keys;
    bool motionTailFixed = false;
    bool bakePaused = false;
    double extraMemoryMB = 0.0;
    std::string reasonCode;  // optional machine reason code, such as "state-memory-budget"
    std::optional<int> selectedKey;  // authored key index currently sounding, or nullopt when absent/not ready
    // R081-F2: while the Motion pose graph is still being built the engine is Ready with node 0 only; the bridge then
    // reports phase Preparing, reasonCode "motion-graph-building" and the progress (0 = no graph being built).
    int motionGraphNodes = 0;
    int motionGraphNodesReady = 0;
    std::array<float, 4> values{0.f, 0.f, 0.f, 0.f};     // raw host parameters st1..st4
    std::array<float, 4> effective{0.f, 0.f, 0.f, 0.f};  // modulated effective st1..st4
};

}  // namespace verbp
