#pragma once
#include <juce_audio_processors/juce_audio_processors.h>

#include <algorithm>
#include <atomic>
#include "AutomationRange.h"
#include "HostParamLayout.h"
#include "Modulation.h"
#include "MovementPath.h"
#include "PathShapes.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "SourceModel.h"
#include "layouts.hpp"
#include "rt_engine.hpp"
#include "scene.hpp"

namespace verbp {
class EditorSession;  // plugin/EditorSession.h: command model + undo history, owned by the processor
constexpr int kMaxReceivers = 16;
constexpr int kListener = kMaxSources;  // object index of the listener (sources are 0..kMaxSources-1)
static_assert(kListener == kOrientMaxObject, "MovementPath.h hard-codes the listener index");

// Parameter id of object `obj` (source 0..31, listener = kListener), component k: 0 x, 1 y, 2 z, 3 azimuth/yaw,
// 4 gain (sources only).
inline juce::String paramId(int obj, int k) {
    static const char* comp[5] = {"x", "y", "z", "az", "g"};
    return (obj == kListener ? juce::String("l") : "s" + juce::String(obj + 1)) + comp[k];
}
inline juce::String sourceSwitchId(int source, bool solo) { return "s" + juce::String(source + 1) + (solo ? "solo" : "mute"); }

struct OutputCfg {
    // The output layout is a setting of the listener, independent of how many channels the track happens to have
    // (a track gets extra channels just to carry side inputs). Default: stereo (ORTF). -1 = match the track's channels.
    int layout = (int)verb::Layout::StereoORTF;
    double radius = 0.1;  // distance of the virtual microphones from the listener centre, metres
    int micPattern = 0;   // verb::MicPattern: 0 = the layout's own (cardioid per channel), omni ... figure-8, human ears
    int ambisonicsNormalization = 0; // 0 SN3D, 1 N3D, 2 FuMa
    int ambisonicsLevelDb = 0;       // 0, -3, -6 dB
    bool dryFoldDown = true;        // saved states without this attribute use pass-through
    double deccaSpacingM = 2.0;      // [0.5, 4.0] Decca Tree L-R width, metres
    double deccaCenterForwardM = 1.5;  // [0.0, 3.0] Decca Tree C forward offset, metres
    double deccaCenterTrimDb = 0.0;  // [-18.0, 6.0] Decca Tree C trim, dB
    double abSpacingM = 1.0;         // [0.2, 3.0] Spaced AB L-R width, metres

    double arrayExtentM() const {
        const auto lay = (verb::Layout)std::clamp(layout, -1, (int)verb::kLastLayout);
        if (lay == verb::Layout::DeccaTree) return std::max(0.5 * deccaSpacingM, deccaCenterForwardM);
        if (lay == verb::Layout::SpacedAB) return 0.5 * abSpacingM;
        return radius;
    }
    verb::ReceiverArrayOptions receiverArrayOptions() const {
        return {layout == (int)verb::Layout::SpacedAB ? abSpacingM : deccaSpacingM, deccaCenterForwardM, deccaCenterTrimDb};
    }
    bool sameReceivers(const OutputCfg& other) const {
        return layout == other.layout && radius == other.radius && micPattern == other.micPattern
            && deccaSpacingM == other.deccaSpacingM && deccaCenterForwardM == other.deccaCenterForwardM
            && deccaCenterTrimDb == other.deccaCenterTrimDb && abSpacingM == other.abSpacingM;
    }
    bool operator==(const OutputCfg& other) const {
        return sameReceivers(other) && ambisonicsNormalization == other.ambisonicsNormalization
            && ambisonicsLevelDb == other.ambisonicsLevelDb && dryFoldDown == other.dryFoldDown;
    }
};

struct ExportIrOptions {
    enum class Mode { Points, PointsByStem, StemMix };
    Mode mode = Mode::Points;
    int stem = -1;  // -1 = all stems; 0..3 = Out 1..4 only
};

struct TailSettings {
    int rays = 48000;
    bool adaptive = true;
};

enum class EcoMode : int { Full = 0, Eco1 = 1, Eco2 = 2 };

inline const char* ecoModeName(EcoMode m) noexcept {
    switch (m) {
    case EcoMode::Eco1: return "eco1";
    case EcoMode::Eco2: return "eco2";
    case EcoMode::Full:
    default: return "full";
    }
}

inline bool parseEcoMode(const juce::var& value, EcoMode& mode) noexcept {
    if (!value.isString()) return false;
    const auto name = value.toString();
    if (name == "full") mode = EcoMode::Full;
    else if (name == "eco1") mode = EcoMode::Eco1;
    else if (name == "eco2") mode = EcoMode::Eco2;
    else return false;
    return true;
}

class ModOutParameter final : public juce::AudioProcessorParameterWithID {
public:
    explicit ModOutParameter(int slotOneBased)
        : juce::AudioProcessorParameterWithID(
              juce::ParameterID{"mo" + juce::String(slotOneBased), 1},
              "Mod Out " + juce::String(slotOneBased),
              juce::AudioProcessorParameterWithIDAttributes()
                  .withCategory(juce::AudioProcessorParameter::genericParameter)
                  .withAutomatable(true)) {}

    float getValue() const override { return value.load(std::memory_order_relaxed); }
    void setValue(float) override {} // modulation output only; ignore host write-backs / automation
    float getDefaultValue() const override { return (float)kModHostOutNeutral; }
    bool isAutomatable() const override { return true; }
    juce::String getText(float v, int) const override {
        return juce::String(std::clamp(v, 0.0f, 1.0f), 3);
    }
    float getValueForText(const juce::String& text) const override {
        return std::clamp(text.getFloatValue(), 0.0f, 1.0f);
    }

    void pushBlockValue(float targetVal) {
        const float clamped = std::clamp(targetVal, 0.0f, 1.0f);
        const float prev = lastSent.load(std::memory_order_relaxed);
        if (std::abs(clamped - prev) > kHostOutEpsilon) {
            value.store(clamped, std::memory_order_relaxed);
            lastSent.store(clamped, std::memory_order_relaxed);
            sendValueChangedMessageToListeners(clamped);
        }
    }

    void resetToNeutralIfChanged() {
        constexpr float kNeutral = (float)kModHostOutNeutral;
        const float cur = value.load(std::memory_order_relaxed);
        const float prev = lastSent.load(std::memory_order_relaxed);
        if (cur != kNeutral || prev != kNeutral) {
            value.store(kNeutral, std::memory_order_relaxed);
            lastSent.store(kNeutral, std::memory_order_relaxed);
            sendValueChangedMessageToListeners(kNeutral);
        }
    }

private:
    std::atomic<float> value{(float)kModHostOutNeutral};
    std::atomic<float> lastSent{(float)kModHostOutNeutral};
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ModOutParameter)
};

