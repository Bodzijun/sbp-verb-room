#pragma once
// R080-D5: diagnostic phase timers of the audio thread. They exist only in an engine compiled with
// VERB_PHASE_TIMERS=1 (the verbcore_phase library that motion_multiroom_test links); verbcore and the plug-in are
// built without them, and there every hook in rt_engine.cpp expands to nothing. Even when compiled in they stay idle
// unless the environment variable VERB_PHASE_TIMERS is set to a value other than "0".
//
// While enabled, each Engine::process() call charges the thread CPU time between consecutive hooks to the phase that
// was current, so the phases of one call add up to the call (exclusive accounting, no nesting). The result of the last
// call on a thread is kept in a thread-local Block (no allocation, no lock) and read back with last().
#include <cstdint>

namespace verb::phase {

enum Id : int {
    Other,              // process() outside the phases below
    StartAccept,        // startPeriod: Eco sync, Freeze bank copy, new World accepted
    StartMotionBegin,   // motionBeginPeriod: a new Motion bank (generation) accepted, handover set up
    StartStateControl,  // scene-state and Motion key weights of the period
    StartPose,          // listener/source poses, jump detection
    StartMotionOld,     // motionPeriod: gains/fields of the active (outgoing) bank
    StartMotionNew,     // motionPeriod: gains/fields of the incoming bank
    StartEarlySolve,    // early reflections solve, diffraction jobs, portals
    Input,              // band split, late-field feed, key feeds of the active bank
    InputNew,           // key feeds of the incoming bank
    Early,              // portals, taps, diffusion, Creative/Freeze/wet mix, output
    EndPeriod,          // endPeriod
    SliceOld,           // tail slices q0..q2 (pre-accumulation MAC), active bank or base
    SliceNew,           // tail slices q0..q2, incoming bank
    BlockFft,           // tail block: input spectra (FDL heads) and the lanes of the active bank
    BlockFftNew,        // tail block: lanes of the incoming bank
    KeyMacOld,          // tail block: key render MAC (remaining partitions), active bank
    KeyMacNew,          // tail block: key render MAC, incoming bank
    KeyEqOld,           // tail block: EQ windows IFFT + band EQ (inverse), active bank
    KeyEqNew,           // tail block: EQ windows IFFT + band EQ, incoming bank
    BlockMix,           // tail block: blends, handover bookkeeping (promoteFresh), other convolution paths
    BlockFinish,        // tail block: state/Motion finish (handover completion), tail ring
    Count
};

// Work counters (no clock read): tell more work from slower work when a phase costs more.
enum Event : int {
    EqWindowIfft,       // eqApplyBank: window inverted (IFFT) and filtered
    EqWindowZeroInput,  // eqApplyBank: zero spectrum, filter run on zeros (nonzero memories)
    EqWindowSkipped,    // eqApplyBank: zero spectrum and memories, window skipped
    LaneFft,            // key lane spectrum computed (appendMotionStateHistory)
    LaneFftSkipped,     // key lane block silent, FFT skipped
    EventCount
};

struct Block {
    std::uint64_t ticks[Count];   // thread CPU per phase, in clock ticks (see microsPerTick)
    std::uint32_t calls[Count];   // times a phase was entered
    std::uint32_t events[EventCount];
    std::uint64_t total;          // sum of ticks
    std::uint32_t reads;          // clock reads during the call
    std::uint64_t fpControl;      // MXCSR (x86) or FPCR (AArch64) at the start of the call, 0 elsewhere
};

const char* name(int id) noexcept;
const char* eventName(int id) noexcept;
bool enabled() noexcept;                // from VERB_PHASE_TIMERS, read once
std::uint64_t now() noexcept;           // thread CPU clock: Windows thread cycles, elsewhere nanoseconds
double microsPerTick() noexcept;        // calibrated on first use (Windows: 50 ms; never call it on the audio thread)
std::uint64_t fpControl() noexcept;
void publish(const Block& block) noexcept;
const Block& last() noexcept;           // last published Block of the calling thread

} // namespace verb::phase
