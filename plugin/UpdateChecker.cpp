#include "UpdateChecker.h"
#include "EditorBridge.h"
#include "WebJson.h"
#include <algorithm>

namespace verbweb {
namespace {

bool isAsciiDigits(const juce::String& s) {
    if (s.isEmpty())
        return false;
    for (int i = 0; i < s.length(); ++i) {
        const auto c = s[i];
        if (c < '0' || c > '9')
            return false;
    }
    return true;
}

bool isValidPreIdentifier(const juce::String& s) {
    if (s.isEmpty())
        return false;
    for (int i = 0; i < s.length(); ++i) {
        const auto c = s[i];
        const bool ok = (c >= '0' && c <= '9')
                     || (c >= 'A' && c <= 'Z')
                     || (c >= 'a' && c <= 'z')
                     || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

int compareNumericStrings(const juce::String& a, const juce::String& b) {
    auto trimZeros = [](const juce::String& s) {
        int i = 0;
        while (i + 1 < s.length() && s[i] == '0')
            ++i;
        return s.substring(i);
    };
    const auto na = trimZeros(a);
    const auto nb = trimZeros(b);
    if (na.length() != nb.length())
        return na.length() < nb.length() ? -1 : 1;
    if (na == nb)
        return 0;
    return na < nb ? -1 : 1;
}

int comparePreRelease(const juce::String& a, const juce::String& b) {
    if (a.isEmpty() && b.isEmpty())
        return 0;
    if (a.isEmpty())
        return 1;
    if (b.isEmpty())
        return -1;
    const auto partsA = juce::StringArray::fromTokens(a, ".", "");
    const auto partsB = juce::StringArray::fromTokens(b, ".", "");
    const int n = std::min(partsA.size(), partsB.size());
    for (int i = 0; i < n; ++i) {
        const auto& pa = partsA[i];
        const auto& pb = partsB[i];
        const bool numA = isAsciiDigits(pa);
        const bool numB = isAsciiDigits(pb);
        if (numA && numB) {
            const int cmp = compareNumericStrings(pa, pb);
            if (cmp != 0)
                return cmp;
        } else if (numA != numB) {
            // SemVer 2.0.0: numeric identifiers always have lower precedence than non-numeric.
            return numA ? -1 : 1;
        } else {
            const int cmp = pa.compare(pb);
            if (cmp != 0)
                return cmp < 0 ? -1 : 1;
        }
    }
    if (partsA.size() == partsB.size())
        return 0;
    return partsA.size() < partsB.size() ? -1 : 1;
}

juce::String sanitizeSingleLine(const juce::String& text, int maxLen) {
    juce::String out;
    out.preallocateBytes((size_t)std::min(text.length(), maxLen));
    for (int i = 0; i < text.length() && out.length() < maxLen; ++i) {
        const auto ch = text[i];
        if (ch < 0x20 || ch == 0x7f)
            out += ' ';
        else
            out += ch;
    }
    return out.trim().substring(0, maxLen);
}

juce::String sanitizeUrl(const juce::String& candidate) {
    const auto trimmed = candidate.trim();
    if (trimmed.isNotEmpty() && EditorBridge::isAllowedExternalUrl(trimmed))
        return trimmed;
    return juce::String(kDefaultReleasesUrl);
}

juce::StringArray sanitizeNotes(const juce::var& notesVar) {
    juce::StringArray notes;
    if (const auto* arr = notesVar.getArray()) {
        for (const auto& item : *arr) {
            if (!item.isString())
                continue;
            const auto clean = sanitizeSingleLine(item.toString(), 180);
            if (clean.isEmpty())
                continue;
            notes.add(clean);
            if (notes.size() >= 6)
                break;
        }
    }
    return notes;
}

const char* stateName(UpdateCheckState st) {
    switch (st) {
        case UpdateCheckState::Idle: return "idle";
        case UpdateCheckState::Checking: return "checking";
        case UpdateCheckState::UpToDate: return "upToDate";
        case UpdateCheckState::Available: return "available";
        case UpdateCheckState::Error: return "error";
    }
    return "idle";
}

} // namespace

std::optional<SemVer> parseSemVer(const juce::String& text) {
    auto s = text.trim();
    if (s.startsWithIgnoreCase("v"))
        s = s.substring(1);
    if (s.isEmpty() || s.length() > 64)
        return std::nullopt;

    const int plusIdx = s.indexOfChar('+');
    if (plusIdx >= 0) {
        if (s.substring(plusIdx + 1).isEmpty())
            return std::nullopt;
        s = s.substring(0, plusIdx);
    }

    juce::String core = s;
    juce::String pre;
    const int dashIdx = s.indexOfChar('-');
    if (dashIdx >= 0) {
        core = s.substring(0, dashIdx);
        pre = s.substring(dashIdx + 1);
        if (pre.isEmpty())
            return std::nullopt;
        const auto preParts = juce::StringArray::fromTokens(pre, ".", "");
        for (const auto& part : preParts) {
            if (!isValidPreIdentifier(part))
                return std::nullopt;
        }
    }

    const auto coreParts = juce::StringArray::fromTokens(core, ".", "");
    if (coreParts.size() != 3)
        return std::nullopt;
    int nums[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        const auto& p = coreParts[i];
        if (!isAsciiDigits(p) || p.length() > 9)
            return std::nullopt;
        if (p.length() > 1 && p[0] == '0')
            return std::nullopt;
        nums[i] = p.getIntValue();
    }

    SemVer out;
    out.major = nums[0];
    out.minor = nums[1];
    out.patch = nums[2];
    out.preRelease = pre;
    out.normalized = juce::String(out.major) + "." + juce::String(out.minor) + "." + juce::String(out.patch)
                   + (pre.isNotEmpty() ? "-" + pre : juce::String());
    return out;
}

bool isNewerVersion(const juce::String& candidate, const juce::String& current) {
    const auto cand = parseSemVer(candidate);
    const auto cur = parseSemVer(current);
    if (!cand || !cur)
        return false;
    if (cand->major != cur->major)
        return cand->major > cur->major;
    if (cand->minor != cur->minor)
        return cand->minor > cur->minor;
    if (cand->patch != cur->patch)
        return cand->patch > cur->patch;
    return comparePreRelease(cand->preRelease, cur->preRelease) > 0;
}

bool parseUpdateManifest(const juce::String& jsonText, UpdateManifest& out, juce::String& errorOut) {
    if ((int)jsonText.getNumBytesAsUTF8() > kUpdateMaxManifestBytes) {
        errorOut = "Update manifest exceeds size limit";
        return false;
    }
    juce::var parsed;
    if (juce::JSON::parse(jsonText, parsed).failed() || !parsed.isObject()) {
        errorOut = "Invalid update manifest JSON";
        return false;
    }
    const auto verVar = parsed.getProperty("version", {});
    if (!verVar.isString()) {
        errorOut = "Update manifest missing version";
        return false;
    }
    const auto parsedVer = parseSemVer(verVar.toString());
    if (!parsedVer || parsedVer->normalized.length() > 32) {
        errorOut = "Update manifest version is invalid";
        return false;
    }
    out.version = parsedVer->normalized;
    out.url = sanitizeUrl(parsed.getProperty("url", {}).toString());
    out.notes = sanitizeNotes(parsed.getProperty("notes", {}));
    errorOut.clear();
    return true;
}

juce::var updateStatusToEventJson(const UpdateStatus& s) {
    auto cur = s.currentVersion.trim();
    if (cur.startsWithIgnoreCase("v") && parseSemVer(cur).has_value())
        cur = cur.substring(1);
    cur = cur.substring(0, 32);
    if (cur.isEmpty())
        cur = "0.0.0";

    auto ev = obj({
        {"event", "status.update"},
        {"state", stateName(s.state)},
        {"currentVersion", cur}
    });
    auto* o = ev.getDynamicObject();
    if (s.latestVersion.isNotEmpty())
        o->setProperty("latestVersion", s.latestVersion.substring(0, 32));
    if (s.url.isNotEmpty() && EditorBridge::isAllowedExternalUrl(s.url))
        o->setProperty("url", s.url);
    if (s.notes.size() > 0) {
        juce::Array<juce::var> notesArr;
        for (int i = 0; i < s.notes.size() && i < 6; ++i) {
            const auto clean = sanitizeSingleLine(s.notes[i], 180);
            if (clean.isNotEmpty())
                notesArr.add(clean);
        }
        if (notesArr.size() > 0)
            o->setProperty("notes", notesArr);
    }
    if (s.checkedAtEpochS > 0)
        o->setProperty("checkedAtEpochS", (juce::int64)s.checkedAtEpochS);
    if (s.error.isNotEmpty())
        o->setProperty("error", sanitizeSingleLine(s.error, 160));
    return ev;
}

UpdateCheckerEngine::~UpdateCheckerEngine() {
    cancel.store(true, std::memory_order_release);
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lock(mutex);
        toJoin = std::move(worker);
    }
    if (toJoin.joinable())
        toJoin.join();
}

int64_t UpdateCheckerEngine::currentEpochS() const {
    if (clock)
        return clock();
    return (int64_t)(juce::Time::currentTimeMillis() / 1000);
}

UpdateFetchResult UpdateCheckerEngine::defaultHttpFetch(const juce::String& url, const std::atomic<bool>& cancelFlag) {
    if (cancelFlag.load(std::memory_order_acquire))
        return {false, {}, "Cancelled"};

    int statusCode = 0;
    const auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
        .withConnectionTimeoutMs(3000)
        .withNumRedirectsToFollow(3)
        .withExtraHeaders("Accept: application/json\r\n")
        .withStatusCode(&statusCode)
        .withProgressCallback([&cancelFlag](int, int) {
            return !cancelFlag.load(std::memory_order_acquire);
        });

    auto stream = juce::URL(url).createInputStream(options);
    if (cancelFlag.load(std::memory_order_acquire))
        return {false, {}, "Cancelled"};
    if (!stream)
        return {false, {}, "Could not reach update server"};
    if (statusCode != 0 && (statusCode < 200 || statusCode >= 300))
        return {false, {}, "Update server returned HTTP " + juce::String(statusCode)};

    juce::MemoryBlock mb;
    char buf[1024];
    while (!stream->isExhausted()) {
        if (cancelFlag.load(std::memory_order_acquire))
            return {false, {}, "Cancelled"};
        const int bytesRead = stream->read(buf, sizeof(buf));
        if (bytesRead <= 0)
            break;
        if ((int)mb.getSize() + bytesRead > kUpdateMaxManifestBytes)
            return {false, {}, "Update manifest exceeds size limit"};
        mb.append(buf, (size_t)bytesRead);
    }
    return {true, mb.toString(), {}};
}

void UpdateCheckerEngine::setCacheFile(const juce::File& file, const juce::String& currentVersion) {
    if (file == juce::File())
        return;
    std::lock_guard<std::mutex> lock(mutex);
    if (cacheLoaded && cacheFile == file)
        return;
    cacheFile = file;
    cacheLoaded = true;
    if (inFlight || !file.existsAsFile() || file.getSize() > kUpdateMaxManifestBytes)
        return;

    juce::var cached;
    if (juce::JSON::parse(file.loadFileAsString(), cached).failed() || !cached.isObject())
        return;
    const auto latestVar = cached.getProperty("latestVersion", {});
    const auto checkedVar = cached.getProperty("checkedAtEpochS", {});
    if (!latestVar.isString() || !(checkedVar.isInt() || checkedVar.isInt64()))
        return;
    const auto parsedVer = parseSemVer(latestVar.toString());
    const int64_t checkedAt = (int64_t)(juce::int64)checkedVar;
    if (!parsedVer || parsedVer->normalized.length() > 32 || checkedAt <= 0)
        return;

    state.currentVersion = currentVersion;
    state.latestVersion = parsedVer->normalized;
    state.url = sanitizeUrl(cached.getProperty("url", {}).toString());
    state.notes = sanitizeNotes(cached.getProperty("notes", {}));
    state.checkedAtEpochS = checkedAt;
    state.error.clear();
    state.state = isNewerVersion(state.latestVersion, currentVersion)
        ? UpdateCheckState::Available
        : UpdateCheckState::UpToDate;
    gen.fetch_add(1, std::memory_order_release);
}

void UpdateCheckerEngine::setFetcher(UpdateFetcher fn) {
    std::lock_guard<std::mutex> lock(mutex);
    fetcher = std::move(fn);
    customFetcher = (bool)fetcher;
}

void UpdateCheckerEngine::setClock(UpdateClock fn) {
    std::lock_guard<std::mutex> lock(mutex);
    clock = std::move(fn);
}

void UpdateCheckerEngine::setManifestUrl(const juce::String& url) {
    std::lock_guard<std::mutex> lock(mutex);
    manifestUrl = url.trim().isNotEmpty() ? url.trim() : juce::String(kDefaultUpdateManifestUrl);
}

bool UpdateCheckerEngine::requestCheck(const juce::String& currentVersion, bool force) {
    if (!customFetcher && juce::SystemStats::getEnvironmentVariable("VERB_NO_UPDATE_CHECK", {}).trim() == "1") {
        if (force) {
            std::lock_guard<std::mutex> lock(mutex);
            state.currentVersion = currentVersion;
            state.state = UpdateCheckState::Error;
            state.error = "Update checks are disabled (VERB_NO_UPDATE_CHECK=1)";
            gen.fetch_add(1, std::memory_order_release);
        }
        return false;
    }

    std::thread prevWorker;
    UpdateStatus previousState;
    juce::String targetUrl;
    UpdateFetcher activeFetcher;
    int64_t startedAt = 0;

    {
        std::lock_guard<std::mutex> lock(mutex);
        if (inFlight)
            return false;

        startedAt = currentEpochS();
        if (!force) {
            if (state.checkedAtEpochS > 0
                && startedAt >= state.checkedAtEpochS
                && (startedAt - state.checkedAtEpochS) < kUpdateCacheTtlSeconds) {
                return false;
            }
            if (autoFailedAtEpochS > 0
                && startedAt >= autoFailedAtEpochS
                && (startedAt - autoFailedAtEpochS) < kUpdateAutoRetryCooldownSeconds) {
                return false;
            }
        } else {
            if (lastManualStartEpochS > 0
                && startedAt >= lastManualStartEpochS
                && (startedAt - lastManualStartEpochS) < kUpdateManualCooldownSeconds) {
                return false;
            }
            lastManualStartEpochS = startedAt;
        }

        prevWorker = std::move(worker);
        inFlight = true;
        cancel.store(false, std::memory_order_release);
        previousState = state;
        targetUrl = manifestUrl;
        activeFetcher = fetcher;

        state.currentVersion = currentVersion;
        state.state = UpdateCheckState::Checking;
        state.error.clear();
        gen.fetch_add(1, std::memory_order_release);
    }

    if (prevWorker.joinable())
        prevWorker.join();

    std::thread nextWorker([this, targetUrl, activeFetcher = std::move(activeFetcher), currentVersion, force, startedAt, previousState]() mutable {
        const auto fetchRes = activeFetcher
            ? activeFetcher(targetUrl, cancel)
            : defaultHttpFetch(targetUrl, cancel);

        UpdateManifest manifest;
        juce::String parseErr;
        const bool ok = !cancel.load(std::memory_order_acquire)
                     && fetchRes.ok
                     && parseUpdateManifest(fetchRes.body, manifest, parseErr);
        const juce::String failureMessage = !fetchRes.ok
            ? (fetchRes.error.isNotEmpty() ? fetchRes.error : juce::String("Update check failed"))
            : parseErr;

        juce::File fileToWrite;
        juce::String jsonToWrite;

        {
            std::lock_guard<std::mutex> lock(mutex);
            if (cancel.load(std::memory_order_acquire)) {
                state = previousState;
                inFlight = false;
                return;
            }

            if (!ok) {
                if (!force) {
                    state = previousState;
                    autoFailedAtEpochS = startedAt;
                } else {
                    state.currentVersion = currentVersion;
                    state.state = UpdateCheckState::Error;
                    state.error = sanitizeSingleLine(failureMessage, 160);
                }
            } else {
                autoFailedAtEpochS = 0;
                state.currentVersion = currentVersion;
                state.checkedAtEpochS = startedAt;
                state.latestVersion = manifest.version;
                state.url = manifest.url;
                state.notes = manifest.notes;
                state.error.clear();
                state.state = isNewerVersion(manifest.version, currentVersion)
                    ? UpdateCheckState::Available
                    : UpdateCheckState::UpToDate;

                if (cacheFile != juce::File()) {
                    fileToWrite = cacheFile;
                    juce::Array<juce::var> notesArr;
                    for (const auto& n : manifest.notes)
                        notesArr.add(n);
                    auto cacheObj = obj({
                        {"latestVersion", manifest.version},
                        {"url", manifest.url},
                        {"notes", notesArr},
                        {"checkedAtEpochS", (juce::int64)startedAt}
                    });
                    jsonToWrite = juce::JSON::toString(cacheObj, true);
                }
            }

            inFlight = false;
            gen.fetch_add(1, std::memory_order_release);
        }

        if (fileToWrite != juce::File() && jsonToWrite.isNotEmpty()) {
            fileToWrite.getParentDirectory().createDirectory();
            fileToWrite.replaceWithText(jsonToWrite);
        }
    });

    {
        std::lock_guard<std::mutex> lock(mutex);
        worker = std::move(nextWorker);
    }
    return true;
}

UpdateStatus UpdateCheckerEngine::status(const juce::String& currentVersion) const {
    std::lock_guard<std::mutex> lock(mutex);
    auto copy = state;
    copy.currentVersion = currentVersion;
    if ((copy.state == UpdateCheckState::Available || copy.state == UpdateCheckState::UpToDate)
        && copy.latestVersion.isNotEmpty()) {
        copy.state = isNewerVersion(copy.latestVersion, currentVersion)
            ? UpdateCheckState::Available
            : UpdateCheckState::UpToDate;
    }
    return copy;
}

bool UpdateCheckerEngine::isInFlight() const {
    std::lock_guard<std::mutex> lock(mutex);
    return inFlight;
}

} // namespace verbweb