class SceneStateParameter final : public juce::AudioProcessorParameterWithID {
public:
    explicit SceneStateParameter(int slotOneBased)
        : juce::AudioProcessorParameterWithID(
              juce::ParameterID{"st" + juce::String(slotOneBased), 1},
              "Scene State " + juce::String(slotOneBased),
              juce::AudioProcessorParameterWithIDAttributes()
                  .withCategory(juce::AudioProcessorParameter::genericParameter)
                  .withAutomatable(true)) {}

    float getValue() const override { return value.load(std::memory_order_relaxed); }
    void setValue(float newValue) override {
        value.store(std::clamp(std::isfinite(newValue) ? newValue : 0.0f, 0.0f, 1.0f), std::memory_order_relaxed);
    }
    float getDefaultValue() const override { return 0.0f; }
    bool isAutomatable() const override { return true; }
    juce::String getText(float v, int) const override {
        return juce::String(std::clamp(v, 0.0f, 1.0f), 3);
    }
    float getValueForText(const juce::String& text) const override {
        return std::clamp(text.getFloatValue(), 0.0f, 1.0f);
    }
    float load(std::memory_order order = std::memory_order_relaxed) const noexcept { return value.load(order); }

private:
    std::atomic<float> value{0.0f};
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SceneStateParameter)
};
}  // namespace verbp

class VerbProcessor : public juce::AudioProcessor, private juce::Thread {
public:
    VerbProcessor();
    ~VerbProcessor() override;

