// R080-D5: see phase_timers.hpp. Compiled only into verbcore_phase.
#include "phase_timers.hpp"

#include <atomic>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <intrin.h>
#include <chrono>
#include <thread>
#else
#include <ctime>
#endif
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#include <xmmintrin.h>
#define VERB_PHASE_X86 1
#endif

namespace verb::phase {
namespace {

constexpr const char* kNames[Count] = {
    "other", "start.accept", "start.motionBegin", "start.stateControl", "start.pose", "start.motion.old",
    "start.motion.new", "start.earlySolve", "input", "input.new", "early+mix", "endPeriod", "slice.old",
    "slice.new", "block.fft", "block.fft.new", "key.mac.old", "key.mac.new", "key.eq.old", "key.eq.new",
    "block.mix", "block.finish"};
static_assert(sizeof(kNames) / sizeof(kNames[0]) == Count, "a name for every phase");
constexpr const char* kEventNames[EventCount] = {
    "eq.window.ifft", "eq.window.zeroInput", "eq.window.skipped", "lane.fft", "lane.fft.skipped"};
static_assert(sizeof(kEventNames) / sizeof(kEventNames[0]) == EventCount, "a name for every event");

bool fromEnvironment() noexcept {
    const char* value = std::getenv("VERB_PHASE_TIMERS");
    return value && *value && std::strcmp(value, "0") != 0;
}

const bool gEnabled = fromEnvironment();
thread_local Block gLast{};

} // namespace

const char* name(int id) noexcept { return id >= 0 && id < Count ? kNames[id] : "?"; }

const char* eventName(int id) noexcept { return id >= 0 && id < EventCount ? kEventNames[id] : "?"; }

bool enabled() noexcept { return gEnabled; }

std::uint64_t now() noexcept {
#ifdef _WIN32
    ULONG64 cycles = 0;
    QueryThreadCycleTime(GetCurrentThread(), &cycles);
    return (std::uint64_t)cycles;
#else
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return (std::uint64_t)ts.tv_sec * 1000000000ull + (std::uint64_t)ts.tv_nsec;
#endif
}

double microsPerTick() noexcept {
#ifdef _WIN32
    // QueryThreadCycleTime counts invariant-TSC ticks (the same calibration as threadCpuMicros in the AmbiX test).
    static const double value = [] {
        LARGE_INTEGER f{}, a{}, b{};
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        const unsigned long long t0 = __rdtsc();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        QueryPerformanceCounter(&b);
        const unsigned long long t1 = __rdtsc();
        const double micros = 1.e6 * (double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart;
        return micros / (double)(t1 - t0);
    }();
    return value;
#else
    return 1.e-3;
#endif
}

std::uint64_t fpControl() noexcept {
#if defined(VERB_PHASE_X86)
    return _mm_getcsr();
#elif defined(__aarch64__)
    std::uint64_t value = 0;
    asm volatile("mrs %0, fpcr" : "=r"(value));
    return value;
#else
    return 0;
#endif
}

void publish(const Block& block) noexcept { gLast = block; }

const Block& last() noexcept { return gLast; }

} // namespace verb::phase
