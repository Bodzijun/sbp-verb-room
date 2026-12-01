#pragma once
#include <juce_core/juce_core.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace verbweb {

inline constexpr const char* kDefaultUpdateManifestUrl = "https://bodzijun.github.io/sbp-verb-room/latest.json";
inline constexpr const char* kDefaultReleasesUrl = "https://bodzijun.github.io/sbp-verb-room/#download";
inline constexpr int64_t kUpdateCacheTtlSeconds = 86400;
inline constexpr int64_t kUpdateAutoRetryCooldownSeconds = 3600;
inline constexpr int64_t kUpdateManualCooldownSeconds = 10;
inline constexpr int kUpdateMaxManifestBytes = 16384;

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
    juce::String preRelease;
    juce::String normalized;
};

std::optional<SemVer> parseSemVer(const juce::String& text);
bool isNewerVersion(const juce::String& candidate, const juce::String& current);

struct UpdateManifest {
    juce::String version;
    juce::String url;
    juce::StringArray notes;
};

bool parseUpdateManifest(const juce::String& jsonText, UpdateManifest& out, juce::String& errorOut);

enum class UpdateCheckState { Idle, Checking, UpToDate, Available, Error };

struct UpdateStatus {
    UpdateCheckState state = UpdateCheckState::Idle;
    juce::String currentVersion;
    juce::String latestVersion;
    juce::String url;
    juce::StringArray notes;
    int64_t checkedAtEpochS = 0;
    juce::String error;
};

juce::var updateStatusToEventJson(const UpdateStatus& s);

struct UpdateFetchResult {
    bool ok = false;
    juce::String body;
    juce::String error;
};

using UpdateFetcher = std::function<UpdateFetchResult(const juce::String& url, const std::atomic<bool>& cancel)>;
using UpdateClock = std::function<int64_t()>;

class UpdateCheckerEngine {
public:
    UpdateCheckerEngine() = default;
    ~UpdateCheckerEngine();
    UpdateCheckerEngine(const UpdateCheckerEngine&) = delete;
    UpdateCheckerEngine& operator=(const UpdateCheckerEngine&) = delete;

    void setCacheFile(const juce::File& file, const juce::String& currentVersion);
    void setFetcher(UpdateFetcher fn);
    void setClock(UpdateClock fn);
    void setManifestUrl(const juce::String& url);

    bool requestCheck(const juce::String& currentVersion, bool force);
    UpdateStatus status(const juce::String& currentVersion) const;
    uint64_t generation() const noexcept { return gen.load(std::memory_order_acquire); }
    bool isInFlight() const;

private:
    int64_t currentEpochS() const;
    static UpdateFetchResult defaultHttpFetch(const juce::String& url, const std::atomic<bool>& cancel);

    mutable std::mutex mutex;
    std::thread worker;
    std::atomic<bool> cancel{false};
    std::atomic<uint64_t> gen{0};
    bool inFlight = false;
    bool customFetcher = false;
    bool cacheLoaded = false;

    juce::File cacheFile;
    juce::String manifestUrl{kDefaultUpdateManifestUrl};
    UpdateFetcher fetcher;
    UpdateClock clock;

    UpdateStatus state;
    int64_t autoFailedAtEpochS = 0;
    int64_t lastManualStartEpochS = 0;
};

struct SharedUpdateCoordinator {
    UpdateCheckerEngine engine;
};

} // namespace verbweb