    const juce::String getName() const override { return "Verb Room"; }
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override { midiReleaseRequest.store(true, std::memory_order_release); }
    static constexpr int kStemBusCount = 4;
    static constexpr int kInputBusCount = verbp::kMaxInputChannels / 2;
    unsigned getStemBusMask() const noexcept { return stemBusMask.load(std::memory_order_relaxed); }
    bool isBusesLayoutSupported(const BusesLayout&) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlock;
    // V04e: host bypass (VST3 wrapper bypass parameter): audio as JUCE does it, plus note-offs for anything a route holds.
    void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using juce::AudioProcessor::processBlockBypassed;
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    void bakeDiagnosticEditorOpened(bool opened) noexcept; // editor lifetime, opt-in diagnostic
    bool acceptsMidi() const override { return false; }
    // V04e: an audio effect that also produces MIDI (modulation routes -> notes/CC). It does not need MIDI input.
    bool producesMidi() const override { return true; }
    // Hosts may query and cache this before the asynchronous room has loaded.
    // Report the maximum supported tail from the outset, including engine latency.
    // With "Keep processing during silence" ON the plugin reports an infinite tail (JUCE VST3 maps +inf to kInfiniteTail),
    // so a host never skips the plugin while its input is silent and position automation keeps being applied.
    double getTailLengthSeconds() const override { return keepProcessing.load() ? std::numeric_limits<double>::infinity() : 20.25; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override;
    void setStateInformation(const void*, int) override;
    void restoreComparisonState(const juce::MemoryBlock& data);
    verbp::MovementPath getMovementPath(int object) const;
    bool setMovementPath(int object, const verbp::MovementPath&);
    std::vector<verbp::ModulationRoute> getModulationRoutes() const;
    bool setModulationRoutes(const std::vector<verbp::ModulationRoute>& routes);
    // V04c: trigger zones (scene document state; no APVTS parameter, no engine effect).
    std::vector<verbp::TriggerZone> getTriggerZones() const;
    bool setTriggerZones(const std::vector<verbp::TriggerZone>& zones);
    static juce::String pathParamId(int o) { return o==verbp::kListener ? "lpath" : "s"+juce::String(o+1)+"path"; }
    bool autoMakeupDb(float& value) const;

    // ---- room (scene) ----
    void loadSceneText(const juce::String& text, const juce::String& name, bool applyDefaults, bool keepPendingDefaults = false);
    // Loads a room together with the sources of the plugin (one per `source` line of the text, in that order: the text gives
    // their places) and, if >= 0, the listener's microphone pattern.
    void loadRoomWithSetup(const juce::String& text, const juce::String& name, const std::vector<verbp::SourceCfg>& setup, int micPattern);
    // 0 idle, 1 loading, 2 ready, 3 error. A room whose default source / listener positions are still on their way to the
    // parameters (they are written on the message thread, see postToMessageThread) reports 1 until they are written or dropped.
    int getLoadState() const { const int s = state.load(); return s == 2 && defaultsInFlight.load() > 0 ? 1 : s; }
    bool roomDefaultsPending() const { return defaultsInFlight.load() > 0; }  // posted to the message thread, not yet run
    juce::String getStatus() const;
    juce::String getSceneName() const;
    verb::Scene getDisplayScene(double* home /*[4]: x y z yaw of the listener anchor*/ = nullptr) const;
    std::shared_ptr<verb::BakePool> getAnalysisPool() const;
    verb::Scene getEnergyScene(int source = -1, bool webSnapshot = false) const; // message-thread snapshot, live poses/gains and audible spatial points
    // Edit the live room (message thread): `fn` changes a copy of the scene (walls, surface materials, floor,
    // ceiling, height); the result is validated, kept in the saved state and pushed to the running engine without
    // interrupting the audio. Rejected edits (too many walls, bad indices) change nothing and return false.
    // While a DIFFERENT room is pending (loadSceneText / a preset / a project state was requested and has not been
    // displayed yet) every edit is rejected too: the pending room wins and the edit of the old room is discarded, so the
    // saved scene text can never hold the serialisation of the old room under the name of the new one. The editor sees
    // the new room through `getSceneSerial()` when the load completes.
    bool editScene(const std::function<void(verb::Scene&)>& fn);
    bool editSceneMetadata(const std::function<void(verb::Scene&)>& fn);
    // Echo portals of the displayed room (message thread). editScenePortals sanitizes the list, keeps it in the scene text
    // and the saved state and hands it to the running engine live (no geometry epoch, no re-trace). False while a room loads.
    std::vector<verb::Portal> getPortals() const;
    bool editScenePortals(std::vector<verb::Portal> portals);
    bool isRoomLoadPending() const;  // a requested room has not been displayed yet (and did not fail)
    uint64_t analysisRoomGeneration() const { juce::ScopedLock l(dispLock); return roomGen; }
    // Monotonic revision of the structural state (T3): +1 on every accepted structural change, including the live
    // setters setSourcePattern / setSourceSpread / setPointOffset that do not change getSceneSerial(), and on every
    // room / preset / project-state load (request and completion). Same-room engine rebuilds do not bump it.
    uint64_t getRevision() const { return structRevision.load(); }
    void bumpRevision() { ++structRevision; }  // for changes made through parameters (the command session)
    // The command model and its undo history. Owned here so that they survive closing and reopening the editor.
    verbp::EditorSession& getEditorSession() { return *session; }
    // Plan layer masks of the editor (0 Walls, 1 Floors, 2 Ceilings, 3 Plates; 0 shown, 1 locked, 2 hidden). They live in the
    // scene's editor metadata, so they survive closing the editor and are saved with the project, the scene text and `.verbroom`.
    // A room or geometry text without them (library room, plain `.txt`) resets all layers to shown.
    std::array<int, 4> getLayerModes() const;
    void setLayerMode(int layer, int mode);
    uint64_t getLoadSerial() const { return loadSerial.load(); }  // increments when a new engine is built (a room is loaded, the output is changed)
    uint64_t getSceneSerial() const { return sceneSerial.load(); }  // increments on every change of the room or the setup

    // ---- sources and outputs (message thread; structural changes rebuild the engine in the background) ----
    std::vector<verbp::SourceCfg> getSources() const;
    void setSources(const std::vector<verbp::SourceCfg>& cfg);  // replaces the list (positions of new sources: defaults)
    int addSource();                                             // returns the new index, or -1 if full
    void removeSource(int index);                                // keeps at least one source
    void setSourcePattern(int index, double pattern);  // live: directivity 0 omni, 0.5 cardioid, 1 figure-8
    void setSourceDirectivity(int index, const std::string& instrument, double amount,
                              const std::string& customData = {}, const std::string& customName = {},
                              const std::string& customPath = {},
                              std::optional<double> aimAzDeg = std::nullopt,
                              std::optional<double> aimElDeg = std::nullopt,
                              std::optional<double> aimRollDeg = std::nullopt);  // live: per-band directivity profile + amount + aim
    void setSourceSpread(int index, double radius);  // live: moves the channels of a multichannel source, no rebuild
    void setSourceStem(int index, int stem);
    void setSourceColor(int index, const std::string& color);  // live: editor colour tag only, no rebuild
    // Turns a source (or the listener, obj == kListener) so that its azimuth/yaw points at the world position (x, y).
    void orientObject(int obj, double x, double y);
    // Scales one wall segment about its midpoint.
    void scaleWall(int wall, double factor);
    // Scales the whole room about the centre of its walls: wall endpoints, ceiling height and (optionally) the
    // positions of all sources and the listener.
    void scaleRoom(double factor, bool includeObjects);
    // Live: moves one channel point of a free-placement source (offset in the source's frame), no rebuild.
    void setPointOffset(int source, int channel, float ox, float oy, float oz);
    // ---- room library / IR export ----
    // The room as scene text with the CURRENT source and listener positions (for the room library).
    juce::String getRoomText() const;
    // Portable XML preset, including the complete source setup, output and mix. Message thread only.
    juce::String getRoomPresetText();
    // Validates before changing state. Keep I/O and local display preferences remain local.
    bool loadRoomPresetText(const juce::String&, juce::String& error);
    // Renders the impulse response of every engine point (one multichannel WAV per point, channels = the output
    // layout) from the current scene, positions and layout, into `dir`, on a background thread. Also writes the room.
    void startExportIR(const juce::File& dir);
    void startExportIR(const juce::File& dir, verbp::ExportIrOptions opts);
    int getExportState() const { return exportState.load(); }  // 0 idle, 1 running, 2 done, 3 error
    juce::String getExportMessage() const;
    std::vector<verbp::PointMap> getLivePoints() const;  // engine points of the running setup (grouped by source)
    verbp::OutputCfg getOutputCfg() const;
    void setOutputCfg(const verbp::OutputCfg&);
    verbp::TailSettings getTailSettings() const;
    void setTailSettings(verbp::TailSettings);
    bool motionTailEnabled() const noexcept { return (motionTailRequest.load() & 1) != 0; }
    void setMotionTailEnabled(bool enabled);
    verbp::EcoMode getEcoMode() const noexcept { return ecoMode.load(); }
    void setEcoMode(verbp::EcoMode m);
    verb::Engine::MotionTailState webMotionTailState() const;
    std::shared_ptr<const verb::TailDiagnostics> getTailDiagnostics() const;
    bool isTailCurrent() const;
    // Immutable web snapshots published by the scene worker; none acquires engineLock.
    std::shared_ptr<const verb::TailDiagnostics> getWebTailDiagnostics() const { return std::atomic_load(&webTailDiagnostics); }
    int pathBakePercent() const {return webBakePercent.load();}
    bool startPathBake(int object=-1);
    void cancelPathBake();
    void clearPathBake();
    void recordPathPass(bool stop=false);
    void clearPathRecording();
    juce::var pathBakeStatus() const;
    verb::StateTailStatus sceneStateTailStatus() const;
    bool sceneStatesPauseBake() const;
    double webAppliedSize() const {return engineSize.load();}
    float webDuckReductionDb() const {return duckReduction.load();}
    double webAppliedAbsorption() const { return engineAbsorption.load(); }
    double webMaximumZ() const { return ceilOpen.load() ? 30. : sceneHeight.load(); }
    bool isWebTailCurrent() const;
    uint64_t webAudioBlockCount() const { return webProcessedBlocks.load(std::memory_order_relaxed); }
    struct WebCpuTelemetry {
        float meanRatio = 0.f;
        float worstRatio = 0.f;
        uint64_t overruns = 0;
        bool recentOverrun = false;
        int blockSize = 0;
        double sampleRate = 0.0;
    };
    WebCpuTelemetry webCpuTelemetry() const noexcept {
        const double sr = builtSr.load(std::memory_order_relaxed);
        return {
            webCpuMean.load(std::memory_order_relaxed),
            webCpuWorst.load(std::memory_order_relaxed),
            webCpuOverruns.load(std::memory_order_relaxed),
            webCpuOverrunHold.load(std::memory_order_relaxed) > 0.f,
            webLastBlockSize.load(std::memory_order_relaxed),
            sr > 0.0 ? sr : hostSr
        };
    }
    void setTestCpuLoadOverride(float ratio) noexcept {
        webCpuTestOverride.store(ratio, std::memory_order_relaxed);
        const float r = ratio >= 0.f ? ratio : 0.f;
        webCpuMean.store(r, std::memory_order_relaxed);
        webCpuWorst.store(r, std::memory_order_relaxed);
        if (r < 1.0f) webCpuOverrunHold.store(0.f, std::memory_order_relaxed);
    }
    bool isWebSceneCurrent() const { return state.load() == 2 && !geomDirty.load() && geometryEpoch.load() == appliedGeometryEpoch.load() && engineAbsorption.load() == absorptionParam->load() && engineSize.load()==sizeParam->load(); }
    uint64_t getWebGeometrySerial() const { return webGeometrySerial.load(); }
    std::shared_ptr<const verb::Scene> getWebModeledScene() const { return std::atomic_load(&webModeledScene); } // immutable engine scene incl. seeded clutter; message thread, no engineLock
    // Control/message thread API. Synchronous solver is cancellable from another thread.
    double setTargetRT60(double seconds);
    std::array<double, 3> getRT60Estimate() const;
    void startTargetRT60(double seconds); // editor: owned worker, no message-thread tracing
    void cancelTargetRT60() { targetCancel.store(true); }
    int getTargetRT60State() const { return targetState.load(); } // 0 idle, 1 working, 2 reached, 3 unreachable, 4 cancelled/error, 5 invalid input
    double getTargetRT60Achieved() const { return targetAchieved.load(); }
    int hostOutputChannels() const { return hostOutCh.load(); }
    struct InputBusLayout {
        uint32_t mask;
        int width;
        int addressableChannels() const {
            for (int bus = kInputBusCount - 1; bus >= 0; --bus)
                if (mask & (uint32_t{1} << bus))
                    return std::min((bus + 1) * width, verbp::kMaxInputChannels);
            return 0;
        }
    };
    InputBusLayout hostInputBusLayout() const {
        const auto packed = inputBusLayout.load(std::memory_order_relaxed);
        return {static_cast<uint32_t>(packed), static_cast<int>(packed >> 32)};
    }
    int hostInputChannels() const { return hostInputBusLayout().addressableChannels(); }
    // Peak of every input channel over the last host block (0-based channel, 0..1+): the editor shows them so the
    // numbering of the host's sends can be checked against the sources that read them.
    bool inputMetersEnabled() const { return inputMetersOn.load(); }
    void setInputMetersEnabled(bool on) { inputMetersOn = on; }  // an editor option saved with the project
    bool keepRoutingEnabled() const { return keepRouting.load(); }
    void setKeepRoutingEnabled(bool on) { keepRouting = on; }
    bool keepProcessingEnabled() const { return keepProcessing.load(); }
    void setKeepProcessingEnabled(bool on) { if (keepProcessing.exchange(on) != on) updateHostDisplay(ChangeDetails().withNonParameterStateChanged(true)); }
    bool mixerCompactEnabled() const { return mixerCompact.load(); }
    void setMixerCompactEnabled(bool on) { mixerCompact = on; }
    bool navigationLocked() const { return navLocked.load(); }
    void setNavigationLocked(bool on) { navLocked = on; }
    bool outlinerVisible() const { return showOutliner.load(); }
    void setOutlinerVisible(bool on) { showOutliner = on; }
    void setTestOutputMeteringEnabled(bool enabled) { outputMeteringEnabled.store(enabled); }
    float outputRms(int ch) const {return ch>=0&&ch<verbp::kMaxReceivers?outRms[(size_t)ch].load(std::memory_order_relaxed):0.f;}
    float takeWebOutputPeak(int ch) {return ch>=0&&ch<verbp::kMaxReceivers?outPeaks[(size_t)ch].exchange(0.f,std::memory_order_relaxed):0.f;}
    float webStemPeak(int bus, bool consume = false) noexcept;
    float webStemChannelPeak(int bus, int channel, bool consume = false) noexcept;
    bool outputClipped(int ch) const {return ch>=0&&ch<verbp::kMaxReceivers&&outClips[(size_t)ch].load(std::memory_order_relaxed);}
    void clearOutputClip(int ch) {if(ch>=0&&ch<verbp::kMaxReceivers)outClips[(size_t)ch].store(false,std::memory_order_relaxed);}
    float inputPeak(int ch) const { return ch >= 0 && ch < verbp::kMaxInputChannels ? inPeaks[(size_t)ch].load(std::memory_order_relaxed) : 0.f; }
    // Web meters accumulate between polls; native last-block metering is unchanged.
    void setWebMetersActive(bool on) { webMetersActive.store(on, std::memory_order_relaxed); }
    float liveAzimuth(int object) const noexcept { return object >= 0 && object <= verbp::kMaxSources ? liveAz[(size_t)object].load(std::memory_order_relaxed) : 0.f; }
    // V04d: effective source pose (x, y, z in metres, before Size scaling) of the last rendered segment.
    std::array<double, 3> livePosition(int source) const noexcept {
        if (source < 0 || source >= verbp::kMaxSources) return {0.0, 0.0, 0.0};
        return {livePos[(size_t)source][0].load(std::memory_order_relaxed), livePos[(size_t)source][1].load(std::memory_order_relaxed), livePos[(size_t)source][2].load(std::memory_order_relaxed)};
    }
    struct ModLiveSample {
        float raw = 0.f;
        float value = 0.f;
        bool active = false;
        bool audioTargetAvailable = true;
    };
    // V04e: last MIDI message sent by route i (status | d1 << 8 | d2 << 16 | 1 << 24 when valid) and the send counter.
    uint32_t webMidiLastMessage(int route) const noexcept { return route >= 0 && route < verbp::kMaxModRoutes ? midiLiveMsg[(size_t)route].load(std::memory_order_relaxed) : 0u; }
    uint32_t webMidiSendCount(int route) const noexcept { return route >= 0 && route < verbp::kMaxModRoutes ? midiLiveCount[(size_t)route].load(std::memory_order_relaxed) : 0u; }
    uint64_t midiEventsTotal() const noexcept { return midiTotal.load(std::memory_order_relaxed); }
    void requestMidiRelease() noexcept { midiReleaseRequest.store(true, std::memory_order_release); }
    int webConfiguredModRouteCount() const noexcept { return modConfiguredCount.load(std::memory_order_acquire); }
    bool webModTelemetry(ModLiveSample* out, int maxCount, int& outCount) const noexcept;
    // V04c: live zone occupancy (bit o = object o inside, o = 0..31 sources, 32 listener) of the last processed block.
    // Returns false when no block with the current zone list has been processed yet.
    bool webZoneTelemetry(std::array<uint64_t, verbp::kMaxTriggerZones>& masks, int& count) const noexcept;
    struct WebTransportTelemetry {
        bool playing = false;
        int64_t samplePos = 0;
        double timeSec = 0.0;
        double sampleRate = 48000.0;
    };
    WebTransportTelemetry webTransportTelemetry() const noexcept {
        WebTransportTelemetry t;
        t.playing = webTransPlaying.load(std::memory_order_relaxed);
        t.samplePos = webTransSamplePos.load(std::memory_order_relaxed);
        t.timeSec = webTransTimeSec.load(std::memory_order_relaxed);
        t.sampleRate = webTransSr.load(std::memory_order_relaxed);
        return t;
    }
    bool webAnyEndlessPathActive() const noexcept { return webAnyEndless.load(std::memory_order_relaxed); }
    static juce::String modOutParamId(int slotZeroBased) { return "mo" + juce::String(slotZeroBased + 1); }
    juce::AudioProcessorParameter* modOutParameter(int slotZeroBased) const noexcept {
        return (slotZeroBased >= 0 && slotZeroBased < verbp::kMaxModHostOuts) ? modOutParams[(size_t)slotZeroBased] : nullptr;
    }
    static juce::String sceneStateParamId(int slotZeroBased) { return "st" + juce::String(slotZeroBased + 1); }
    juce::AudioProcessorParameter* sceneStateParameter(int slotZeroBased) const noexcept {
        return (slotZeroBased >= 0 && slotZeroBased < verbp::kSceneStateParamCount) ? sceneStateParams[(size_t)slotZeroBased] : nullptr;
    }
    float sceneStateValue(int slotZeroBased) const noexcept {
        return (slotZeroBased >= 0 && slotZeroBased < verbp::kSceneStateParamCount && sceneStateParams[(size_t)slotZeroBased])
            ? sceneStateParams[(size_t)slotZeroBased]->load() : 0.0f;
    }
    double effectiveSceneState(int axisZeroBased = 0) const noexcept {
        if (axisZeroBased < 0 || axisZeroBased >= verbp::kSceneStateParamCount) return 0.0;
        if (effectiveSceneStateValid[(size_t)axisZeroBased].load(std::memory_order_acquire))
            return effectiveSceneStateVal[(size_t)axisZeroBased].load(std::memory_order_relaxed);
        return sceneStateParams[(size_t)axisZeroBased]
            ? std::clamp((double)sceneStateParams[(size_t)axisZeroBased]->load(std::memory_order_relaxed), 0.0, 1.0)
            : 0.0;
    }
    double sceneStateSlewMs(int axisZeroBased = 0) const noexcept {
        if (axisZeroBased < 0 || axisZeroBased >= verbp::kSceneStateParamCount) return verb::kStateMinMsDefault;
        return sceneStateMinMs[(size_t)axisZeroBased].load(std::memory_order_relaxed);
    }
    void setSceneStateSlewMs(int axisZeroBased, double minMs) noexcept {
        if (axisZeroBased < 0 || axisZeroBased >= verbp::kSceneStateParamCount) return;
        const double clamped = std::isfinite(minMs)
            ? std::clamp(minMs, verb::kStateMinMsMin, verb::kStateMinMsMax)
            : verb::kStateMinMsDefault;
        sceneStateMinMs[(size_t)axisZeroBased].store(clamped, std::memory_order_relaxed);
    }
    bool isCreativeMode() const noexcept { return modeParam && modeParam->load(std::memory_order_relaxed) >= 0.5f; }
    float takeWebInputPeak(int ch) { return ch >= 0 && ch < verbp::kMaxInputChannels ? webInPeaks[(size_t)ch].exchange(0.f, std::memory_order_relaxed) : 0.f; }
    int numPoints() const { return numPts.load(); }
    int numOutputChannels() const { return builtOutCh.load(); }  // channels the engine renders (the layout's)
    int effectiveLayout() const { return builtLayout.load(); }   // verb::Layout used by the running engine

    // Suggested x/y slider range {minX, maxX, minY, maxY}: the walls' bounding box plus a margin. A hint only,
    // positions are not limited by the walls. False when the scene has no walls.
    bool getBounds(double* b) const {
        if (!hasBounds.load()) return false;
        for (int i = 0; i < 4; ++i) b[i] = bounds[i].load();
        return true;
    }

    verbp::AutomationRange getAutomationRange() const;
    void setAutomationRange(const verbp::AutomationRange& range, bool clampObjects = true, bool notifyHost = true);
    verbp::AutomationRange computeFitAutomationRange(double marginM = -1.0) const;
    verbp::AutomationRange fitAutomationRangeToScene(bool clampObjects = true, bool notifyHost = true, double marginM = -1.0);
    int countObjectsOutsideRange(const verbp::AutomationRange& range) const;

private:
    // Declared before `apvts` so dynamic position parameters share valid axis stores during construction.
    std::array<std::shared_ptr<verbp::AxisRangeStore>, 3> axisStores;

public:
    juce::AudioProcessorValueTreeState apvts;

private:
    struct Request {
        std::string text, name;
        double sr = 48000;
        std::vector<verbp::SourceCfg> setup;  // optional sources that come with the room (applied with the defaults)
        int micPattern = -1;                   // optional listener microphone pattern (-1 = keep)
        bool keepRouting = false;              // preserve source configuration and listener output settings
        bool rebuild = false;                  // the same room again: edits made after `editsAtRequest` must survive the load
        uint64_t editsAtRequest = 0, gen = 0;
    };
    std::vector<verbp::SourceCfg> nextSetup;   // guarded by reqLock: picked up by the next loadSceneText
    int nextMic = -1;
    // Everything the audio thread needs, swapped as one unit under engineLock.
    struct DryFoldRoute {
        int input, output;
        float coefficient;
    };
    static std::vector<DryFoldRoute> dryFoldRoutes(const verbp::SourceCfg&, verb::Layout, int width, double centerTrimDb = 0.0);
    struct Bundle {
        std::shared_ptr<verb::Engine> engine; // export retains ownership off the audio thread
        std::vector<verbp::SourceCfg> cfg;
        std::vector<verbp::PointMap> points;
        std::vector<int> pointStart, pointCount;  // points of each source (they are stored grouped by source)
        std::vector<std::vector<float>> in, out;  // scratch: one per point / per output channel
        std::vector<float> detector;
        std::array<int, kStemBusCount> groupBus{};
        std::vector<int> sourceGroup;
        std::vector<float> dry;                   // [active bus][host channel][sample]
        std::vector<std::vector<DryFoldRoute>> dryRoutes;
        std::array<std::vector<float>, kStemBusCount> outLevelEnvelope;
        std::array<juce::SmoothedValue<float>, kStemBusCount> outLevelRamp;
        bool rtOverlaysNeedReset = false;
        std::vector<float> dryRouteBlend;          // sample weights during a routing crossfade
        int dryFoldWidth = 0;
        std::vector<std::vector<float>> lfe;       // summed LFE inputs per engine group
        std::vector<float> lfeGain;
        std::vector<float> wetMix, dryMix;        // modulated per-sample dry/wet curves when !positioned
        double constructionSize=100.;
        int R = 0, lfeOut = -1, maxBlock = 512;
        bool ambisonic = false;
    };
    static BusesProperties makeBusProperties();
    void updateInputBusMapping();
    void processorLayoutsChanged() override;
    std::atomic<unsigned> stemBusMask{1};
    // Audio-thread continuity across group changes. Indexed by bus ID, even when an intermediate bus is disabled.
    struct StemTransition {
        float last[kStemBusCount][verbp::kMaxInputChannels]{};
        float correction[kStemBusCount][verbp::kMaxInputChannels]{};
        unsigned mask = 1;
        uint64_t revision = 0, inputLayout = 0;
        int width = 0, remaining = 0;
        double sampleRate = 0.;
    } stemTransition;
    uint64_t stemRoutingRevision = 0; // guarded by engineLock
    void run() override;
    void runExport(juce::File dir, verbp::ExportIrOptions opts);
    void applyStateInformation(const void* data, int size, bool preserveLocalFlags, bool resetComparisonSlots);
    std::thread exportThread, targetThread;
    std::atomic<bool> targetCancel{false};
    std::atomic<int> targetState{0};
    std::atomic<bool> offlineRender{false}; // private static export instance; no tail worker
    std::atomic<double> targetAchieved{-1.};
    verb::Scene targetScene() const;
    double solveTargetRT60(double seconds, verb::Scene scene, uint64_t serial);
    std::atomic<int> exportState{0};
    std::atomic<bool> exportCancel{false};
    juce::String exportMsg;  // guarded by dispLock
    static void appendRoomDefaults(std::vector<std::pair<juce::String, double>>& writes, const verb::Scene&, const double* home);
    void updateBounds(const verb::Scene&);
    void setParamValue(const juce::String& id, double v);
    void rebuild();
    void requestStemRoutingUpdate();
    void queueScene(const juce::String& text, const juce::String& name, bool applyDefaults, bool keepPendingDefaults, bool isRebuild, uint64_t editsAtRequest);

    void publishWebDiagnostics(); // scene worker only, never the audio thread
    std::shared_ptr<const verb::Scene> webModeledScene;
    std::shared_ptr<const verb::TailDiagnostics> webTailDiagnostics;
    std::atomic<bool> webTailCurrent{false};
    std::atomic<uint64_t> motionTailRequest{0}, webMotionReadyRequest{0};
    uint64_t appliedMotionTailRequest = 0; // loader thread only
    std::atomic<verbp::EcoMode> ecoMode{verbp::EcoMode::Full};
    std::atomic<int> webBakePercent{0};
    std::atomic<int> webBakeStart{-2};
    std::atomic<bool> webBakeCancel{false};
    std::atomic<bool> webBakeClear{false};
    double bakeLogDispatchMs = -1.0; // loader thread only, opt-in timing
    std::atomic<int> bakeLogEditors{0};
    uint64_t bakeLogStartBlocks = 0;
    int bakeLogWaitReason = 0;
    mutable juce::CriticalSection webBakeLock;
    juce::var webBakeStatus;
    verb::StateTailStatus webStateTailStatus; // published together with webBakeStatus under webBakeLock
    std::array<bool,33> webBakeTouched{};
    bool webRecordedTouched = false;
    std::atomic<uint64_t> webProcessedBlocks{0};
    std::atomic<float> webCpuMean{0.f};
    std::atomic<float> webCpuWorst{0.f};
    std::atomic<float> webCpuOverrunHold{0.f};
    std::atomic<float> webCpuTestOverride{-1.f};
    std::atomic<uint64_t> webCpuOverruns{0};
    std::atomic<int> webLastBlockSize{256};
    std::atomic<uint64_t> webGeometrySerial{0};
    std::unique_ptr<Bundle> bundle;
    // engineLock: the audio thread holds it for the whole callback. Since R081-F1 only the scene worker contends
    // with it (a Bundle publish and a stem routing commit), and processBlock waits a bounded share of the block.
    mutable juce::SpinLock engineLock;
    // R081-F1: what control threads read of the published Bundle, without engineLock. Built off the lock and
    // exchanged by the scene worker inside the same engineLock section that swaps the Bundle, so a reader that sees
    // a new loadSerial also sees its engine. The audio thread never touches it (no reference count traffic there).
    struct LiveBundleView {
        std::shared_ptr<verb::Engine> engine;
        std::vector<verbp::SourceCfg> cfg;
    };
    std::shared_ptr<const LiveBundleView> liveView; // std::atomic_load / std::atomic_exchange only
    // R081-F1 diagnostics (relaxed; written by the audio thread only when its first try-lock fails).
    std::atomic<uint64_t> audioLockWaits{0}, audioLockMisses{0};
    std::atomic<uint32_t> audioLockLongestWaitUs{0};
    // Longest scene-worker engineLock section (us): [0] Bundle publish, [1] stem routing commit. Worker thread only.
    std::array<std::atomic<uint32_t>, 2> workerLockLongestHoldUs{};
    std::shared_ptr<const LiveBundleView> makeLiveView(const Bundle&) const;
    std::shared_ptr<verb::Engine> liveEngine() const;
    juce::CriticalSection reqLock;
    Request req;
    bool hasReq = false;
    juce::WaitableEvent wake;

    mutable juce::CriticalSection dispLock;
    verb::Scene display;
    uint64_t displayEdits = 0, roomGen = 0, displayGen = 0;  // edits of `display`; room loads requested / completed
    double displayHome[4] = {0, 0, 0, 0};
    juce::String status = "No scene";
    juce::String sceneText, sceneName;
    std::vector<verbp::SourceCfg> srcCfg;
    verbp::OutputCfg outCfg;
    std::atomic<bool> dryFoldDown{true};
    juce::SmoothedValue<float> dryRouteBlend;
    bool dryRouteInitialised = false;
    verbp::AutomationRange automationRange;
    std::atomic<int> ambisonicsFormat{0}; // both output choices published as one lock-free value
    void publishAmbisonicsFormat(); // under dispLock
    verbp::TailSettings tailSettings;
    verb::Engine::RecordedPassData savedRecordedPass;
    std::vector<verb::BakedTable> savedBakeTables; // P4: BakeCache tables parsed from the state being loaded (dispLock)
    std::vector<verb::BakedTable> statePausedBakeTables; // tables retained across a Bundle replacement while Scene States pause Bake (dispLock)
    std::pair<uint64_t, uint64_t> stateBakeRestoreAttempt{}; // loader only: Bundle and document revisions
    std::vector<verb::BakedTable> endlessStashedBakeTables; // V04a: baked tables stashed while Endless is active (dispLock)
    std::atomic<bool> bakeTooLargeToStore{false}; // P4: the last state save exceeded the bake persistence size cap
    std::atomic<int> state{0};
    std::atomic<bool> inputMetersOn{true};
    std::atomic<bool> keepRouting{false};
    std::atomic<bool> keepProcessing{false};   // E21: report an infinite tail; written to project state only when ON
    std::atomic<bool> mixerCompact{true};
    std::atomic<bool> navLocked{false}, showOutliner{false};
    void captureOutputMeters(const juce::AudioBuffer<float>&);
    std::atomic<bool> outputMeteringEnabled{true}; // test baseline switch; no host parameter
    std::array<float,verbp::kMaxReceivers> outMeanSquare{}; // audio thread only
    std::array<std::atomic<float>,verbp::kMaxReceivers> outPeaks{},outRms{};
    std::array<std::atomic<float>, kStemBusCount> stemPeaks{};
    std::array<std::array<std::atomic<float>, 2>, kStemBusCount> stemChannelPeaks{};
    std::array<std::atomic<bool>,verbp::kMaxReceivers> outClips{};
    std::array<std::atomic<float>, verbp::kMaxInputChannels> inPeaks{};
    std::array<std::atomic<float>, verbp::kMaxInputChannels> webInPeaks{};
    std::atomic<bool> webMetersActive{false};
    std::array<int, verbp::kMaxInputChannels> inMap{};  // logical input -> JUCE buffer, -1 for inactive buses
    std::array<int, verbp::kMaxInputChannels> detectorMap{}; // all active inputs in host channel order
    std::atomic<uint64_t> inputBusLayout{(uint64_t{2} << 32) | 1u}; // main width and active bus mask
    std::atomic<int> numPts{0}, builtOutCh{0}, builtLayout{0}, hostOutCh{2}, builtForHostCh{0};
    std::atomic<double> sceneHeight{3.0}, builtSr{0.0};
    std::atomic<double> bounds[4] = {};
    std::atomic<bool> hasBounds{false}, ceilOpen{false};
    std::atomic<bool> geomDirty{false};
    std::atomic<uint64_t> geometryEpoch{0}, appliedGeometryEpoch{0};
    std::atomic<double> engineAbsorption{-1.}, engineSize{100.};
    std::atomic<float> duckReduction{0};
    std::atomic<bool> qualityDirty{false};
    std::atomic<bool> portalsDirty{false};  // display.portals changed: the loader thread hands them to the engine
    std::atomic<bool> stemRoutingDirty{false};  // live stem bus mask / source stem changed: reconfigure engine groups without rebuild
    std::atomic<uint64_t> sceneSerial{0}, loadSerial{0}, reqSerial{0};
    std::atomic<uint64_t> structRevision{1};
    bool roomLoadPendingLocked() const { return roomGen != displayGen && state.load() != 3; }  // dispLock must be held
    std::unique_ptr<verbp::EditorSession> session;
    std::atomic<bool> defaultsOwed{false};
    // R080-D4: parameter writes made by the loader / RT60 threads run on the message thread. JUCE's VST3 wrapper reports a
    // write from any other thread only at the end of the next process() call, so a setStateInformation() in between would be
    // overwritten by the stale value. defaultsEpoch changes whenever a request sets or cancels pending room defaults (a new
    // room, a state / preset restore), never for a rebuild of the same room; posted defaults are dropped if it changed.
    std::atomic<uint64_t> defaultsEpoch{0};
    std::atomic<int> defaultsInFlight{0};
    std::atomic<uint64_t> targetGen{0};  // one per RT60 target solve; a posted result of an older solve is dropped
    struct MessageThreadGuard { std::mutex lock; VerbProcessor* owner = nullptr; };  // owner is cleared first in the destructor
    std::shared_ptr<MessageThreadGuard> messageGuard = std::make_shared<MessageThreadGuard>();
    bool postToMessageThread(std::function<void(VerbProcessor&)> fn);
    void postRoomDefaults(std::vector<std::pair<juce::String, double>> writes, uint64_t epoch);
    uint64_t serialSeen = ~0ull;

    std::atomic<float>* pv[verbp::kMaxSources + 1][5] = {};
    std::atomic<float> *sizeParam=nullptr,*predelayParam=nullptr,*widthParam=nullptr,*freezeParam=nullptr,*duckParam=nullptr,*duckReleaseParam=nullptr;
    std::atomic<float>* gainParam = nullptr;
    friend struct P1Access;
    friend struct E9bAccess;
    friend struct R080F7Access;
    friend struct R081F1Access;
    // EngineConfig::motionGraphBank (on since 0.8.1). The plugin tests may switch it off (R080F7Access) for the
    // 0.8.0 single-anchor reference. Not a parameter, not saved, no UI.
    std::atomic<bool> motionGraphBankForTest{true};
    mutable juce::CriticalSection pathLock;
    std::array<verbp::MovementPath, verbp::kMaxSources+1> movementPaths;
    std::array<verbp::PathMailbox, verbp::kMaxSources+1> pathMailboxes;
    mutable juce::CriticalSection modLock;
    std::vector<verbp::ModulationRoute> modRoutes;
    std::unique_ptr<verbp::ModRoutesMailbox> modMailbox;
    std::vector<verbp::TriggerZone> triggerZones;                 // guarded by modLock
    std::unique_ptr<verbp::TriggerZoneMailbox> zoneMailbox;
    std::unique_ptr<verbp::TriggerZoneTracker> zoneTracker;       // audio thread only
    std::atomic<uint64_t> zonePublishedGen{0};
    std::array<std::atomic<uint64_t>, verbp::kMaxTriggerZones> zoneLiveMask{};
    std::atomic<int> zoneLiveCount{0};
    std::atomic<uint64_t> zoneLiveGen{0};
    juce::CriticalSection wallMailLock;
    std::unique_ptr<verbp::WallSnapshotMailbox> wallMailbox;
    std::unique_ptr<verbp::ModulationProcessor> modProc;
    std::array<verbp::ModOutParameter*, verbp::kMaxModHostOuts> modOutParams{};
    std::array<verbp::SceneStateParameter*, verbp::kSceneStateParamCount> sceneStateParams{};
    std::array<std::atomic<double>, verbp::kSceneStateParamCount> sceneStateMinMs{};
    std::array<std::atomic<double>, verbp::kSceneStateParamCount> effectiveSceneStateVal{};
    std::array<std::atomic<bool>, verbp::kSceneStateParamCount> effectiveSceneStateValid{};
    std::atomic<bool> sceneStateResetRequest{true};
    std::array<double, verbp::kSceneStateParamCount> sceneStateSlewCur{}; // audio thread only
    std::array<bool, verbp::kSceneStateParamCount> sceneStateSlewInit{};  // audio thread only
    int64_t modFallbackClock = 0;
    std::atomic<int> modConfiguredCount{0};
    std::array<std::atomic<float>, verbp::kMaxModRoutes> modLiveRaw{};
    std::array<std::atomic<float>, verbp::kMaxModRoutes> modLiveValue{};
    std::array<std::atomic<uint8_t>, verbp::kMaxModRoutes> modLiveActive{};
    std::array<std::atomic<bool>, verbp::kMaxModRoutes> modLiveTargetUnavailable{};
    std::atomic<int> modLiveCount{0};
    std::atomic<uint64_t> modLiveGen{0};
    // V04e: MIDI out generator (audio thread only) + release request from other threads (state load, releaseResources).
    std::unique_ptr<verbp::ModMidiGenerator<verbp::kMaxModRoutes>> midiGen;
    std::atomic<bool> midiReleaseRequest{false};
    bool midiPrevRunning = false;
    std::array<std::atomic<uint32_t>, verbp::kMaxModRoutes> midiLiveMsg{};
    std::array<std::atomic<uint32_t>, verbp::kMaxModRoutes> midiLiveCount{};
    std::atomic<uint64_t> midiTotal{0};
    void emitRouteMidi(const verbp::ModRouteSet& set, const float* raw, bool running, int periodStart, int len, double sampleRate, juce::MidiBuffer& midi) noexcept;
    std::atomic<bool> webTransPlaying{false};
    std::atomic<int64_t> webTransSamplePos{0};
    std::atomic<double> webTransTimeSec{0.0};
    std::atomic<double> webTransSr{48000.0};
    std::atomic<bool> webAnyEndless{false};
    std::array<std::array<std::atomic<double>, 3>, verbp::kMaxSources> livePos{};  // V04d
    void publishPathLocked(int object);  // V04d: publishes a path (a follower resolved against its target); pathLock held
    std::array<std::atomic<float>, verbp::kMaxSources+1> liveAz{};  // E19: azimuth actually applied in the last block (after Along path / Look at)
    std::atomic<float>* pathParams[verbp::kMaxSources+1] = {};
    std::atomic<float>* makeupParam = nullptr;
    std::atomic<float>* modeParam = nullptr;
    std::atomic<float>* absorptionParam = nullptr;
    std::atomic<float>* decayParam[3] = {};
    std::atomic<float>* earlyParam = nullptr;
    std::atomic<float>* diffusionParam = nullptr;
    std::atomic<float>* dopplerParam = nullptr;
    std::atomic<float>* mixParam = nullptr;
    std::atomic<float>* spatialDryParam = nullptr;
    std::atomic<float>* tailParam = nullptr;
    std::atomic<float>* soloParam[3] = {};
    std::atomic<float>* sourceMute[verbp::kMaxSources] = {};
    std::atomic<float>* sourceSolo[verbp::kMaxSources] = {};
    juce::SmoothedValue<float> lfeSoloGain{1.f};
    float prevWet = 1.f, prevDry = 0.f;  // audio thread: the dry/wet gains at the end of the last block
    std::atomic<float> srcPattern[verbp::kMaxSources] = {};  // live directivity of every source (audio thread reads)
    std::shared_ptr<const verb::DirectivityProfile> srcDirectivity[verbp::kMaxSources];
    std::atomic<float> srcInstrumentAmount[verbp::kMaxSources] = {};
    std::atomic<float> srcAimAz[verbp::kMaxSources] = {};
    std::atomic<float> srcAimEl[verbp::kMaxSources] = {};
    std::atomic<float> srcAimRoll[verbp::kMaxSources] = {};
    std::atomic<uint64_t> srcDirectivityEpoch{0};
    void syncPatterns();
    std::atomic<float> ptOff[verbp::kMaxPoints][3] = {};  // live offset of every engine point from its source centre
    std::vector<verbp::PointMap> livePoints;                // guarded by dispLock
    double prev[verbp::kMaxSources + 1][4] = {};
    double prevRaw[verbp::kMaxSources + 1][4] = {};
    bool prevAzUnwrapped[verbp::kMaxSources + 1] = {};
    double prevPtOff[verbp::kMaxPoints][3] = {};
    uint64_t samplesSinceMove[verbp::kMaxSources + 1] = {};
    std::chrono::steady_clock::time_point lastProcessWall{};
    bool haveLastProcessWall = false;
    bool havePlayHead = false, prevPlaying = false;
    int64_t prevPlayHeadSample = 0;
    int prevBlockSamples = 0;
    // Trajectory smoothing of the automated positions (x, y, z): velocity at the end of the last block and the block's
    // average velocity (units per sample), so that consecutive host blocks join with a continuous velocity.
    double hVel[verbp::kMaxSources + 1][3] = {}, hPEnd[verbp::kMaxSources + 1][3] = {};
    double hLast[verbp::kMaxSources + 1][3] = {}, hLast2[verbp::kMaxSources + 1][3] = {};  // automation values at the last two block starts
    int hN = 0, hN2 = 0;
    uint64_t hSeen = ~0ull;  // engine serial the smoothing state belongs to
    float prevGain[verbp::kMaxSources] = {};
    float prevSourceGate[verbp::kMaxSources] = {};
    bool prevAnySourceSolo = false;
    double hostSr = 48000;
    int maxBlock = 512;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(VerbProcessor)
};
