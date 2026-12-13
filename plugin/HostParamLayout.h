#pragma once

namespace verbp {

// Canonical host parameter layout (0.7 / R070-C3a):
//   0..282   APVTS parameters (legacy IDs and indices untouched)
//   283..298 Mod Out 1..16 (mo1..mo16, added via addParameter after APVTS)
//   299..302 Scene State 1..4 (st1..st4, added via addParameter after Mod Out)
//   303      VST3 wrapper Bypass parameter (appended last by JUCE VST3 wrapper)
inline constexpr int kApvtsParamCount = 283;
inline constexpr int kModOutParamCount = 16;
inline constexpr int kSceneStateParamCount = 4;

inline constexpr int kModOutParamFirstIndex = kApvtsParamCount;                                         // 283
inline constexpr int kModOutParamLastIndex = kModOutParamFirstIndex + kModOutParamCount - 1;            // 298
inline constexpr int kSceneStateParamFirstIndex = kModOutParamFirstIndex + kModOutParamCount;           // 299
inline constexpr int kSceneStateParamLastIndex = kSceneStateParamFirstIndex + kSceneStateParamCount - 1; // 302

inline constexpr int kProcessorParamCount = kApvtsParamCount + kModOutParamCount + kSceneStateParamCount; // 303
inline constexpr int kVst3BypassParamIndex = kProcessorParamCount;                                        // 303
inline constexpr int kVst3HostParamCount = kProcessorParamCount + 1;                                      // 304

// Notable legacy APVTS parameter indices checked by compatibility suites.
inline constexpr int kParamIndexMakeup = 249;
inline constexpr int kParamIndexFirstPath = 250;
inline constexpr int kParamIndexLastPath = 282;

}  // namespace verbp
