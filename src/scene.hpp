// Scene description: 2.5D room (vertical wall segments + constant height), materials, sources, receivers.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include "directivity.hpp"

namespace verb {

constexpr double kPi = 3.14159265358979323846;
constexpr int NB = 7;  // octave bands 125 Hz .. 8 kHz
constexpr double kBandHz[NB] = {125, 250, 500, 1000, 2000, 4000, 8000};

struct Vec3 {
    double x = 0, y = 0, z = 0;
};
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, double k) { return {a.x * k, a.y * k, a.z * k}; }
inline double dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double norm(Vec3 a) { return std::sqrt(dot(a, a)); }
inline Vec3 unit(Vec3 a) {
    double n = norm(a);
    return n > 0 ? a * (1.0 / n) : a;
}

struct Material {
    std::string name;
    std::array<double, NB> alpha{};  // energy absorption per octave band
    std::array<double, NB> tau{};    // energy transmission per octave band (0 = opaque, 1 = open); alpha+tau <= 1
    double scatter = 0.05;           // share of reflected energy that is diffuse (at 125 Hz)
    double scatterHf = -1;           // same at 8 kHz; <0: constant. Real surfaces scatter more at high frequencies.
    int cls = 10;                    // surface class (see surfaceClasses()); only used for colouring and grouping, 10 = custom
};

// Scattering coefficient of band b: interpolated over the octave index (= log frequency) between LF and HF.
inline double scatterAt(const Material& m, int b) {
    if (m.scatterHf < 0) return m.scatter;
    return m.scatter + (m.scatterHf - m.scatter) * ((double)b / (double)(NB - 1));
}

// Reflected energy share of band b: what is neither absorbed nor transmitted.
inline double reflEnergy(const Material& m, int b) { return std::max(0.0, 1.0 - m.alpha[b] - m.tau[b]); }

inline double tlToTau(double tlDb) { return std::pow(10.0, -std::max(0.0, tlDb) / 10.0); }
inline double tauToTl(double tau) { return tau <= 1e-12 ? 99.0 : std::min(99.0, -10.0 * std::log10(tau)); }

// Surface classes: group the presets, and give every class its own colour on the map.
enum SurfClass { SC_Masonry = 0, SC_Glass, SC_Wood, SC_Partition, SC_Fabric, SC_Absorber, SC_Metal, SC_Opening, SC_Outdoor, SC_Furniture, SC_Custom, SC_Count };
struct ClassDef {
    const char* name;
    unsigned argb;
};
inline const std::vector<ClassDef>& surfaceClasses() {
    static const std::vector<ClassDef> c = {
        {"Hard shell (masonry, stone)", 0xffd9b38c}, {"Glass", 0xff6fd3ff},          {"Wood", 0xffc88a4a},
        {"Light partition", 0xffb9b9e0},             {"Soft fabric / carpet", 0xffb77bd6}, {"Absorber / treatment", 0xff6fe08a},
        {"Metal", 0xff9fb4c7},                       {"Opening / screen", 0xffffffff}, {"Outdoor / ground", 0xffa8c64f},
        {"Furniture / objects", 0xfff08bb4},         {"Custom", 0xffe8e8e8}};
    return c;
}

// Built-in surface library: typical octave-band absorption (125 Hz .. 8 kHz), transmission loss in dB (99 =
// opaque), scattering at LF/HF. Values are textbook-style approximations: a starting point to tune from.
inline const std::vector<Material>& surfacePresets() {
    static const std::vector<Material> p = [] {
        auto mk = [](const char* n, int cls, std::array<double, NB> a, std::array<double, NB> tl, double s0, double s1) {
            Material m;
            m.name = n; m.cls = cls; m.alpha = a; m.scatter = s0; m.scatterHf = s1;
            for (int b = 0; b < NB; ++b) {
                m.tau[b] = tl[(size_t)b] >= 90 ? 0.0 : tlToTau(tl[(size_t)b]);
                if (m.alpha[b] + m.tau[b] > 1.0) m.alpha[b] = 1.0 - m.tau[b];
            }
            return m;
        };
        const double X = 99;  // opaque
        const std::array<double, NB> OP = {X, X, X, X, X, X, X};
        std::vector<Material> v;
        // -- keep the first three (Concrete, Brick, Plaster) where they are: code refers to them by position --
        v.push_back(mk("Concrete",           SC_Masonry, {.01, .01, .02, .02, .02, .03, .04}, OP, .05, .30));
        v.push_back(mk("Brick",              SC_Masonry, {.03, .03, .03, .04, .05, .07, .07}, OP, .10, .50));
        v.push_back(mk("Plaster",            SC_Masonry, {.02, .03, .04, .05, .06, .07, .08}, OP, .05, .40));
        v.push_back(mk("Stone_marble",       SC_Masonry, {.01, .01, .01, .02, .02, .02, .03}, OP, .02, .15));
        v.push_back(mk("Ceramic_tiles",      SC_Masonry, {.01, .01, .01, .01, .02, .02, .02}, OP, .02, .10));
        v.push_back(mk("Rough_rock",         SC_Masonry, {.02, .03, .03, .04, .05, .05, .06}, OP, .30, .80));
        v.push_back(mk("Glass_window",       SC_Glass,   {.18, .06, .04, .03, .02, .02, .02}, {10, 13, 16, 19, 22, 24, 25}, .02, .05));
        v.push_back(mk("Double_glazing",     SC_Glass,   {.15, .05, .03, .03, .02, .02, .02}, {18, 22, 26, 30, 33, 36, 38}, .02, .05));
        v.push_back(mk("Thin_acrylic",       SC_Glass,   {.10, .06, .04, .03, .03, .03, .03}, {6, 8, 10, 12, 14, 15, 15}, .02, .06));
        v.push_back(mk("Wood_panel",         SC_Wood,    {.15, .11, .10, .07, .06, .07, .07}, {14, 17, 20, 23, 26, 28, 30}, .10, .40));
        v.push_back(mk("Parquet_floor",      SC_Wood,    {.15, .11, .10, .07, .06, .07, .07}, OP, .05, .30));
        v.push_back(mk("Wooden_door",        SC_Wood,    {.14, .10, .06, .08, .10, .10, .10}, {12, 15, 17, 19, 21, 22, 22}, .10, .30));
        v.push_back(mk("Plywood_thin",       SC_Wood,    {.28, .22, .17, .09, .10, .11, .11}, {8, 10, 12, 14, 16, 18, 18}, .10, .35));
        v.push_back(mk("Drywall_partition",  SC_Partition, {.15, .10, .06, .05, .05, .06, .08}, {15, 18, 22, 26, 30, 33, 35}, .05, .40));
        v.push_back(mk("Double_drywall",     SC_Partition, {.15, .10, .06, .05, .05, .06, .08}, {24, 28, 32, 37, 41, 44, 46}, .05, .40));
        v.push_back(mk("Light_screen",       SC_Partition, {.10, .12, .15, .15, .15, .15, .15}, {4, 6, 8, 9, 10, 11, 11}, .10, .50));
        v.push_back(mk("Thin_curtain",       SC_Fabric,  {.03, .04, .11, .17, .24, .35, .35}, {2, 2.5, 3, 3.5, 4, 4, 4}, .15, .50));
        v.push_back(mk("Heavy_curtain",      SC_Fabric,  {.10, .30, .55, .70, .75, .75, .70}, {3, 4.5, 6, 7.5, 8.5, 8.5, 8.5}, .20, .60));
        v.push_back(mk("Velvet_drapes",      SC_Fabric,  {.14, .35, .55, .72, .70, .65, .60}, {6, 8, 10, 12, 13, 13, 13}, .20, .60));
        v.push_back(mk("Carpet_thin",        SC_Fabric,  {.02, .03, .05, .10, .30, .50, .60}, OP, .15, .50));
        v.push_back(mk("Carpet",             SC_Fabric,  {.05, .10, .25, .45, .65, .70, .70}, OP, .20, .60));
        v.push_back(mk("Upholstery_sofa",    SC_Fabric,  {.20, .35, .45, .55, .60, .60, .55}, OP, .40, .80));
        v.push_back(mk("Audience_seated",    SC_Fabric,  {.30, .45, .60, .75, .85, .85, .80}, {3, 4, 5, 6, 7, 7, 7}, .50, .80));
        v.push_back(mk("Acoustic_panel",     SC_Absorber, {.20, .55, .90, .95, .95, .95, .90}, OP, .10, .30));
        v.push_back(mk("Mineral_wool_100mm", SC_Absorber, {.35, .80, .98, .99, .98, .96, .94}, OP, .05, .20));
        v.push_back(mk("Foam_50mm",          SC_Absorber, {.08, .20, .55, .85, .95, .95, .90}, OP, .05, .20));
        v.push_back(mk("Bass_trap",          SC_Absorber, {.85, .95, .75, .45, .30, .25, .20}, OP, .10, .30));
        v.push_back(mk("Ceiling_tiles",      SC_Absorber, {.10, .30, .55, .70, .75, .75, .70}, OP, .10, .50));
        v.push_back(mk("Diffuser",           SC_Absorber, {.10, .15, .20, .25, .20, .15, .15}, OP, .30, .90));
        v.push_back(mk("Absorber",           SC_Absorber, {1, 1, 1, 1, 1, 1, 1}, OP, .00, .00));
        v.push_back(mk("Metal",              SC_Metal,   {.01, .01, .02, .02, .03, .03, .03}, OP, .02, .10));
        v.push_back(mk("Metal_door",         SC_Metal,   {.02, .02, .03, .03, .04, .04, .04}, {20, 24, 28, 32, 35, 37, 38}, .02, .10));
        v.push_back(mk("Open",               SC_Opening, {0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0}, .00, .00));  // doorway / opening
        v.push_back(mk("Mesh_screen",        SC_Opening, {.02, .02, .03, .04, .05, .06, .06}, {.5, .5, .7, 1, 1.5, 2, 2.5}, .10, .50));
        v.push_back(mk("Fence_railing",      SC_Opening, {.02, .02, .02, .03, .03, .04, .04}, {.3, .3, .4, .5, .6, .8, 1}, .20, .60));
        v.push_back(mk("Grass",              SC_Outdoor, {.11, .26, .60, .69, .92, .99, .99}, OP, .20, .60));
        v.push_back(mk("Soil",               SC_Outdoor, {.15, .25, .40, .55, .60, .60, .60}, OP, .20, .50));
        v.push_back(mk("Asphalt",            SC_Outdoor, {.02, .03, .03, .03, .04, .05, .05}, OP, .05, .20));
        v.push_back(mk("Hedge_foliage",      SC_Outdoor, {.08, .15, .30, .45, .60, .70, .75}, {2, 2.5, 3, 4, 5, 6, 7}, .50, .90));
        v.push_back(mk("Snow",               SC_Outdoor, {.45, .75, .90, .95, .95, .95, .95}, OP, .10, .30));
        v.push_back(mk("Water",              SC_Outdoor, {.01, .01, .01, .02, .02, .03, .04}, OP, .02, .15));
        v.push_back(mk("Bookshelf",          SC_Furniture, {.30, .40, .35, .30, .30, .30, .30}, {10, 12, 14, 16, 18, 20, 20}, .50, .90));
        v.push_back(mk("Table_desk",         SC_Furniture, {.10, .07, .05, .04, .04, .04, .05}, {10, 12, 14, 16, 18, 20, 22}, .30, .70));
        v.push_back(mk("Wardrobe_cabinet",   SC_Furniture, {.25, .20, .15, .12, .10, .10, .10}, {14, 16, 18, 20, 22, 24, 24}, .30, .70));
        v.push_back(mk("Plants",             SC_Furniture, {.08, .12, .20, .30, .40, .45, .45}, {3, 3, 4, 4, 5, 5, 5}, .60, .90));
        v.push_back(mk("Furniture_clutter",  SC_Furniture, {.20, .25, .30, .35, .35, .35, .35}, {4, 5, 6, 7, 8, 9, 9}, .50, .90));
        v.push_back(mk("Tree_bark",          SC_Outdoor,   {.60, .48, .22, .16, .20, .32, .44}, OP, .45, .90));
        v.push_back(mk("Curtain_heavy_wall", SC_Fabric,    {.35, .55, .72, .80, .82, .80, .75}, OP, .20, .60));
        v.push_back(mk("Curtain_light_wall", SC_Fabric,    {.15, .25, .35, .42, .46, .48, .45}, OP, .15, .50));
        return v;
    }();
    return p;
}

inline int presetIndexByName(const std::string& n) {
    const auto& p = surfacePresets();
    for (size_t i = 0; i < p.size(); ++i)
        if (p[i].name == n) return (int)i;
    return -1;
}
inline const Material& presetByName(const std::string& n) {
    const int i = presetIndexByName(n);
    return surfacePresets()[(size_t)(i < 0 ? 0 : i)];
}

// Editor metadata only: visibility/locking never remove acoustic surfaces from the model.
struct SurfaceTag {
    std::string name, group;
    bool hidden = false, locked = false;
};

struct Wall {  // vertical rectangle over the 2D segment a-b, from z0 up to z1 (default: floor to ceiling)
    double ax, ay, bx, by;
    int mat;
    double z0 = 0;    // bottom edge, metres above the floor
    double z1 = 1e9;  // top edge; >= the ceiling height means a full-height wall
    SurfaceTag editor;
};

// A region of the floor or the ceiling with its own material (a carpet here, tiles there, a suspended ceiling over part of
// the room). Where zones overlap the later one wins; outside every zone the plain floorMat/ceilMat applies. A ceiling
// zone with mat < 0 is an opening (skylight, void).
struct Zone {
    std::vector<std::pair<double, double>> poly;  // x, y vertices, at least 3
    int mat = 0;
    // z < 0: a material patch of the plain floor / ceiling. z >= 0: a horizontal plate at that height (a lowered
    // ceiling such as a bonnet, a raised platform, a mezzanine): it reflects from both sides and, if its material lets
    // sound through (transmission loss), passes some of it. Plates are separate surfaces for the reflection tree.
    double z = -1;
    SurfaceTag editor;
};
constexpr int kMaxPlates = 8;

struct Transducer {  // source or receiver
    std::string name;
    Vec3 pos;
    double azimuthDeg = 0;  // counter-clockwise from +x
    double elevationDeg = 0;  // above the horizontal plane (microphones of height channels)
    double pattern = 0;     // 0 omni, 0.5 cardioid, 1 figure-8 (at 125 Hz when patternHf is set)
    double patternHf = -1;  // pattern at 8 kHz, interpolated over the octave bands; < 0: the same at all frequencies (head shadow grows with frequency)
    double gainDb = 0;
    int shIndex = -1;       // >= 0: Ambisonic receiver, real SN3D spherical harmonic with this ACN index (0..15); replaces pattern/axis (azimuthDeg only rotates it)
    std::string instrument;  // empty or "none" => scalar pattern; otherwise built-in id or "custom"
    double instrumentAmount = 1.0;  // 0 = omnidirectional, 1 = full directivity profile (power-preserving blend)
    double aimAzDeg = 0.0, aimElDeg = 0.0, aimRollDeg = 0.0;  // per-source profile orientation correction (profile frame)
    const DirectivityProfile* directivityView = nullptr; // borrowed only during an audio control period
    const DirectivityProfile* profile() const noexcept { return directivityView ? directivityView : directivity.get(); }
    std::shared_ptr<const DirectivityProfile> directivity;  // resolved multi-band SH profile (nullptr => scalar pattern)
};

// "Fullness" of the space: seeded random short wall segments (furniture, objects) that are only half obstacles:
// each absorbs a little, lets part of the sound through (random transmission loss in [tlMin, tlMax] dB) and
// scatters strongly. They make the early field and the tail less like the response of an empty box.
struct ClutterCfg {
    int count = 0;           // 0 = off
    double minLen = 0.4, maxLen = 1.6;  // segment length, metres
    double tlMin = 2.0, tlMax = 10.0;   // transmission loss range, dB
    double hMin = 0.5, hMax = 1.8;      // height of the objects above the floor, metres (sound passes over them)
    double minDist = 0.5;    // keep clear of sources and receivers
    int seed = 1;
    std::string material;    // empty or "Furniture_clutter" = default furniture clutter
};

// Echo portals (0.6 P1): a designer-placed aperture (treeline, ridge, building face) that returns a delayed, diffused,
// multi-tap echo of the sources to the listener. They are not acoustic surfaces: they never touch the traced world, so
// editing them never re-traces the tail. Written as `#@verbroom-editor-v2 portal ...` lines (only when there are any).
constexpr int kMaxPortals = 8;
constexpr int kMaxPortalId = 999999999;
// 0.6.1 FX portal: a portal is a chain of effect modules (Echo, Dispersion; Pitch / Reverse may follow). Every module
// has its own Enabled switch and its place in `order` (a permutation of all module ids); the engine runs the enabled ones
// in that order between the sources and the aperture. The geometry (position, Width, Facing, Level, the physical travel
// source -> portal -> receiver and the spatialisation at the receivers) is not a module: with every module off a portal
// is one clean arrival. A plain Echo portal (Echo on, Dispersion at its defaults, default order) is written exactly like
// in 0.6.0; any other portal keeps the type token `echo` and adds `echoOn= dispOn= dispLen= dispCentre= dispWidth=
// dispDir= dispBuild= order=`, so 0.6.0 and older builds (which drop a line with an unknown type but ignore unknown keys)
// open it as a plain Echo portal. The unreleased R061-D1 keys `kind=dispersive disp= dispHz= dispDir=` are still read.
enum class PortalModule : int { Echo = 0, Dispersion = 1 };
constexpr int kPortalModules = 2;
using PortalOrder = std::array<PortalModule, kPortalModules>;
constexpr PortalOrder kDefaultPortalOrder{PortalModule::Echo, PortalModule::Dispersion};
inline const char* portalModuleName(PortalModule m) { return m == PortalModule::Dispersion ? "dispersion" : "echo"; }
inline bool portalModuleFromName(const std::string& n, PortalModule& m) {
    if (n == "echo") { m = PortalModule::Echo; return true; }
    if (n == "dispersion") { m = PortalModule::Dispersion; return true; }
    return false;
}
// Any list of module ids -> a permutation: the first occurrence of every known id in the given order, then the missing
// ones in the default order (an empty, partial, duplicated or unknown list never fails).
inline PortalOrder sanitizePortalOrder(const std::vector<int>& ids) {
    PortalOrder o{};
    bool used[kPortalModules] = {};
    int n = 0;
    for (int id : ids)
        if (id >= 0 && id < kPortalModules && !used[id]) { used[id] = true; o[(size_t)n++] = (PortalModule)id; }
    for (PortalModule m : kDefaultPortalOrder)
        if (!used[(int)m]) { used[(int)m] = true; o[(size_t)n++] = m; }
    return o;
}
inline int portalModuleIndex(const PortalOrder& o, PortalModule m) {
    for (int i = 0; i < kPortalModules; ++i) if (o[(size_t)i] == m) return i;
    return -1;
}
// Dispersion module: an all-pass chirp (src/dispersion.hpp). Frequency is the centre of the swept band, Width its span in
// octaves (centre * 2^(-W/2) .. centre * 2^(+W/2), clamped to 40 Hz .. 0.45 fs); Length is the chirp time from the first
// to the last arriving edge of the band (capped by the section budget); Direction is where the pitch goes in time (Down:
// the top of the band arrives first, Up: the bottom). Build-up puts the cascade inside the Echo feedback loop (each repeat
// chirps once more); it only acts while Echo is on too.
constexpr double kDispLengthMaxMs = 100.0;
constexpr double kDispCentreMinHz = 100.0, kDispCentreMaxHz = 8000.0;
constexpr double kDispWidthMinOct = 0.5, kDispWidthMaxOct = 6.0;
enum class DispersionDirection : int { Down = 0, Up = 1 };
struct DispersionParams {
    bool enabled = false;
    double lengthMs = 15.0;    // 0..kDispLengthMaxMs; 0 = transparent (bit for bit as without the module)
    double centreHz = 1000.0;  // 100..8000, log scale
    double widthOct = 3.0;     // 0.5..6
    DispersionDirection direction = DispersionDirection::Down;
    bool buildUp = false;
};
inline bool operator==(const DispersionParams& a, const DispersionParams& b) {
    return a.enabled == b.enabled && a.lengthMs == b.lengthMs && a.centreHz == b.centreHz && a.widthOct == b.widthOct
        && a.direction == b.direction && a.buildUp == b.buildUp;
}
inline bool operator!=(const DispersionParams& a, const DispersionParams& b) { return !(a == b); }
inline const char* dispersionDirectionName(DispersionDirection d) { return d == DispersionDirection::Up ? "up" : "down"; }
// R061-D1 test scenes (never released): `kind=dispersive disp=<amount 0..1> dispHz=<corner> dispDir=` was an Echo with the
// cascade in its loop sweeping 3 octaves that END at the corner (Down: corner..corner*8, Up: corner/8..corner), 30 ms at
// amount 1. Same sound in the module model: Echo on, Dispersion on, Build-up on, Width 3, Length 30 * amount and the
// centre 1.5 octaves above (Down) / below (Up) the corner (clamped to the Frequency range).
inline DispersionParams dispersionFromD1(double amount, double cornerHz, DispersionDirection dir) {
    DispersionParams d;
    d.enabled = true;
    d.buildUp = true;
    d.widthOct = 3.0;
    d.direction = dir;
    const double a = std::isfinite(amount) ? std::min(std::max(amount, 0.0), 1.0) : 0.5;
    d.lengthMs = 30.0 * a;
    const double fc = std::isfinite(cornerHz) ? std::min(std::max(cornerHz, 100.0), 8000.0) : 1000.0;
    const double c = dir == DispersionDirection::Up ? fc / 2.8284271247461903 : fc * 2.8284271247461903;
    d.centreHz = std::min(std::max(c, kDispCentreMinHz), kDispCentreMaxHz);
    return d;
}
enum class EchoDelayMode : int { Distance = 0, Time = 1 };
struct EchoPortalParams {
    bool enabled = true;      // 0.6.1 FX portal: Echo off = no delay, repeats, taps, diffusion, damping or wind at all
    EchoDelayMode delayMode = EchoDelayMode::Distance;
    double delayMs = 70.0;    // 0..1500; Time: the echo time itself (>= 20 ms), Distance: virtual depth on top of the travel time
    double feedback = 0.34;   // 0..0.85
    int taps = 5;             // 1..8
    double diffusion = 0.60, damping = 0.58, spread = 0.65, modDepth = 0.20;  // 0..1
};
inline bool operator==(const EchoPortalParams& a, const EchoPortalParams& b) {
    return a.enabled == b.enabled && a.delayMode == b.delayMode && a.delayMs == b.delayMs && a.feedback == b.feedback && a.taps == b.taps && a.diffusion == b.diffusion
        && a.damping == b.damping && a.spread == b.spread && a.modDepth == b.modDepth;
}
inline bool operator!=(const EchoPortalParams& a, const EchoPortalParams& b) { return !(a == b); }
struct Portal {
    int id = 1;                       // >= 1, unique within the scene
    std::string name = "Echo portal";  // <= 64 bytes, single line (new portals from the editor are named "FX portal")
    bool enabled = true;
    Vec3 pos{0.0, 0.0, 2.0};          // centre of the aperture; x, y in [-200, 200], z in [0, 30]
    double azimuthDeg = -90.0;        // facing direction (aperture normal), counter-clockwise from +x
    double widthM = 8.0;              // 0.5..40
    double levelDb = -3.0;            // -36..12
    EchoPortalParams echo;
    DispersionParams disp;
    PortalOrder order = kDefaultPortalOrder;  // processing order of the modules
};
inline bool operator==(const Portal& a, const Portal& b) {
    return a.id == b.id && a.name == b.name && a.enabled == b.enabled && a.pos.x == b.pos.x && a.pos.y == b.pos.y
        && a.pos.z == b.pos.z && a.azimuthDeg == b.azimuthDeg && a.widthM == b.widthM && a.levelDb == b.levelDb && a.echo == b.echo && a.disp == b.disp && a.order == b.order;
}
inline bool operator!=(const Portal& a, const Portal& b) { return !(a == b); }
// A portal written exactly like in 0.6.0 (no module keys): Echo on, Dispersion untouched, default order.
inline bool portalIsPlainEcho(const Portal& p) { return p.echo.enabled && p.disp == DispersionParams{} && p.order == kDefaultPortalOrder; }
inline const char* echoDelayModeName(EchoDelayMode m) { return m == EchoDelayMode::Time ? "time" : "distance"; }
inline double wrapPortalAzimuth(double a) {  // (-180, 180]
    a = std::remainder(a, 360.0);
    if (a <= -180.0) a += 360.0;
    return a;
}
inline std::string sanitizePortalName(std::string n) {
    n.erase(std::remove_if(n.begin(), n.end(), [](char ch) { return ch == '\r' || ch == '\n' || ch == '\t'; }), n.end());
    if (n.size() > 64) {
        size_t cut = 64;
        while (cut > 0 && ((unsigned char)n[cut] & 0xC0) == 0x80) --cut;  // never split a UTF-8 sequence
        n.resize(cut);
    }
    return n.empty() ? std::string("Echo portal") : n;
}

// Scene states (0.7 stage 1, Preview): one axis (x in [0, 1]) with 2..3 keys whose overrides replace surface
// materials (group -> material, or material -> material) on top of the base scene (key 0 at pos 0). Written as
// `#@verbroom-editor-v2 stateAxis / stateKey / stateSet` lines (only when present); older builds ignore them
// as unknown v2 records and play key 0 unchanged.
constexpr int kMaxStateAxes = 1;
constexpr int kMinStateKeys = 2;
constexpr int kMaxStateKeys = 3;
constexpr int kMaxStateOverrides = 32;
constexpr double kStateMinMsDefault = 50.0;
constexpr double kStateMinMsMin = 0.0;
constexpr double kStateMinMsMax = 2000.0;
constexpr double kStatePosEps = 1e-6;

enum class StateInterp : int { Linear = 0, Smooth = 1 };
inline const char* stateInterpName(StateInterp m) { return m == StateInterp::Smooth ? "smooth" : "linear"; }
inline bool stateInterpFromName(const std::string& n, StateInterp& out) {
    if (n == "linear") { out = StateInterp::Linear; return true; }
    if (n == "smooth") { out = StateInterp::Smooth; return true; }
    return false;
}

enum class StateOverrideTarget : int { Group = 0, Material = 1 };
inline const char* stateOverrideTargetName(StateOverrideTarget t) {
    return t == StateOverrideTarget::Material ? "material" : "group";
}
inline bool stateOverrideTargetFromName(const std::string& n, StateOverrideTarget& out) {
    if (n == "group") { out = StateOverrideTarget::Group; return true; }
    if (n == "material") { out = StateOverrideTarget::Material; return true; }
    return false;
}

inline std::string sanitizeStateName(std::string n, const char* fallback = "State") {
    n.erase(std::remove_if(n.begin(), n.end(), [](char ch) { return ch == '\r' || ch == '\n' || ch == '\t'; }), n.end());
    if (n.size() > 64) {
        size_t cut = 64;
        while (cut > 0 && ((unsigned char)n[cut] & 0xC0) == 0x80) --cut;  // never split a UTF-8 sequence
        n.resize(cut);
    }
    return n.empty() ? std::string(fallback ? fallback : "State") : n;
}
inline std::string sanitizeStateGroup(std::string g) {
    for (char& ch : g) if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
    return g;
}

struct StateOverride {
    StateOverrideTarget targetKind = StateOverrideTarget::Group;
    std::string targetGroup;  // used when targetKind == Group (matches SurfaceTag.group)
    int targetMat = -1;       // used when targetKind == Material (index into Scene::mats)
    int mat = -1;             // replacement material (index into Scene::mats)
};
inline bool operator==(const StateOverride& a, const StateOverride& b) {
    return a.targetKind == b.targetKind
        && (a.targetKind == StateOverrideTarget::Group ? a.targetGroup == b.targetGroup : a.targetMat == b.targetMat)
        && a.mat == b.mat;
}
inline bool operator!=(const StateOverride& a, const StateOverride& b) { return !(a == b); }

struct StateKey {
    int index = 0;         // 0 is always the base scene at pos 0; non-base keys carry material overrides
    double pos = 0.0;      // position along the axis in [0, 1]
    std::string name;      // display label (<= 64 UTF-8 bytes, single line)
    std::vector<StateOverride> overrides;  // empty for base key 0; at most kMaxStateOverrides
};
inline bool operator==(const StateKey& a, const StateKey& b) {
    return a.index == b.index && a.pos == b.pos && a.name == b.name && a.overrides == b.overrides;
}
inline bool operator!=(const StateKey& a, const StateKey& b) { return !(a == b); }

struct StateAxis {
    int id = 1;                         // 1..kMaxStateAxes
    std::string name = "State";         // display label (<= 64 UTF-8 bytes, single line)
    StateInterp interp = StateInterp::Linear;
    double minMs = kStateMinMsDefault;  // 0..2000 ms slew time
    std::vector<StateKey> keys;         // 2..kMaxStateKeys sorted by pos (key 0 at pos 0)
};
inline bool operator==(const StateAxis& a, const StateAxis& b) {
    return a.id == b.id && a.name == b.name && a.interp == b.interp && a.minMs == b.minMs && a.keys == b.keys;
}
inline bool operator!=(const StateAxis& a, const StateAxis& b) { return !(a == b); }

struct StateValidationResult {
    bool ok = true;
    std::string reasonCode;
    std::string message;
    explicit operator bool() const noexcept { return ok; }
};

struct SceneStateError : std::runtime_error {
    std::string reasonCode;
    SceneStateError(std::string code, const std::string& msg)
        : std::runtime_error(msg), reasonCode(std::move(code)) {}
};

struct ParseSceneOptions {
    bool parseStates = true;  // false emulates pre-0.7 parsers that ignore stateAxis/stateKey/stateSet v2 lines
};

struct StateEvalWeights {
    int keyA = 0;       // index into axis.keys (sorted by pos)
    int keyB = 0;       // index into axis.keys
    double weightA = 1.0;
    double weightB = 0.0;
};

struct StateSurfaceMask {
    bool active = false;
    std::vector<uint8_t> walls;
    std::vector<uint8_t> wallNoShell;  // 1 if wall i is overridden and has tau[3] >= 0.48 in at least one key (incl. base key 0)
    std::vector<uint8_t> floorZones;
    std::vector<uint8_t> ceilZones;
    bool floor = false;
    bool ceil = false;
    bool wallOverridden(int i) const noexcept { return active && i >= 0 && (size_t)i < walls.size() && walls[(size_t)i] != 0; }
    bool wallExcludedFromShells(int i) const noexcept { return active && i >= 0 && (size_t)i < wallNoShell.size() && wallNoShell[(size_t)i] != 0; }
    bool floorZoneOverridden(int i) const noexcept { return active && i >= 0 && (size_t)i < floorZones.size() && floorZones[(size_t)i] != 0; }
    bool ceilZoneOverridden(int i) const noexcept { return active && i >= 0 && (size_t)i < ceilZones.size() && ceilZones[(size_t)i] != 0; }
};

struct Scene {
    double sr = 48000;
    double length = 2.0;  // rendered IR length, seconds
    double height = 3.0;  // ceiling height (floor is z=0)
    double tempC = 20, humidity = 50;
    ClutterCfg clutter;
    bool diffraction = true;  // sound bends round wall ends (soft shadow edges, doors) instead of being cut off
    double roughness = 0;  // 0..1: seeded random variation of every surface's absorption and scattering (see withRoughness)
    int roughSeed = 1;
    int order = 3;       // image-source order
    int rays = 50000;
    int seed = 1;
    double detectRadius = 0.5;
    bool hasListener = false;         // optional anchor of the receiver array (default: centroid, yaw 0)
    Vec3 listenerPos;
    double listenerYaw = 0;           // degrees, counter-clockwise from +x
    int floorMat = -1, ceilMat = -1;  // ceilMat<0 => open sky
    bool ceilingInfinite = false; // absent in old scenes: new within-walls default
    std::vector<Material> mats;
    std::vector<Wall> walls;
    std::vector<Zone> floorZones, ceilZones;
    std::vector<Transducer> sources, receivers;
    SurfaceTag floorEditor, ceilEditor;
    // Editor view state, no acoustic meaning: state of the plan layers Walls / Floors / Ceilings / Plates,
    // 0 shown, 1 locked (drawn, clicks pass through), 2 hidden. Written as `#@verbroom-editor-v2 layers W F C P`
    // (only when not all zero): the v1 parser of older releases takes that line for a plain comment.
    std::array<int, 4> layerModes{};
    bool hasAutomationRange = false;
    std::array<double, 6> automationRange{-200.0, 200.0, -200.0, 200.0, 0.0, 30.0};
    std::vector<Portal> portals;  // echo portals, at most kMaxPortals; no effect on the traced world
    std::vector<StateAxis> stateAxes;  // scene state axes (0.7 Preview), at most kMaxStateAxes
};

inline bool pointInZone(const Zone& z, double x, double y) {  // even-odd rule
    bool in = false;
    const size_t n = z.poly.size();
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        const auto &a = z.poly[i], &b = z.poly[j];
        if ((a.second > y) != (b.second > y) && x < (b.first - a.first) * (y - a.second) / (b.second - a.second) + a.first) in = !in;
    }
    return in;
}

// Index of the zone that decides the material at (x, y), or -1 for the plain floor / ceiling.
inline int zoneAt(const std::vector<Zone>& zones, double x, double y) {
    for (int i = (int)zones.size() - 1; i >= 0; --i)
        if (zones[(size_t)i].z < 0 && zones[(size_t)i].poly.size() >= 3 && pointInZone(zones[(size_t)i], x, y)) return i;
    return -1;
}

inline int floorMatAt(const Scene& s, double x, double y) {
    const int z = zoneAt(s.floorZones, x, y);
    return z >= 0 ? s.floorZones[(size_t)z].mat : s.floorMat;
}
#include "ceiling_plan.inc"
inline int ceilMatAt(const Scene& s, double x, double y, const CeilingPlan* plan = nullptr) {  // < 0: open
    const int z = zoneAt(s.ceilZones, x, y);
    if(z >= 0) return s.ceilZones[(size_t)z].mat;
    if(s.ceilingInfinite || s.ceilMat < 0) return s.ceilMat;
    if(plan) return plan->polygons.empty() || plan->contains(x,y) ? s.ceilMat : -1;
    const CeilingPlan local(s);
    return local.polygons.empty() || local.contains(x,y) ? s.ceilMat : -1;
}

inline double speedOfSound(double tempC) { return 343.2 * std::sqrt((tempC + 273.15) / 293.15); }

// ISO 9613-1 pure-tone air absorption, dB/m.
inline double airAbsDbPerM(double f, double tempC, double rh) {
    const double T = tempC + 273.15, T0 = 293.15, T01 = 273.16, pa = 101.325, pr = 101.325;
    double C = -6.8346 * std::pow(T01 / T, 1.261) + 4.6151;
    double h = rh * (pr * std::pow(10.0, C)) / pa;
    double frO = (pa / pr) * (24.0 + 4.04e4 * h * (0.02 + h) / (0.391 + h));
    double frN = (pa / pr) * std::pow(T / T0, -0.5) *
                 (9.0 + 280.0 * h * std::exp(-4.170 * (std::pow(T / T0, -1.0 / 3.0) - 1.0)));
    double f2 = f * f;
    return 8.686 * f2 *
           (1.84e-11 * (pr / pa) * std::sqrt(T / T0) +
            std::pow(T / T0, -2.5) * (0.01275 * std::exp(-2239.1 / T) / (frO + f2 / frO) +
                                      0.1068 * std::exp(-3352.0 / T) / (frN + f2 / frN)));
}

inline double finiteOr(double v, double def) { return std::isfinite(v) ? v : def; }
inline double clampTo(double v, double lo, double hi, double def) { return std::min(std::max(finiteOr(v, def), lo), hi); }

// Clamps every portal to the contract ranges, drops those without a finite position/orientation, keeps at most
// kMaxPortals and makes the ids unique positive integers (a duplicate or invalid id gets the next free one).
inline void sanitizePortals(std::vector<Portal>& portals) {
    std::vector<Portal> keep;
    for (Portal p : portals) {
        if (keep.size() >= (size_t)kMaxPortals) break;
        if (!std::isfinite(p.pos.x) || !std::isfinite(p.pos.y) || !std::isfinite(p.pos.z) || !std::isfinite(p.azimuthDeg)) continue;
        p.name = sanitizePortalName(p.name);
        p.pos = {std::min(std::max(p.pos.x, -200.0), 200.0), std::min(std::max(p.pos.y, -200.0), 200.0), std::min(std::max(p.pos.z, 0.0), 30.0)};
        p.azimuthDeg = wrapPortalAzimuth(p.azimuthDeg);
        p.widthM = clampTo(p.widthM, 0.5, 40.0, 8.0);
        p.levelDb = clampTo(p.levelDb, -36.0, 12.0, -3.0);
        EchoPortalParams& e = p.echo;
        if (e.delayMode != EchoDelayMode::Distance && e.delayMode != EchoDelayMode::Time) e.delayMode = EchoDelayMode::Distance;
        e.delayMs = clampTo(e.delayMs, 0.0, 1500.0, 70.0);
        e.feedback = clampTo(e.feedback, 0.0, 0.85, 0.34);
        e.taps = std::min(std::max(e.taps, 1), 8);
        e.diffusion = clampTo(e.diffusion, 0.0, 1.0, 0.60);
        e.damping = clampTo(e.damping, 0.0, 1.0, 0.58);
        e.spread = clampTo(e.spread, 0.0, 1.0, 0.65);
        e.modDepth = clampTo(e.modDepth, 0.0, 1.0, 0.20);
        DispersionParams& d = p.disp;
        d.lengthMs = clampTo(d.lengthMs, 0.0, kDispLengthMaxMs, 15.0);
        d.centreHz = clampTo(d.centreHz, kDispCentreMinHz, kDispCentreMaxHz, 1000.0);
        d.widthOct = clampTo(d.widthOct, kDispWidthMinOct, kDispWidthMaxOct, 3.0);
        if (d.direction != DispersionDirection::Down && d.direction != DispersionDirection::Up) d.direction = DispersionDirection::Down;
        std::vector<int> ids;
        for (PortalModule m : p.order) ids.push_back((int)m);
        p.order = sanitizePortalOrder(ids);
        keep.push_back(std::move(p));
    }
    int maxId = 0;
    for (const auto& p : keep) if (p.id >= 1 && p.id < 1000000000) maxId = std::max(maxId, p.id);
    for (size_t i = 0; i < keep.size(); ++i) {
        bool bad = keep[i].id < 1 || keep[i].id >= 1000000000;
        for (size_t j = 0; !bad && j < i; ++j) bad = keep[j].id == keep[i].id;
        if (bad) keep[i].id = ++maxId;
    }
    portals = std::move(keep);
}

inline bool sceneHasStates(const Scene& s) noexcept { return !s.stateAxes.empty(); }

inline bool sceneHasStateOverrides(const Scene& s) noexcept {
    for (const auto& ax : s.stateAxes)
        for (const auto& k : ax.keys)
            if (k.index != 0 && !k.overrides.empty()) return true;
    return false;
}

inline const StateAxis* findStateAxis(const Scene& s, int axisId) noexcept {
    for (const auto& ax : s.stateAxes) if (ax.id == axisId) return &ax;
    return nullptr;
}
inline StateAxis* findStateAxis(Scene& s, int axisId) noexcept {
    for (auto& ax : s.stateAxes) if (ax.id == axisId) return &ax;
    return nullptr;
}

inline const StateKey* findStateKey(const StateAxis& ax, int keyIndex) noexcept {
    for (const auto& k : ax.keys) if (k.index == keyIndex) return &k;
    return nullptr;
}
inline StateKey* findStateKey(StateAxis& ax, int keyIndex) noexcept {
    for (auto& k : ax.keys) if (k.index == keyIndex) return &k;
    return nullptr;
}

inline bool sceneHasSurfaceGroup(const Scene& s, const std::string& group) {
    if (group.empty()) return false;
    if (s.floorEditor.group == group || s.ceilEditor.group == group) return true;
    for (const auto& w : s.walls) if (w.editor.group == group) return true;
    for (const auto& z : s.floorZones) if (z.editor.group == group) return true;
    for (const auto& z : s.ceilZones) if (z.editor.group == group) return true;
    return false;
}

inline bool stateOverrideSameTarget(const StateOverride& a, const StateOverride& b) {
    if (a.targetKind != b.targetKind) return false;
    return a.targetKind == StateOverrideTarget::Group ? (a.targetGroup == b.targetGroup) : (a.targetMat == b.targetMat);
}

// Marks every surface targeted by at least one override across all state keys.
// Empty / inactive when the scene has no state axes (zero allocations on ordinary scenes).
inline StateSurfaceMask computeStateSurfaceMask(const Scene& s) {
    StateSurfaceMask mask;
    if (s.stateAxes.empty()) return mask;
    mask.active = true;
    mask.walls.assign(s.walls.size(), 0);
    mask.wallNoShell.assign(s.walls.size(), 0);
    mask.floorZones.assign(s.floorZones.size(), 0);
    mask.ceilZones.assign(s.ceilZones.size(), 0);
    for (const auto& ax : s.stateAxes) {
        for (const auto& k : ax.keys) {
            if (k.index == 0) continue;
            for (const auto& ov : k.overrides) {
                if (ov.targetKind == StateOverrideTarget::Group) {
                    if (ov.targetGroup.empty()) continue;
                    for (size_t i = 0; i < s.walls.size(); ++i)
                        if (s.walls[i].editor.group == ov.targetGroup) mask.walls[i] = 1;
                    for (size_t i = 0; i < s.floorZones.size(); ++i)
                        if (s.floorZones[i].editor.group == ov.targetGroup) mask.floorZones[i] = 1;
                    for (size_t i = 0; i < s.ceilZones.size(); ++i)
                        if (s.ceilZones[i].editor.group == ov.targetGroup) mask.ceilZones[i] = 1;
                    if (s.floorEditor.group == ov.targetGroup) mask.floor = true;
                    if (s.ceilEditor.group == ov.targetGroup) mask.ceil = true;
                } else if (ov.targetKind == StateOverrideTarget::Material && ov.targetMat >= 0) {
                    for (size_t i = 0; i < s.walls.size(); ++i)
                        if (s.walls[i].mat == ov.targetMat) mask.walls[i] = 1;
                    for (size_t i = 0; i < s.floorZones.size(); ++i)
                        if (s.floorZones[i].mat == ov.targetMat) mask.floorZones[i] = 1;
                    for (size_t i = 0; i < s.ceilZones.size(); ++i)
                        if (s.ceilZones[i].mat == ov.targetMat) mask.ceilZones[i] = 1;
                    if (s.floorMat == ov.targetMat) mask.floor = true;
                    if (s.ceilMat == ov.targetMat) mask.ceil = true;
                }
            }
        }
    }
    // Aperture rule (b): exclude an overridden wall from buildShells() if its effective material reaches
    // tau[3] >= 0.48 in at least one key (including base key 0), matching buildShells()'s m.tau[3] < 0.48 threshold.
    auto isHighTau = [&](int matIdx) {
        return matIdx >= 0 && matIdx < (int)s.mats.size() && s.mats[(size_t)matIdx].tau[3] >= 0.48;
    };
    for (size_t i = 0; i < s.walls.size(); ++i) {
        if (!mask.walls[i]) continue;
        if (isHighTau(s.walls[i].mat)) { mask.wallNoShell[i] = 1; continue; }
        for (const auto& ax : s.stateAxes) {
            for (const auto& k : ax.keys) {
                if (k.index == 0) continue;
                int effMat = s.walls[i].mat;
                for (const auto& ov : k.overrides)
                    if (ov.targetKind == StateOverrideTarget::Material && s.walls[i].mat == ov.targetMat) effMat = ov.mat;
                for (const auto& ov : k.overrides)
                    if (ov.targetKind == StateOverrideTarget::Group && !ov.targetGroup.empty() && s.walls[i].editor.group == ov.targetGroup) effMat = ov.mat;
                if (isHighTau(effMat)) { mask.wallNoShell[i] = 1; break; }
            }
            if (mask.wallNoShell[i]) break;
        }
    }
    return mask;
}

// Evaluates piecewise-linear or smoothstep weights on a state axis for x in [0, 1].
// Expects axis.keys to be sorted by ascending pos (as guaranteed by parseScene / sanitizeScene / addStateKey).
inline StateEvalWeights evaluateStateAxis(const StateAxis& axis, double x) {
    StateEvalWeights w;
    if (axis.keys.empty()) return w;
    const double xc = std::isfinite(x) ? std::min(std::max(x, 0.0), 1.0) : 0.0;
    const int n = (int)axis.keys.size();
    if (n == 1 || xc <= axis.keys.front().pos) {
        w.keyA = w.keyB = 0;
        w.weightA = 1.0; w.weightB = 0.0;
        return w;
    }
    if (xc >= axis.keys.back().pos) {
        w.keyA = w.keyB = n - 1;
        w.weightA = 1.0; w.weightB = 0.0;
        return w;
    }
    for (int i = 0; i + 1 < n; ++i) {
        const double p0 = axis.keys[(size_t)i].pos;
        const double p1 = axis.keys[(size_t)(i + 1)].pos;
        if (xc >= p0 && xc <= p1) {
            const double span = p1 - p0;
            double t = span > 1e-12 ? (xc - p0) / span : 0.0;
            t = std::min(std::max(t, 0.0), 1.0);
            if (axis.interp == StateInterp::Smooth) t = t * t * (3.0 - 2.0 * t);
            w.keyA = i;
            w.keyB = i + 1;
            w.weightA = 1.0 - t;
            w.weightB = t;
            return w;
        }
    }
    w.keyA = w.keyB = n - 1;
    w.weightA = 1.0; w.weightB = 0.0;
    return w;
}

inline StateValidationResult validateSceneStates(const Scene& s) {
    auto fail = [](const char* code, std::string msg) -> StateValidationResult {
        return {false, code, std::move(msg)};
    };
    if (s.stateAxes.empty()) return {true, {}, {}};
    if ((int)s.stateAxes.size() > kMaxStateAxes)
        return fail("state-axis-limit", "Scene exceeds the maximum of " + std::to_string(kMaxStateAxes) + " state axis");
    for (size_t ai = 0; ai < s.stateAxes.size(); ++ai) {
        const StateAxis& ax = s.stateAxes[ai];
        if (ax.id < 1 || ax.id > kMaxStateAxes)
            return fail("state-axis-limit", "State axis id " + std::to_string(ax.id) + " is outside 1.." + std::to_string(kMaxStateAxes));
        for (size_t aj = 0; aj < ai; ++aj)
            if (s.stateAxes[aj].id == ax.id)
                return fail("state-axis-duplicate", "Duplicate state axis id " + std::to_string(ax.id));
        if (ax.interp != StateInterp::Linear && ax.interp != StateInterp::Smooth)
            return fail("state-invalid-interp", "Invalid state interpolation mode");
        if (!std::isfinite(ax.minMs) || ax.minMs < kStateMinMsMin || ax.minMs > kStateMinMsMax)
            return fail("state-minms-out-of-range", "State axis minMs must be within 0..2000");
        if ((int)ax.keys.size() > kMaxStateKeys)
            return fail("state-key-limit", "State axis exceeds the maximum of " + std::to_string(kMaxStateKeys) + " keys");
        bool hasBase = false;
        for (size_t ki = 0; ki < ax.keys.size(); ++ki) {
            const StateKey& k = ax.keys[ki];
            if (k.index < 0)
                return fail("state-invalid-syntax", "State key index must be non-negative");
            for (size_t kj = 0; kj < ki; ++kj)
                if (ax.keys[kj].index == k.index)
                    return fail("state-key-duplicate", "Duplicate state key index " + std::to_string(k.index));
            if (!std::isfinite(k.pos) || k.pos < 0.0 || k.pos > 1.0)
                return fail("state-key-pos-out-of-range", "State key position must be within [0, 1]");
            if (k.index == 0) {
                hasBase = true;
                if (std::fabs(k.pos) > kStatePosEps)
                    return fail("state-base-key-pos-invalid", "Base state key 0 must have position 0");
                if (!k.overrides.empty())
                    return fail("state-base-key-override", "Base state key 0 cannot have material overrides");
            }
            for (size_t kj = 0; kj < ki; ++kj)
                if (std::fabs(ax.keys[kj].pos - k.pos) <= kStatePosEps)
                    return fail("state-key-pos-duplicate", "Duplicate state key position");
            if ((int)k.overrides.size() > kMaxStateOverrides)
                return fail("state-override-limit", "State key exceeds the maximum of " + std::to_string(kMaxStateOverrides) + " overrides");
            for (size_t oi = 0; oi < k.overrides.size(); ++oi) {
                const StateOverride& ov = k.overrides[oi];
                if (ov.targetKind != StateOverrideTarget::Group && ov.targetKind != StateOverrideTarget::Material)
                    return fail("state-invalid-syntax", "Invalid state override target kind");
                if (ov.targetKind == StateOverrideTarget::Group) {
                    if (!sceneHasSurfaceGroup(s, ov.targetGroup))
                        return fail("state-unknown-group", "Unknown surface group '" + ov.targetGroup + "'");
                } else {
                    if (ov.targetMat < 0 || ov.targetMat >= (int)s.mats.size())
                        return fail("state-unknown-material", "Unknown target material index " + std::to_string(ov.targetMat));
                }
                if (ov.mat < 0 || ov.mat >= (int)s.mats.size())
                    return fail("state-unknown-material", "Unknown replacement material index " + std::to_string(ov.mat));
                for (size_t oj = 0; oj < oi; ++oj)
                    if (stateOverrideSameTarget(k.overrides[oj], ov))
                        return fail("state-override-duplicate", "Duplicate override target on state key " + std::to_string(k.index));
            }
        }
        if (!hasBase)
            return fail("state-missing-base-key", "State axis must define base key 0 at position 0");
        if ((int)ax.keys.size() < kMinStateKeys)
            return fail("state-too-few-keys", "State axis must define at least " + std::to_string(kMinStateKeys) + " keys");
    }
    return {true, {}, {}};
}

inline void sanitizeStateAxes(Scene& s) {
    if (s.stateAxes.empty()) return;
    std::vector<StateAxis> keepAxes;
    for (StateAxis ax : s.stateAxes) {
        if ((int)keepAxes.size() >= kMaxStateAxes) break;
        if (ax.id < 1 || ax.id > kMaxStateAxes) continue;
        bool dupAxis = false;
        for (const auto& existing : keepAxes) if (existing.id == ax.id) { dupAxis = true; break; }
        if (dupAxis) continue;
        ax.name = sanitizeStateName(ax.name, "State");
        if (ax.interp != StateInterp::Linear && ax.interp != StateInterp::Smooth) ax.interp = StateInterp::Linear;
        ax.minMs = clampTo(ax.minMs, kStateMinMsMin, kStateMinMsMax, kStateMinMsDefault);
        std::vector<StateKey> keepKeys;
        for (StateKey k : ax.keys) {
            if ((int)keepKeys.size() >= kMaxStateKeys) break;
            if (k.index < 0) continue;
            bool dupIdx = false;
            for (const auto& ek : keepKeys) if (ek.index == k.index) { dupIdx = true; break; }
            if (dupIdx) continue;
            k.name = sanitizeStateName(k.name, k.index == 0 ? "Base" : "Key");
            k.pos = (k.index == 0) ? 0.0 : clampTo(k.pos, 0.0, 1.0, 1.0);
            bool dupPos = false;
            for (const auto& ek : keepKeys) if (std::fabs(ek.pos - k.pos) <= kStatePosEps) { dupPos = true; break; }
            if (dupPos) continue;
            if (k.index == 0) {
                k.overrides.clear();
            } else {
                std::vector<StateOverride> keepOvs;
                for (StateOverride ov : k.overrides) {
                    if ((int)keepOvs.size() >= kMaxStateOverrides) break;
                    if (ov.targetKind != StateOverrideTarget::Group && ov.targetKind != StateOverrideTarget::Material) continue;
                    if (ov.mat < 0 || ov.mat >= (int)s.mats.size()) continue;
                    if (ov.targetKind == StateOverrideTarget::Group) {
                        ov.targetGroup = sanitizeStateGroup(ov.targetGroup);
                        ov.targetMat = -1;
                        if (!sceneHasSurfaceGroup(s, ov.targetGroup)) continue;
                    } else {
                        ov.targetGroup.clear();
                        if (ov.targetMat < 0 || ov.targetMat >= (int)s.mats.size()) continue;
                    }
                    bool dupTgt = false;
                    for (const auto& eov : keepOvs) if (stateOverrideSameTarget(eov, ov)) { dupTgt = true; break; }
                    if (dupTgt) continue;
                    keepOvs.push_back(std::move(ov));
                }
                k.overrides = std::move(keepOvs);
            }
            keepKeys.push_back(std::move(k));
        }
        std::stable_sort(keepKeys.begin(), keepKeys.end(), [](const StateKey& a, const StateKey& b) {
            if (a.pos != b.pos) return a.pos < b.pos;
            return a.index < b.index;
        });
        ax.keys = std::move(keepKeys);
        keepAxes.push_back(std::move(ax));
    }
    s.stateAxes = std::move(keepAxes);
}

// Transactional state mutation helpers (on any error, `s` is left untouched and `reasonCode` is populated).
inline StateValidationResult setStateAxis(Scene& s, int axisId, const std::string& name,
                                          StateInterp interp = StateInterp::Linear, double minMs = kStateMinMsDefault) {
    if (axisId < 1 || axisId > kMaxStateAxes)
        return {false, "state-axis-limit", "State axis id " + std::to_string(axisId) + " is outside 1.." + std::to_string(kMaxStateAxes)};
    if (interp != StateInterp::Linear && interp != StateInterp::Smooth)
        return {false, "state-invalid-interp", "Invalid state interpolation mode"};
    if (!std::isfinite(minMs) || minMs < kStateMinMsMin || minMs > kStateMinMsMax)
        return {false, "state-minms-out-of-range", "State axis minMs must be within 0..2000"};
    if (StateAxis* existing = findStateAxis(s, axisId)) {
        existing->name = sanitizeStateName(name, "State");
        existing->interp = interp;
        existing->minMs = minMs;
        return {true, {}, {}};
    }
    if ((int)s.stateAxes.size() >= kMaxStateAxes)
        return {false, "state-axis-limit", "Scene already has the maximum of " + std::to_string(kMaxStateAxes) + " state axis"};
    StateAxis ax;
    ax.id = axisId;
    ax.name = sanitizeStateName(name, "State");
    ax.interp = interp;
    ax.minMs = minMs;
    s.stateAxes.push_back(std::move(ax));
    return {true, {}, {}};
}

inline StateValidationResult addStateKey(Scene& s, int axisId, double pos, const std::string& name, int* outKeyIndex = nullptr) {
    StateAxis* ax = findStateAxis(s, axisId);
    if (!ax) return {false, "state-axis-not-found", "State axis " + std::to_string(axisId) + " does not exist"};
    if (!std::isfinite(pos) || pos < 0.0 || pos > 1.0)
        return {false, "state-key-pos-out-of-range", "State key position must be within [0, 1]"};
    if ((int)ax->keys.size() >= kMaxStateKeys)
        return {false, "state-key-limit", "State axis already has the maximum of " + std::to_string(kMaxStateKeys) + " keys"};
    for (const auto& k : ax->keys)
        if (std::fabs(k.pos - pos) <= kStatePosEps)
            return {false, "state-key-pos-duplicate", "A state key already exists at this position"};
    const bool hasBase = findStateKey(*ax, 0) != nullptr;
    int assignedIdx = 0;
    double assignedPos = pos;
    if (!hasBase) {
        if (std::fabs(pos) > kStatePosEps)
            return {false, "state-missing-base-key", "Base key 0 at position 0 must be created before other keys"};
        assignedIdx = 0;
        assignedPos = 0.0;
    } else {
        assignedIdx = 1;
        while (findStateKey(*ax, assignedIdx) != nullptr) ++assignedIdx;
    }
    StateKey k;
    k.index = assignedIdx;
    k.pos = assignedPos;
    k.name = sanitizeStateName(name, assignedIdx == 0 ? "Base" : "Key");
    ax->keys.push_back(std::move(k));
    std::stable_sort(ax->keys.begin(), ax->keys.end(), [](const StateKey& a, const StateKey& b) {
        if (a.pos != b.pos) return a.pos < b.pos;
        return a.index < b.index;
    });
    if (outKeyIndex) *outKeyIndex = assignedIdx;
    return {true, {}, {}};
}

inline StateValidationResult removeStateKey(Scene& s, int axisId, int keyIndex) {
    StateAxis* ax = findStateAxis(s, axisId);
    if (!ax) return {false, "state-axis-not-found", "State axis " + std::to_string(axisId) + " does not exist"};
    if (keyIndex == 0) return {false, "state-base-key-immutable", "Base state key 0 cannot be removed"};
    auto it = std::find_if(ax->keys.begin(), ax->keys.end(), [&](const StateKey& k) { return k.index == keyIndex; });
    if (it == ax->keys.end()) return {false, "state-key-not-found", "State key " + std::to_string(keyIndex) + " does not exist"};
    ax->keys.erase(it);
    return {true, {}, {}};
}

inline StateValidationResult setStateOverride(Scene& s, int axisId, int keyIndex, const StateOverride& ov) {
    StateAxis* ax = findStateAxis(s, axisId);
    if (!ax) return {false, "state-axis-not-found", "State axis " + std::to_string(axisId) + " does not exist"};
    StateKey* k = findStateKey(*ax, keyIndex);
    if (!k) return {false, "state-key-not-found", "State key " + std::to_string(keyIndex) + " does not exist"};
    if (keyIndex == 0) return {false, "state-base-key-override", "Base state key 0 cannot have material overrides"};
    if (ov.targetKind != StateOverrideTarget::Group && ov.targetKind != StateOverrideTarget::Material)
        return {false, "state-invalid-syntax", "Invalid state override target kind"};
    if (ov.mat < 0 || ov.mat >= (int)s.mats.size())
        return {false, "state-unknown-material", "Unknown replacement material index " + std::to_string(ov.mat)};
    StateOverride clean = ov;
    if (clean.targetKind == StateOverrideTarget::Group) {
        clean.targetGroup = sanitizeStateGroup(clean.targetGroup);
        clean.targetMat = -1;
        if (!sceneHasSurfaceGroup(s, clean.targetGroup))
            return {false, "state-unknown-group", "Unknown surface group '" + clean.targetGroup + "'"};
    } else {
        clean.targetGroup.clear();
        if (clean.targetMat < 0 || clean.targetMat >= (int)s.mats.size())
            return {false, "state-unknown-material", "Unknown target material index " + std::to_string(clean.targetMat)};
    }
    for (auto& existing : k->overrides) {
        if (stateOverrideSameTarget(existing, clean)) {
            existing.mat = clean.mat;
            return {true, {}, {}};
        }
    }
    if ((int)k->overrides.size() >= kMaxStateOverrides)
        return {false, "state-override-limit", "State key already has the maximum of " + std::to_string(kMaxStateOverrides) + " overrides"};
    k->overrides.push_back(std::move(clean));
    return {true, {}, {}};
}

inline StateValidationResult removeStateOverride(Scene& s, int axisId, int keyIndex, StateOverrideTarget targetKind,
                                                 const std::string& targetGroup, int targetMat) {
    StateAxis* ax = findStateAxis(s, axisId);
    if (!ax) return {false, "state-axis-not-found", "State axis " + std::to_string(axisId) + " does not exist"};
    StateKey* k = findStateKey(*ax, keyIndex);
    if (!k) return {false, "state-key-not-found", "State key " + std::to_string(keyIndex) + " does not exist"};
    if (keyIndex == 0) return {false, "state-base-key-override", "Base state key 0 has no material overrides"};
    StateOverride probe;
    probe.targetKind = targetKind;
    probe.targetGroup = sanitizeStateGroup(targetGroup);
    probe.targetMat = targetMat;
    auto it = std::remove_if(k->overrides.begin(), k->overrides.end(), [&](const StateOverride& ov) { return stateOverrideSameTarget(ov, probe); });
    k->overrides.erase(it, k->overrides.end());
    return {true, {}, {}};
}

inline StateValidationResult clearStateAxis(Scene& s, int axisId) {
    auto it = std::find_if(s.stateAxes.begin(), s.stateAxes.end(), [&](const StateAxis& ax) { return ax.id == axisId; });
    if (it == s.stateAxes.end()) return {false, "state-axis-not-found", "State axis " + std::to_string(axisId) + " does not exist"};
    s.stateAxes.erase(it);
    return {true, {}, {}};
}

// Makes any scene safe for the engine: finite, in range, no degenerate walls, consistent materials. Used for every
// scene that comes from outside (files, project state) and after every edit.
inline void sanitizeScene(Scene& s) {
    s.length = clampTo(s.length, 0.2, 20.0, 2.0);
    s.height = clampTo(s.height, 0.3, 100.0, 3.0);
    s.tempC = clampTo(s.tempC, -60.0, 70.0, 20.0);
    s.humidity = clampTo(s.humidity, 0.0, 100.0, 50.0);
    s.detectRadius = clampTo(s.detectRadius, 0.05, 5.0, 0.5);
    s.order = std::min(std::max(s.order, 0), 4);
    s.rays = std::min(std::max(s.rays, 100), 10000000);
    s.listenerPos = {clampTo(s.listenerPos.x, -1e5, 1e5, 0), clampTo(s.listenerPos.y, -1e5, 1e5, 0), clampTo(s.listenerPos.z, 0, 1e3, 1.5)};
    s.listenerYaw = finiteOr(s.listenerYaw, 0);
    s.roughness = clampTo(s.roughness, 0.0, 1.0, 0.0);
    s.roughSeed = std::min(std::max(s.roughSeed, -1000000), 1000000);
    ClutterCfg& c = s.clutter;
    c.count = std::min(std::max(c.count, 0), 1000);
    c.minLen = clampTo(c.minLen, 0.05, 20.0, 0.4);
    c.maxLen = std::max(c.minLen, clampTo(c.maxLen, 0.05, 40.0, 1.6));
    c.tlMin = clampTo(c.tlMin, 0.0, 60.0, 2.0);
    c.tlMax = std::max(c.tlMin, clampTo(c.tlMax, 0.0, 60.0, 10.0));
    c.hMin = clampTo(c.hMin, 0.05, 30.0, 0.5);
    c.hMax = std::max(c.hMin, clampTo(c.hMax, 0.05, 60.0, 1.8));
    c.minDist = clampTo(c.minDist, 0.0, 10.0, 0.5);
    for (char& ch : c.material) if (ch == ' ' || ch == '\t' || ch == '#') ch = '_';
    if (c.material == "Furniture_clutter") c.material.clear();
    if (!c.material.empty()) {
        bool validMat = presetIndexByName(c.material) >= 0;
        if (!validMat) for (const auto& sm : s.mats) if (sm.name == c.material) { validMat = true; break; }
        if (!validMat) c.material.clear();
    }
    for (auto& m : s.mats) {
        for (int b = 0; b < NB; ++b) {
            m.alpha[(size_t)b] = clampTo(m.alpha[(size_t)b], 0.0, 1.0, 0.1);
            m.tau[(size_t)b] = clampTo(m.tau[(size_t)b], 0.0, 1.0, 0.0);
            if (m.alpha[(size_t)b] + m.tau[(size_t)b] > 1.0) m.alpha[(size_t)b] = 1.0 - m.tau[(size_t)b];
        }
        m.scatter = clampTo(m.scatter, 0.0, 1.0, 0.05);
        if (m.scatterHf >= 0 || !std::isfinite(m.scatterHf)) m.scatterHf = clampTo(m.scatterHf, 0.0, 1.0, m.scatter);
        m.cls = std::min(std::max(m.cls, 0), (int)SC_Custom);
    }
    s.floorMat = s.floorMat < (int)s.mats.size() ? s.floorMat : -1;
    s.ceilMat = s.ceilMat < (int)s.mats.size() ? s.ceilMat : -1;
    std::vector<Wall> keep;
    for (Wall w : s.walls) {
        const bool finite = std::isfinite(w.ax) && std::isfinite(w.ay) && std::isfinite(w.bx) && std::isfinite(w.by);
        if (!finite || std::fabs(w.ax) > 1e5 || std::fabs(w.ay) > 1e5 || std::fabs(w.bx) > 1e5 || std::fabs(w.by) > 1e5) continue;
        if (std::hypot(w.bx - w.ax, w.by - w.ay) < 1e-4) continue;  // a zero-length wall has no direction: it would poison the maths
        if (w.mat < 0 || w.mat >= (int)s.mats.size()) continue;
        w.z0 = clampTo(w.z0, 0.0, 1e6, 0.0);
        w.z1 = std::isnan(w.z1) ? 1e9 : std::max(w.z0 + 0.01, std::min(w.z1, 1e9));
        keep.push_back(w);
    }
    s.walls = keep;
    for (int ceiling = 0; ceiling < 2; ++ceiling) {  // zones: finite vertices, a valid material, 3..64 corners, at most 32 per surface
        auto& zones = ceiling ? s.ceilZones : s.floorZones;
        std::vector<Zone> ok;
        for (auto& z : zones) {
            if (z.poly.size() < 3 || z.poly.size() > 64 || ok.size() >= 32) continue;
            if (z.mat >= (int)s.mats.size() || (z.mat < 0 && !ceiling)) continue;
            bool fin = true;
            for (auto& p : z.poly) fin &= std::isfinite(p.first) && std::isfinite(p.second) && std::fabs(p.first) < 1e5 && std::fabs(p.second) < 1e5;
            if (!fin) continue;
            z.z = std::isfinite(z.z) && z.z >= 0 ? std::min(z.z, 100.0) : -1.0;
            if (z.mat < 0 || (!ceiling && z.z <= 1e-6)) z.z = -1;  // an opening or a floor "plate" at 0 is a plain zone
            ok.push_back(z);
        }
        zones = ok;

    }
    {   // at most kMaxPlates plates in all; the rest become plain patches
        int cnt = 0;
        for (auto* zl : {&s.floorZones, &s.ceilZones})
            for (auto& z : *zl)
                if (z.z >= 0 && ++cnt > kMaxPlates) z.z = -1;    }
    for (auto* list : {&s.sources, &s.receivers})
        for (auto& t : *list) {
            t.pos = {clampTo(t.pos.x, -1e5, 1e5, 0), clampTo(t.pos.y, -1e5, 1e5, 0), clampTo(t.pos.z, -1e3, 1e3, 1.5)};
            t.azimuthDeg = finiteOr(t.azimuthDeg, 0);
            t.elevationDeg = clampTo(t.elevationDeg, -90, 90, 0);
            t.pattern = clampTo(t.pattern, 0.0, 1.0, 0.0);
            t.patternHf = (std::isfinite(t.patternHf) && t.patternHf >= 0) ? std::min(t.patternHf, 1.0) : -1.0;
            t.gainDb = clampTo(t.gainDb, -120.0, 60.0, 0.0);
            if (t.shIndex < -1 || t.shIndex > 15) t.shIndex = -1;
            t.instrumentAmount = clampTo(t.instrumentAmount, 0.0, 1.0, 1.0);
            if (t.instrument == "none") t.instrument.clear();
            if (t.instrument.empty()) {
                t.aimAzDeg = 0.0;
                t.aimElDeg = 0.0;
                t.aimRollDeg = 0.0;
                if (t.directivity && t.directivity->id != "custom") t.directivity.reset();
            } else {
                t.aimAzDeg = clampTo(t.aimAzDeg, -180.0, 180.0, 0.0);
                t.aimElDeg = clampTo(t.aimElDeg, -90.0, 90.0, 0.0);
                t.aimRollDeg = clampTo(t.aimRollDeg, -180.0, 180.0, 0.0);
                if (!t.directivity || (t.instrument != "custom" && t.directivity->id != t.instrument)) {
                    t.directivity = findBuiltinDirectivity(t.instrument);
                }
            }
        }
    sanitizePortals(s.portals);
    if (!s.stateAxes.empty()) sanitizeStateAxes(s);
}

// `path` is only used in error messages.
inline Scene parseScene(std::istream& in, const std::string& path, ParseSceneOptions opts) {
    Scene s;
    std::map<std::string, int> matIdx;
    struct EditorEntry { std::string kind; int index; SurfaceTag tag; };
    std::vector<EditorEntry> editorEntries;
    struct RawStateAxis { int ln = 0; int id = 0; std::string name; StateInterp interp = StateInterp::Linear; double minMs = kStateMinMsDefault; };
    struct RawStateKey { int ln = 0; int axisId = 0; int index = -1; std::string name; bool hasPos = false; double pos = 0.0; };
    struct RawStateSet {
        int ln = 0; int axisId = 0; int keyIndex = -1;
        StateOverrideTarget targetKind = StateOverrideTarget::Group;
        std::string targetGroup, targetMatName, matName;
    };
    std::vector<RawStateAxis> rawStateAxes;
    std::vector<RawStateKey> rawStateKeys;
    std::vector<RawStateSet> rawStateSets;
    std::string line;
    int ln = 0;
    auto fail = [&](const std::string& m) { throw std::runtime_error(path + ":" + std::to_string(ln) + ": " + m); };
    auto failState = [&](int errLn, const std::string& code, const std::string& m) {
        throw SceneStateError(code, path + ":" + std::to_string(errLn) + ": " + m + " [" + code + "]");
    };
    auto parseIntTok = [](const std::string& tok, long long& out) {
        if (tok.empty()) return false;
        try {
            size_t used = 0;
            out = std::stoll(tok, &used);
            return used == tok.size();
        } catch (...) {
            return false;
        }
    };
    auto parseDoubleTok = [](const std::string& tok, double& out) {
        if (tok.empty()) return false;
        try {
            size_t used = 0;
            out = std::stod(tok, &used);
            return used == tok.size();
        } catch (...) {
            return false;
        }
    };
    auto findMat = [&](const std::string& n) {
        auto it = matIdx.find(n);
        if (it == matIdx.end()) fail("unknown material '" + n + "'");
        return it->second;
    };
    while (std::getline(in, line)) {
        ++ln;
        const std::string editorPrefix2 = "#@verbroom-editor-v2 ";
        if (line.rfind(editorPrefix2, 0) == 0) {  // forward-compatible: unknown or damaged v2 records are ignored, never fatal
            std::istringstream meta(line.substr(editorPrefix2.size()));
            meta.imbue(std::locale::classic());
            std::string kind;
            meta >> kind;
            if(kind == "ceilingExtent") { std::string extent; if(meta >> extent) s.ceilingInfinite = extent == "infinite"; }
            if (kind == "layers") {
                std::array<int, 4> modes{};
                bool ok = true;
                for (int& m : modes) {
                    if (!(meta >> m)) { ok = false; break; }
                    if (m < 0 || m > 2) m = 0;
                }
                if (ok) s.layerModes = modes;
            } else if (kind == "automationRange") {
                std::array<double, 6> ar{};
                bool ok = true;
                for (double& v : ar) {
                    if (!(meta >> v) || !std::isfinite(v)) { ok = false; break; }
                }
                if (ok) {
                    s.hasAutomationRange = true;
                    s.automationRange = ar;
                }
            } else if (kind == "portal") {
                // portal <id> <type> "<name>" key=value ... : unknown types and keys are skipped, a damaged line is dropped
                long long id = 0;
                std::string type, name;
                if (meta >> id >> type >> std::quoted(name) && type == "echo") {
                    Portal p;
                    p.id = (id >= 1 && id < 1000000000) ? (int)id : 0;
                    p.name = name;
                    std::string kv;
                    // R061-D1 keys (kind=dispersive disp= dispHz=) map onto the modules after the line; new keys win
                    bool d1Kind = false, gotDispOn = false, gotLen = false, gotCentre = false, gotWidth = false, gotBuild = false, gotEcho = false;
                    double d1Amount = 0.5, d1Corner = 1000.0;
                    while (meta >> kv) {
                        while (!kv.empty() && (kv.back() == '\r' || kv.back() == '\n')) kv.pop_back();
                        const size_t eq = kv.find('=');
                        if (eq == std::string::npos || eq == 0) continue;
                        const std::string key = kv.substr(0, eq), val = kv.substr(eq + 1);
                        if (key == "delayMode") {
                            if (val == "distance") p.echo.delayMode = EchoDelayMode::Distance;
                            else if (val == "time") p.echo.delayMode = EchoDelayMode::Time;
                            continue;
                        }
                        if (key == "kind") { d1Kind = val == "dispersive"; continue; }  // R061-D1 test scenes only
                        if (key == "dispDir") {  // same meaning in D1 and in the module model
                            if (val == "down") p.disp.direction = DispersionDirection::Down;
                            else if (val == "up") p.disp.direction = DispersionDirection::Up;
                            continue;
                        }
                        if (key == "order") {  // comma-separated module ids; unknown / missing ones are sanitised
                            std::vector<int> ids;
                            std::stringstream os(val);
                            std::string tok;
                            while (std::getline(os, tok, ',')) { PortalModule m; if (portalModuleFromName(tok, m)) ids.push_back((int)m); }
                            p.order = sanitizePortalOrder(ids);
                            continue;
                        }
                        double v = 0.0;
                        try { size_t used = 0; v = std::stod(val, &used); if (used == 0) continue; } catch (...) { continue; }
                        if (key == "enabled") p.enabled = v != 0.0;
                        else if (key == "x") p.pos.x = v;
                        else if (key == "y") p.pos.y = v;
                        else if (key == "z") p.pos.z = v;
                        else if (key == "az") p.azimuthDeg = v;
                        else if (key == "width") p.widthM = v;
                        else if (key == "level") p.levelDb = v;
                        else if (key == "delayMs") p.echo.delayMs = v;
                        else if (key == "feedback") p.echo.feedback = v;
                        else if (key == "taps") p.echo.taps = std::isfinite(v) ? (int)std::lround(std::min(std::max(v, -1000.0), 1000.0)) : 5;
                        else if (key == "diffusion") p.echo.diffusion = v;
                        else if (key == "damping") p.echo.damping = v;
                        else if (key == "spread") p.echo.spread = v;
                        else if (key == "modDepth") p.echo.modDepth = v;
                        else if (key == "echoOn") { p.echo.enabled = v != 0.0; gotEcho = true; }
                        else if (key == "dispOn") { p.disp.enabled = v != 0.0; gotDispOn = true; }
                        else if (key == "dispLen") { p.disp.lengthMs = v; gotLen = true; }
                        else if (key == "dispCentre") { p.disp.centreHz = v; gotCentre = true; }
                        else if (key == "dispWidth") { p.disp.widthOct = v; gotWidth = true; }
                        else if (key == "dispBuild") { p.disp.buildUp = v != 0.0; gotBuild = true; }
                        else if (key == "disp") d1Amount = v;
                        else if (key == "dispHz") d1Corner = v;
                    }
                    if (d1Kind) {  // D1 Dispersive = Echo + Dispersion in the loop (Build-up), 3 octaves ending at the corner
                        const DispersionParams d = dispersionFromD1(d1Amount, d1Corner, p.disp.direction);
                        if (!gotEcho) p.echo.enabled = true;
                        if (!gotDispOn) p.disp.enabled = d.enabled;
                        if (!gotLen) p.disp.lengthMs = d.lengthMs;
                        if (!gotCentre) p.disp.centreHz = d.centreHz;
                        if (!gotWidth) p.disp.widthOct = d.widthOct;
                        if (!gotBuild) p.disp.buildUp = d.buildUp;
                    }
                    s.portals.push_back(std::move(p));
                }
            } else if (opts.parseStates && kind == "stateAxis") {
                std::string idTok;
                long long idVal = 0;
                RawStateAxis ax;
                ax.ln = ln;
                if (!(meta >> idTok) || !parseIntTok(idTok, idVal) || !(meta >> std::quoted(ax.name)))
                    failState(ln, "state-invalid-syntax", "invalid stateAxis record");
                std::string kw;
                while (meta >> kw) {
                    if (kw == "interp") {
                        std::string v;
                        if (!(meta >> v)) failState(ln, "state-invalid-syntax", "missing value after 'interp'");
                        if (!stateInterpFromName(v, ax.interp))
                            failState(ln, "state-invalid-interp", "unknown state interpolation '" + v + "'");
                    } else if (kw == "minMs") {
                        std::string vTok;
                        double v = 0.0;
                        if (!(meta >> vTok) || !parseDoubleTok(vTok, v))
                            failState(ln, "state-invalid-syntax", "invalid minMs value");
                        if (!std::isfinite(v) || v < kStateMinMsMin || v > kStateMinMsMax)
                            failState(ln, "state-minms-out-of-range", "stateAxis minMs must be within 0..2000");
                        ax.minMs = v;
                    } else {
                        failState(ln, "state-invalid-syntax", "unexpected token '" + kw + "' in stateAxis");
                    }
                }
                if (idVal < 1 || idVal > kMaxStateAxes)
                    failState(ln, "state-axis-limit", "stateAxis id must be within 1.." + std::to_string(kMaxStateAxes));
                ax.id = (int)idVal;
                for (const auto& prev : rawStateAxes)
                    if (prev.id == ax.id) failState(ln, "state-axis-duplicate", "duplicate stateAxis id " + std::to_string(ax.id));
                if ((int)rawStateAxes.size() >= kMaxStateAxes)
                    failState(ln, "state-axis-limit", "exceeds maximum of " + std::to_string(kMaxStateAxes) + " state axis");
                rawStateAxes.push_back(std::move(ax));
            } else if (opts.parseStates && kind == "stateKey") {
                std::string axTok, keyTok;
                long long axVal = 0, keyVal = 0;
                RawStateKey rk;
                rk.ln = ln;
                if (!(meta >> axTok >> keyTok) || !parseIntTok(axTok, axVal) || !parseIntTok(keyTok, keyVal)
                    || !(meta >> std::quoted(rk.name)))
                    failState(ln, "state-invalid-syntax", "invalid stateKey record");
                if (keyVal < 0 || keyVal > 1000000)
                    failState(ln, "state-invalid-syntax", "invalid stateKey index");
                rk.axisId = (axVal >= -1000000 && axVal <= 1000000) ? (int)axVal : -1;
                rk.index = (int)keyVal;
                std::string kw;
                while (meta >> kw) {
                    if (kw == "pos") {
                        if (rk.hasPos) failState(ln, "state-invalid-syntax", "duplicate 'pos' in stateKey");
                        std::string vTok;
                        double v = 0.0;
                        if (!(meta >> vTok) || !parseDoubleTok(vTok, v))
                            failState(ln, "state-invalid-syntax", "invalid pos value in stateKey");
                        if (!std::isfinite(v) || v < 0.0 || v > 1.0)
                            failState(ln, "state-key-pos-out-of-range", "stateKey pos must be within [0, 1]");
                        rk.hasPos = true;
                        rk.pos = v;
                    } else {
                        failState(ln, "state-invalid-syntax", "unexpected token '" + kw + "' in stateKey");
                    }
                }
                rawStateKeys.push_back(std::move(rk));
            } else if (opts.parseStates && kind == "stateSet") {
                std::string axTok, keyTok, targetTok;
                long long axVal = 0, keyVal = 0;
                RawStateSet rs;
                rs.ln = ln;
                if (!(meta >> axTok >> keyTok >> targetTok) || !parseIntTok(axTok, axVal) || !parseIntTok(keyTok, keyVal)
                    || !stateOverrideTargetFromName(targetTok, rs.targetKind))
                    failState(ln, "state-invalid-syntax", "invalid stateSet record");
                if (keyVal < 0 || keyVal > 1000000)
                    failState(ln, "state-invalid-syntax", "invalid stateSet key index");
                rs.axisId = (axVal >= -1000000 && axVal <= 1000000) ? (int)axVal : -1;
                rs.keyIndex = (int)keyVal;
                if (rs.targetKind == StateOverrideTarget::Group) {
                    if (!(meta >> std::quoted(rs.targetGroup) >> rs.matName))
                        failState(ln, "state-invalid-syntax", "invalid stateSet group override");
                } else {
                    if (!(meta >> rs.targetMatName >> rs.matName))
                        failState(ln, "state-invalid-syntax", "invalid stateSet material override");
                }
                std::string extra;
                if (meta >> extra)
                    failState(ln, "state-invalid-syntax", "unexpected trailing token '" + extra + "' in stateSet");
                rawStateSets.push_back(std::move(rs));
            }
            continue;
        }
        const std::string editorPrefix = "#@verbroom-editor-v1 ";
        if (line.rfind(editorPrefix, 0) == 0) {
            EditorEntry e;
            int hidden = 0, locked = 0;
            std::istringstream meta(line.substr(editorPrefix.size()));
            meta.imbue(std::locale::classic());
            if (!(meta >> e.kind >> e.index >> std::quoted(e.tag.name) >> std::quoted(e.tag.group) >> hidden >> locked))
                fail("invalid editor metadata");
            e.tag.hidden = hidden != 0; e.tag.locked = locked != 0;
            editorEntries.push_back(e);
            continue;
        }
        auto h = line.find('#');
        if (h != std::string::npos) line.resize(h);
        std::istringstream ss(line);
        ss.imbue(std::locale::classic());
        std::string cmd;
        if (!(ss >> cmd)) continue;
        auto num = [&]() {
            double v;
            if (!(ss >> v)) fail("expected number for '" + cmd + "'");
            return v;
        };
        if (cmd == "sr") s.sr = num();
        else if (cmd == "length") s.length = num();
        else if (cmd == "height") s.height = num();
        else if (cmd == "temp") s.tempC = num();
        else if (cmd == "humidity") s.humidity = num();
        else if (cmd == "order") s.order = (int)num();
        else if (cmd == "rays") s.rays = (int)num();
        else if (cmd == "seed") s.seed = (int)num();
        else if (cmd == "detect_radius") s.detectRadius = num();
        else if (cmd == "listener") {
            s.hasListener = true;
            s.listenerPos.x = num(); s.listenerPos.y = num(); s.listenerPos.z = num();
            s.listenerYaw = num();
        }
        else if (cmd == "material") {
            Material m;
            ss >> m.name;
            for (int b = 0; b < NB; ++b) m.alpha[b] = num();
            double sc;
            if (ss >> sc) {
                m.scatter = sc;
                if (ss >> sc) m.scatterHf = sc;  // optional: scatter at 8 kHz
            }
            matIdx[m.name] = (int)s.mats.size();
            s.mats.push_back(m);
        } else if (cmd == "transmit") {  // transmit <material> <TL dB x7>: sound passes through with this loss
            std::string n;
            ss >> n;
            Material& m = s.mats[(size_t)findMat(n)];
            for (int b = 0; b < NB; ++b) m.tau[b] = tlToTau(num());
        } else if (cmd == "class") {  // class <material> <class index>
            std::string n;
            ss >> n;
            s.mats[(size_t)findMat(n)].cls = std::min(std::max((int)num(), 0), (int)SC_Custom);
        } else if (cmd == "clutter") {  // clutter <count> [minLen maxLen tlMin tlMax seed hMin hMax [minDist [material]]]
            s.clutter.count = std::max(0, (int)num());
            double v;
            if (ss >> v) s.clutter.minLen = v;
            if (ss >> v) s.clutter.maxLen = v;
            if (ss >> v) s.clutter.tlMin = v;
            if (ss >> v) s.clutter.tlMax = v;
            if (ss >> v) s.clutter.seed = (int)v;
            if (ss >> v) s.clutter.hMin = v;
            if (ss >> v) s.clutter.hMax = v;
            if (ss >> v) s.clutter.minDist = v;  // optional 9th token (T3): the 0.1.15 parser stops reading after hMax and ignores it
            std::string matTok;
            if (ss >> matTok) s.clutter.material = (matTok == "Furniture_clutter") ? std::string() : matTok;  // optional 10th token (0.5.2)
        } else if (cmd == "zone") {  // zone floor|ceiling <material|open> x1 y1 x2 y2 x3 y3 ...
            std::string kind, mn;
            ss >> kind >> mn;
            if (kind != "floor" && kind != "ceiling") fail("zone must be 'floor' or 'ceiling'");
            Zone z;
            z.mat = (kind == "ceiling" && mn == "open") ? -1 : findMat(mn);
            {   // optional "at <height>": a plate instead of a material patch
                const std::streampos here = ss.tellg();
                std::string kw;
                if ((ss >> kw) && kw == "at") ss >> z.z;
                else { ss.clear(); ss.seekg(here); }
            }
            double x, y;
            while (ss >> x >> y) z.poly.push_back({x, y});
            if (z.poly.size() < 3) fail("a zone needs at least 3 corners");
            (kind == "floor" ? s.floorZones : s.ceilZones).push_back(z);
        } else if (cmd == "diffraction") {  // diffraction <0|1>
            s.diffraction = num() != 0;
        } else if (cmd == "roughness") {  // roughness <0..1> [seed]
            s.roughness = num();
            double v;
            if (ss >> v) s.roughSeed = (int)v;
        } else if (cmd == "floor" || cmd == "ceiling") {
            std::string n;
            ss >> n;
            if (cmd == "ceiling" && n == "open") s.ceilMat = -1;
            else (cmd == "floor" ? s.floorMat : s.ceilMat) = findMat(n);
        } else if (cmd == "wall") {
            Wall w;
            w.ax = num(); w.ay = num(); w.bx = num(); w.by = num();
            std::string n;
            ss >> n;
            w.mat = findMat(n);
            double zv;
            if (ss >> zv) w.z0 = zv;  // optional: bottom and top edge in metres
            if (ss >> zv) w.z1 = zv;
            s.walls.push_back(w);
        } else if (cmd == "source" || cmd == "receiver") {
            Transducer t;
            ss >> t.name;
            t.pos.x = num(); t.pos.y = num(); t.pos.z = num();
            double v;
            auto readOptNum = [&](double& dst) {
                const std::streampos pos = ss.tellg();
                if (ss >> v) { dst = v; return true; }
                ss.clear();
                if (pos != std::streampos(-1)) ss.seekg(pos);
                return false;
            };
            if (readOptNum(t.azimuthDeg))
                if (readOptNum(t.pattern))
                    if (readOptNum(t.gainDb))
                        readOptNum(t.elevationDeg);
            std::string kv;
            while (ss >> kv) {
                if (kv.rfind("instrument=", 0) == 0) {
                    t.instrument = kv.substr(11);
                    if (t.instrument == "none") t.instrument.clear();
                } else if (kv.rfind("instrumentAmount=", 0) == 0) {
                    try {
                        t.instrumentAmount = std::stod(kv.substr(17));
                    } catch (...) {
                        fail("invalid instrumentAmount in '" + kv + "'");
                    }
                } else if (kv.rfind("aimAzDeg=", 0) == 0) {
                    try {
                        t.aimAzDeg = std::stod(kv.substr(9));
                    } catch (...) {
                        fail("invalid aimAzDeg in '" + kv + "'");
                    }
                } else if (kv.rfind("aimElDeg=", 0) == 0) {
                    try {
                        t.aimElDeg = std::stod(kv.substr(9));
                    } catch (...) {
                        fail("invalid aimElDeg in '" + kv + "'");
                    }
                } else if (kv.rfind("aimRollDeg=", 0) == 0) {
                    try {
                        t.aimRollDeg = std::stod(kv.substr(11));
                    } catch (...) {
                        fail("invalid aimRollDeg in '" + kv + "'");
                    }
                }
            }
            if (!t.instrument.empty() && t.instrument != "custom") {
                t.directivity = findBuiltinDirectivity(t.instrument);
            }
            (cmd == "source" ? s.sources : s.receivers).push_back(t);
        } else fail("unknown command '" + cmd + "'");
    }
    if (s.floorMat < 0) throw std::runtime_error("scene needs a 'floor <material>' line");
    if (s.sources.empty() || s.receivers.empty()) throw std::runtime_error("scene needs at least one source and one receiver");
    for (const auto& e : editorEntries) {
        SurfaceTag* tag = nullptr;
        if (e.kind == "wall" && e.index >= 0 && e.index < (int)s.walls.size()) tag = &s.walls[(size_t)e.index].editor;
        if (e.kind == "floor-zone" && e.index >= 0 && e.index < (int)s.floorZones.size()) tag = &s.floorZones[(size_t)e.index].editor;
        if (e.kind == "ceiling-zone" && e.index >= 0 && e.index < (int)s.ceilZones.size()) tag = &s.ceilZones[(size_t)e.index].editor;
        if (e.kind == "floor" && e.index == 0) tag = &s.floorEditor;
        if (e.kind == "ceiling" && e.index == 0) tag = &s.ceilEditor;
        if (!tag) throw std::runtime_error(path + ": invalid editor surface reference");
        *tag = e.tag;
    }
    sanitizeScene(s);
    if (s.floorMat < 0) throw std::runtime_error("scene needs a valid floor material");
    if (opts.parseStates && (!rawStateAxes.empty() || !rawStateKeys.empty() || !rawStateSets.empty())) {
        struct AxisBuild {
            int ln = 0;
            StateAxis ax;
            std::vector<bool> keyHasPos;
            std::vector<int> keyLn;
        };
        std::vector<AxisBuild> built;
        built.reserve(rawStateAxes.size());
        for (const auto& ra : rawStateAxes) {
            AxisBuild ab;
            ab.ln = ra.ln;
            ab.ax.id = ra.id;
            ab.ax.name = sanitizeStateName(ra.name, "State");
            ab.ax.interp = ra.interp;
            ab.ax.minMs = ra.minMs;
            built.push_back(std::move(ab));
        }
        auto findBuilt = [&](int axisId) -> AxisBuild* {
            for (auto& ab : built) if (ab.ax.id == axisId) return &ab;
            return nullptr;
        };
        for (const auto& rk : rawStateKeys) {
            AxisBuild* ab = findBuilt(rk.axisId);
            if (!ab) failState(rk.ln, "state-axis-not-found", "stateKey references undeclared stateAxis " + std::to_string(rk.axisId));
            for (const auto& ek : ab->ax.keys)
                if (ek.index == rk.index) failState(rk.ln, "state-key-duplicate", "duplicate stateKey index " + std::to_string(rk.index));
            if ((int)ab->ax.keys.size() >= kMaxStateKeys)
                failState(rk.ln, "state-key-limit", "stateAxis exceeds maximum of " + std::to_string(kMaxStateKeys) + " keys");
            StateKey k;
            k.index = rk.index;
            k.pos = rk.hasPos ? rk.pos : 0.0;
            k.name = sanitizeStateName(rk.name, rk.index == 0 ? "Base" : "Key");
            ab->ax.keys.push_back(std::move(k));
            ab->keyHasPos.push_back(rk.hasPos);
            ab->keyLn.push_back(rk.ln);
        }
        for (auto& ab : built) {
            int baseIdx = -1;
            for (size_t i = 0; i < ab.ax.keys.size(); ++i)
                if (ab.ax.keys[i].index == 0) { baseIdx = (int)i; break; }
            if (baseIdx < 0)
                failState(ab.ln, "state-missing-base-key", "stateAxis " + std::to_string(ab.ax.id) + " is missing base key 0");
            if (ab.keyHasPos[(size_t)baseIdx] && std::fabs(ab.ax.keys[(size_t)baseIdx].pos) > kStatePosEps)
                failState(ab.keyLn[(size_t)baseIdx], "state-base-key-pos-invalid", "base stateKey 0 must have pos 0");
            ab.ax.keys[(size_t)baseIdx].pos = 0.0;
            if ((int)ab.ax.keys.size() < kMinStateKeys)
                failState(ab.ln, "state-too-few-keys", "stateAxis " + std::to_string(ab.ax.id) + " needs at least " + std::to_string(kMinStateKeys) + " keys");
            // Default positions for non-base keys that omitted `pos`: evenly spaced in (0, 1] by ascending key index.
            std::vector<size_t> nonBase;
            for (size_t i = 0; i < ab.ax.keys.size(); ++i)
                if ((int)i != baseIdx) nonBase.push_back(i);
            std::sort(nonBase.begin(), nonBase.end(), [&](size_t a, size_t b) { return ab.ax.keys[a].index < ab.ax.keys[b].index; });
            const size_t denom = nonBase.size();
            for (size_t rank = 0; rank < nonBase.size(); ++rank) {
                const size_t ki = nonBase[rank];
                if (!ab.keyHasPos[ki]) ab.ax.keys[ki].pos = (double)(rank + 1) / (double)denom;
            }
            for (size_t i = 0; i < ab.ax.keys.size(); ++i)
                for (size_t j = 0; j < i; ++j)
                    if (std::fabs(ab.ax.keys[i].pos - ab.ax.keys[j].pos) <= kStatePosEps)
                        failState(ab.keyLn[i], "state-key-pos-duplicate", "duplicate stateKey position on axis " + std::to_string(ab.ax.id));
        }
        for (const auto& rs : rawStateSets) {
            AxisBuild* ab = findBuilt(rs.axisId);
            if (!ab) failState(rs.ln, "state-axis-not-found", "stateSet references undeclared stateAxis " + std::to_string(rs.axisId));
            StateKey* k = findStateKey(ab->ax, rs.keyIndex);
            if (!k) failState(rs.ln, "state-key-not-found", "stateSet references undeclared stateKey " + std::to_string(rs.keyIndex));
            if (rs.keyIndex == 0)
                failState(rs.ln, "state-base-key-override", "base stateKey 0 cannot have overrides");
            if ((int)k->overrides.size() >= kMaxStateOverrides)
                failState(rs.ln, "state-override-limit", "stateKey exceeds maximum of " + std::to_string(kMaxStateOverrides) + " overrides");
            auto itMat = matIdx.find(rs.matName);
            if (itMat == matIdx.end())
                failState(rs.ln, "state-unknown-material", "unknown state replacement material '" + rs.matName + "'");
            StateOverride ov;
            ov.targetKind = rs.targetKind;
            ov.mat = itMat->second;
            if (rs.targetKind == StateOverrideTarget::Group) {
                ov.targetGroup = sanitizeStateGroup(rs.targetGroup);
                if (!sceneHasSurfaceGroup(s, ov.targetGroup))
                    failState(rs.ln, "state-unknown-group", "unknown surface group '" + ov.targetGroup + "'");
            } else {
                auto itTarget = matIdx.find(rs.targetMatName);
                if (itTarget == matIdx.end())
                    failState(rs.ln, "state-unknown-material", "unknown state target material '" + rs.targetMatName + "'");
                ov.targetMat = itTarget->second;
            }
            for (const auto& existing : k->overrides)
                if (stateOverrideSameTarget(existing, ov))
                    failState(rs.ln, "state-override-duplicate", "duplicate stateSet target on key " + std::to_string(rs.keyIndex));
            k->overrides.push_back(std::move(ov));
        }
        for (auto& ab : built) {
            std::stable_sort(ab.ax.keys.begin(), ab.ax.keys.end(), [](const StateKey& a, const StateKey& b) {
                if (a.pos != b.pos) return a.pos < b.pos;
                return a.index < b.index;
            });
            s.stateAxes.push_back(std::move(ab.ax));
        }
        const auto vres = validateSceneStates(s);
        if (!vres) failState(ln, vres.reasonCode, vres.message);
    }
    return s;
}

inline Scene parseScene(std::istream& in, const std::string& path) {
    return parseScene(in, path, ParseSceneOptions{});
}

// Roughness: no two real surfaces are alike. Every wall, the floor and the ceiling get their own copy of their
// material whose absorption (a random level and a random tilt over frequency) and scattering (more, mostly at
// high frequencies) are varied by a seeded random amount scaled by `roughness`. Deterministic for a given seed.
inline Scene withRoughness(const Scene& s) {
    if (s.roughness <= 0) return s;
    Scene out = s;
    const double r = s.roughness;
    std::mt19937_64 rng((uint64_t)(int64_t)(s.roughSeed + 1000001) * 0x9E3779B97F4A7C15ull + 7ull);
    auto gauss = [&]() { return std::normal_distribution<double>(0.0, 1.0)(rng); };
    auto U01 = [&]() { return std::uniform_real_distribution<double>(0, 1)(rng); };
    auto roughen = [&](int& idx) {
        if (idx < 0 || idx >= (int)s.mats.size()) return;
        Material m = s.mats[(size_t)idx];
        const double level = std::max(-1.5, std::min(1.5, gauss())), tilt = std::max(-1.5, std::min(1.5, gauss()));
        for (int b = 0; b < NB; ++b) {
            const double f = std::exp(r * 0.7 * (level + tilt * ((double)b / (NB - 1) - 0.5) * 2.0));
            m.alpha[(size_t)b] = std::min(0.98, m.alpha[(size_t)b] * f);
            if (m.alpha[(size_t)b] + m.tau[(size_t)b] > 1.0) m.alpha[(size_t)b] = 1.0 - m.tau[(size_t)b];
        }
        const double lf = m.scatter, hf = m.scatterHf < 0 ? m.scatter : m.scatterHf;
        m.scatter = std::min(0.9, lf + (0.9 - lf) * r * 0.5 * U01());
        m.scatterHf = std::min(0.95, std::max(m.scatter, hf + (0.95 - hf) * r * 0.9 * (0.4 + 0.6 * U01())));
        out.mats.push_back(m);
        idx = (int)out.mats.size() - 1;
    };
    for (auto& w : out.walls) roughen(w.mat);
    roughen(out.floorMat);
    roughen(out.ceilMat);
    for (auto& z : out.floorZones) roughen(z.mat);
    for (auto& z : out.ceilZones) roughen(z.mat);
    return out;
}

// The scene with its clutter segments added (deterministic for a given seed and scene). `maxTotalWalls` caps
// the wall count (the real-time engine has a fixed capacity).
inline Scene withClutter(const Scene& s, int maxTotalWalls = 1 << 20) {
    if (s.clutter.count <= 0 || s.walls.empty()) return s;
    Scene out = s;
    const ClutterCfg& c = s.clutter;
    double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
    for (const auto& w : s.walls) {
        x0 = std::min({x0, w.ax, w.bx}); x1 = std::max({x1, w.ax, w.bx});
        y0 = std::min({y0, w.ay, w.by}); y1 = std::max({y1, w.ay, w.by});
    }
    auto inside = [&](double px, double py) {  // even-odd rule against all wall segments
        int cnt = 0;
        for (const auto& w : s.walls)
            if ((w.ay > py) != (w.by > py) && w.ax + (py - w.ay) * (w.bx - w.ax) / (w.by - w.ay) > px) ++cnt;
        return (cnt & 1) != 0;
    };
    auto distWall = [&](double px, double py) {
        double best = 1e9;
        for (const auto& w : s.walls) {
            const double dx = w.bx - w.ax, dy = w.by - w.ay, l2 = dx * dx + dy * dy;
            double t = l2 > 0 ? ((px - w.ax) * dx + (py - w.ay) * dy) / l2 : 0;
            t = std::min(1.0, std::max(0.0, t));
            best = std::min(best, std::hypot(px - (w.ax + t * dx), py - (w.ay + t * dy)));
        }
        return best;
    };
    std::mt19937_64 rng((uint64_t)c.seed * 2654435761ull + 12345ull);
    auto U = [&](double a, double b) { return a + (b - a) * std::uniform_real_distribution<double>(0, 1)(rng); };
    // a closed outline makes "inside" meaningful; for open scenes anything inside the bounding box is allowed
    int hits = 0;
    for (int i = 0; i < 200; ++i) hits += inside(U(x0, x1), U(y0, y1));
    const bool useInside = hits >= 10;
    const int room = std::max(0, maxTotalWalls - (int)s.walls.size());
    const int want = std::min(c.count, room);
    auto clear = [&](double px, double py) {
        for (const auto& t : s.sources) if (std::hypot(px - t.pos.x, py - t.pos.y) < c.minDist) return false;
        for (const auto& t : s.receivers) if (std::hypot(px - t.pos.x, py - t.pos.y) < c.minDist) return false;
        return true;
    };
    const bool defaultMat = c.material.empty() || c.material == "Furniture_clutter";
    Material baseMat = presetByName("Furniture_clutter");
    if (!defaultMat) {
        bool found = false;
        for (const auto& sm : s.mats) if (sm.name == c.material) { baseMat = sm; found = true; break; }
        if (!found) {
            const int pi = presetIndexByName(c.material);
            if (pi >= 0) baseMat = surfacePresets()[(size_t)pi];
        }
    }
    int made = 0;
    for (int tries = 0; made < want && tries < want * 80; ++tries) {
        const double px = U(x0, x1), py = U(y0, y1);
        if (useInside && !inside(px, py)) continue;
        if (distWall(px, py) < 0.25 || !clear(px, py)) continue;
        const double len = U(c.minLen, std::max(c.minLen, c.maxLen)), ang = U(0, kPi), hx = 0.5 * len * std::cos(ang), hy = 0.5 * len * std::sin(ang);
        const double ax = px - hx, ay = py - hy, bx = px + hx, by = py + hy;
        if (useInside && (!inside(ax, ay) || !inside(bx, by))) continue;
        if (distWall(ax, ay) < 0.1 || distWall(bx, by) < 0.1) continue;
        Material m = baseMat;
        m.name = "Clutter";
        m.cls = defaultMat ? SC_Furniture : baseMat.cls;
        const double tl0 = U(c.tlMin, std::max(c.tlMin, c.tlMax));
        for (int b = 0; b < NB; ++b) {
            m.alpha[(size_t)b] = std::min(0.95, m.alpha[(size_t)b] * U(0.7, 1.3));
            m.tau[(size_t)b] = tlToTau(tl0 + 0.5 * b);
            if (m.alpha[(size_t)b] + m.tau[(size_t)b] > 1.0) m.alpha[(size_t)b] = 1.0 - m.tau[(size_t)b];
        }
        if (defaultMat) {
            m.scatter = U(0.3, 0.7);
            m.scatterHf = U(0.7, 0.95);
        } else {
            const double baseSc = std::clamp(baseMat.scatter, 0.02, 0.95);
            const double baseScHf = baseMat.scatterHf >= 0 ? std::clamp(baseMat.scatterHf, baseSc, 0.95) : baseSc;
            m.scatter = std::clamp(baseSc * U(0.8, 1.2), 0.02, 0.95);
            m.scatterHf = std::clamp(std::max(m.scatter, baseScHf * U(0.85, 1.15)), m.scatter, 0.95);
        }
        out.mats.push_back(m);
        // objects stand on the floor and have their own height: higher sources/listeners hear straight over them
        out.walls.push_back(Wall{ax, ay, bx, by, (int)out.mats.size() - 1, 0.0, U(c.hMin, std::max(c.hMin, c.hMax))});
        ++made;
    }
    return out;
}

// Drops materials no wall/floor/ceiling/state key uses and renumbers the rest.
inline void compactMaterials(Scene& s) {
    std::vector<int> remap(s.mats.size(), -1);
    std::vector<Material> keep;
    auto take = [&](int& idx) {
        if (idx < 0 || idx >= (int)s.mats.size()) return;
        if (remap[(size_t)idx] < 0) { remap[(size_t)idx] = (int)keep.size(); keep.push_back(s.mats[(size_t)idx]); }
        idx = remap[(size_t)idx];
    };
    for (auto& w : s.walls) take(w.mat);
    take(s.floorMat);
    take(s.ceilMat);
    for (auto& z : s.floorZones) take(z.mat);
    for (auto& z : s.ceilZones) take(z.mat);
    for (auto& ax : s.stateAxes)
        for (auto& k : ax.keys)
            for (auto& ov : k.overrides) {
                if (ov.targetKind == StateOverrideTarget::Material) take(ov.targetMat);
                take(ov.mat);
            }
    s.mats = keep;
}

// Builds the effective static scene for a given state key: a copy of `s` with that key's material overrides applied
// (material->material rules match the base key-0 materials first; group->material rules apply on top and take priority),
// with `stateAxes` cleared in the copy. Used by StateBank (C1) and endpoint tests.
inline bool tryBuildStateKeyScene(const Scene& s, int axisId, int keyIndex, Scene& out,
                                  StateValidationResult* err = nullptr, bool compact = false) {
    auto fail = [&](const char* code, std::string msg) {
        if (err) *err = {false, code, std::move(msg)};
        return false;
    };
    const StateAxis* ax = findStateAxis(s, axisId);
    if (!ax) return fail("state-axis-not-found", "State axis " + std::to_string(axisId) + " does not exist");
    const StateKey* key = findStateKey(*ax, keyIndex);
    if (!key) return fail("state-key-not-found", "State key " + std::to_string(keyIndex) + " does not exist");
    Scene res = s;
    if (keyIndex != 0) {
        // Pass 1: material -> material overrides (matched against base key 0 materials).
        for (const auto& ov : key->overrides) {
            if (ov.targetKind != StateOverrideTarget::Material) continue;
            if (ov.targetMat < 0 || ov.targetMat >= (int)res.mats.size() || ov.mat < 0 || ov.mat >= (int)res.mats.size())
                return fail("state-unknown-material", "Invalid material index in state override");
            for (size_t i = 0; i < s.walls.size(); ++i)
                if (s.walls[i].mat == ov.targetMat) res.walls[i].mat = ov.mat;
            if (s.floorMat == ov.targetMat) res.floorMat = ov.mat;
            if (s.ceilMat == ov.targetMat) res.ceilMat = ov.mat;
            for (size_t i = 0; i < s.floorZones.size(); ++i)
                if (s.floorZones[i].mat == ov.targetMat) res.floorZones[i].mat = ov.mat;
            for (size_t i = 0; i < s.ceilZones.size(); ++i)
                if (s.ceilZones[i].mat == ov.targetMat) res.ceilZones[i].mat = ov.mat;
        }
        // Pass 2: group -> material overrides (specific surface group takes priority over broad material swap).
        for (const auto& ov : key->overrides) {
            if (ov.targetKind != StateOverrideTarget::Group) continue;
            if (ov.mat < 0 || ov.mat >= (int)res.mats.size())
                return fail("state-unknown-material", "Invalid material index in state override");
            if (ov.targetGroup.empty()) continue;
            for (size_t i = 0; i < s.walls.size(); ++i)
                if (s.walls[i].editor.group == ov.targetGroup) res.walls[i].mat = ov.mat;
            if (s.floorEditor.group == ov.targetGroup) res.floorMat = ov.mat;
            if (s.ceilEditor.group == ov.targetGroup) res.ceilMat = ov.mat;
            for (size_t i = 0; i < s.floorZones.size(); ++i)
                if (s.floorZones[i].editor.group == ov.targetGroup) res.floorZones[i].mat = ov.mat;
            for (size_t i = 0; i < s.ceilZones.size(); ++i)
                if (s.ceilZones[i].editor.group == ov.targetGroup) res.ceilZones[i].mat = ov.mat;
        }
    }
    res.stateAxes.clear();
    if (compact) compactMaterials(res);
    out = std::move(res);
    if (err) *err = {true, {}, {}};
    return true;
}

inline Scene buildStateKeyScene(const Scene& s, int axisId, int keyIndex, bool compact = false) {
    Scene out;
    StateValidationResult err;
    if (!tryBuildStateKeyScene(s, axisId, keyIndex, out, &err, compact))
        throw SceneStateError(err.reasonCode, err.message + " [" + err.reasonCode + "]");
    return out;
}

// Text form of a scene that parseScene() reads back (every referenced material is written once; names are tokens).
inline std::string serializeScene(const Scene& s,int significantDigits=6,int coordinateDigits=0) {
    std::ostringstream o;
    o.imbue(std::locale::classic());  // scene text in both .txt and format 2 presets uses decimal dots
    o.precision(significantDigits);
    auto tok = [](std::string n) {
        for (char& c : n) if (c == ' ' || c == '\t' || c == '#') c = '_';
        return n.empty() ? std::string("mat") : n;
    };
    o << "sr " << s.sr << "\nlength " << s.length << "\nheight " << s.height << "\ntemp " << s.tempC << "\nhumidity " << s.humidity
      << "\norder " << s.order << "\nrays " << s.rays << "\nseed " << s.seed << "\ndetect_radius " << s.detectRadius << "\n";
    std::vector<int> used;
    auto use = [&](int m) {
        if (m >= 0 && m < (int)s.mats.size() && std::find(used.begin(), used.end(), m) == used.end()) used.push_back(m);
    };
    for (auto& w : s.walls) use(w.mat);
    use(s.floorMat);
    use(s.ceilMat);
    for (auto& z : s.floorZones) use(z.mat);
    for (auto& z : s.ceilZones) use(z.mat);
    for (const auto& ax : s.stateAxes)
        for (const auto& k : ax.keys)
            for (const auto& ov : k.overrides) {
                if (ov.targetKind == StateOverrideTarget::Material) use(ov.targetMat);
                use(ov.mat);
            }
    std::map<int, std::string> name;
    for (int m : used) {
        std::string n = tok(s.mats[(size_t)m].name);
        for (auto& kv : name) if (kv.second == n) n += "_" + std::to_string(m);
        name[m] = n;
        const Material& mt = s.mats[(size_t)m];
        o << "material " << n;
        for (int b = 0; b < NB; ++b) o << ' ' << mt.alpha[b];
        o << ' ' << mt.scatter << ' ' << (mt.scatterHf < 0 ? mt.scatter : mt.scatterHf) << "\n";
        o << "class " << n << ' ' << mt.cls << "\n";
        bool any = false;
        for (int b = 0; b < NB; ++b) any |= mt.tau[b] > 0;
        if (any) {
            o << "transmit " << n;
            for (int b = 0; b < NB; ++b) o << ' ' << tauToTl(mt.tau[b]);
            o << "\n";
        }
    }
    // The line is also written for count 0 when minDist or material is not the default, so the setting is not lost. minDist is the
    // 9th token and material is the optional 10th token (0.5.2); older parsers read token by token and ignore trailing tokens.
    const bool customClutterMat = !s.clutter.material.empty() && s.clutter.material != "Furniture_clutter";
    if (s.clutter.count > 0 || s.clutter.minDist != ClutterCfg{}.minDist || customClutterMat) {
        o << "clutter " << s.clutter.count << ' ' << s.clutter.minLen << ' ' << s.clutter.maxLen << ' ' << s.clutter.tlMin << ' ' << s.clutter.tlMax << ' ' << s.clutter.seed << ' '
          << s.clutter.hMin << ' ' << s.clutter.hMax << ' ' << s.clutter.minDist;
        if (customClutterMat) o << ' ' << tok(s.clutter.material);
        o << "\n";
    }
    if (!s.diffraction) o << "diffraction 0\n";
    if (s.roughness > 0) o << "roughness " << s.roughness << ' ' << s.roughSeed << "\n";
    o << "floor " << name[s.floorMat] << "\nceiling " << (s.ceilMat < 0 ? std::string("open") : name[s.ceilMat]) << "\n";
    o << "#@verbroom-editor-v2 ceilingExtent " << (s.ceilingInfinite ? "infinite" : "walls") << "\n";
    for (int ceiling = 0; ceiling < 2; ++ceiling)
        for (auto& z : ceiling ? s.ceilZones : s.floorZones) {
            o << "zone " << (ceiling ? "ceiling " : "floor ") << (z.mat < 0 ? std::string("open") : name[z.mat]);
            if (z.z >= 0) o << " at " << z.z;
            if (coordinateDigits > 0) o.precision(coordinateDigits);
            for (auto& p : z.poly) o << ' ' << p.first << ' ' << p.second;
            o.precision(significantDigits);
            o << "\n";
        }
    for (auto& w : s.walls) {
        if (coordinateDigits > 0) o.precision(coordinateDigits);
        o << "wall " << w.ax << ' ' << w.ay << ' ' << w.bx << ' ' << w.by << ' ' << name[w.mat];
        o.precision(significantDigits);
        if (w.z0 != 0 || w.z1 < 1e8) o << ' ' << w.z0 << ' ' << std::min(w.z1, 1e6);  // only when the wall is not full height
        o << "\n";
    }
    if (s.hasListener) o << "listener " << s.listenerPos.x << ' ' << s.listenerPos.y << ' ' << s.listenerPos.z << ' ' << s.listenerYaw << "\n";
    for (auto& t : s.sources) {
        o << "source " << tok(t.name) << ' ' << t.pos.x << ' ' << t.pos.y << ' ' << t.pos.z << ' ' << t.azimuthDeg << ' ' << t.pattern << ' ' << t.gainDb << ' ' << t.elevationDeg;
        if (!t.instrument.empty() && t.instrument != "none") {
            o << " instrument=" << tok(t.instrument) << " instrumentAmount=" << t.instrumentAmount;
            if (t.aimAzDeg != 0.0) o << " aimAzDeg=" << t.aimAzDeg;
            if (t.aimElDeg != 0.0) o << " aimElDeg=" << t.aimElDeg;
            if (t.aimRollDeg != 0.0) o << " aimRollDeg=" << t.aimRollDeg;
        }
        o << "\n";
    }
    for (auto& t : s.receivers) o << "receiver " << tok(t.name) << ' ' << t.pos.x << ' ' << t.pos.y << ' ' << t.pos.z << ' ' << t.azimuthDeg << ' ' << t.pattern << ' ' << t.gainDb << ' ' << t.elevationDeg << "\n";
    auto editorTag = [&](const char* kind, int index, SurfaceTag tag) {
        for (auto* text : {&tag.name, &tag.group})
            for (char& c : *text) if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (tag.name.empty() && tag.group.empty() && !tag.hidden && !tag.locked) return;
        o << "#@verbroom-editor-v1 " << kind << ' ' << index << ' ' << std::quoted(tag.name) << ' '
          << std::quoted(tag.group) << ' ' << tag.hidden << ' ' << tag.locked << "\n";
    };
    editorTag("floor", 0, s.floorEditor); editorTag("ceiling", 0, s.ceilEditor);
    for (size_t i = 0; i < s.walls.size(); ++i) editorTag("wall", (int)i, s.walls[i].editor);
    for (size_t i = 0; i < s.floorZones.size(); ++i) editorTag("floor-zone", (int)i, s.floorZones[i].editor);
    for (size_t i = 0; i < s.ceilZones.size(); ++i) editorTag("ceiling-zone", (int)i, s.ceilZones[i].editor);
    if (std::any_of(s.layerModes.begin(), s.layerModes.end(), [](int m) { return m != 0; })) {
        o << "#@verbroom-editor-v2 layers";
        for (int m : s.layerModes) o << ' ' << (m < 0 || m > 2 ? 0 : m);
        o << "\n";
    }
    if (!s.portals.empty()) {  // nothing at all is written without portals (older scene text stays byte-identical)
        const std::streamsize keepPrecision = o.precision(std::numeric_limits<double>::max_digits10);
        for (const Portal& p : s.portals) {
            // The type token stays `echo` for every portal (older builds drop unknown types); only a portal that is not a plain
            // Echo adds the module keys (all of them, so the line alone describes the chain).
            o << "#@verbroom-editor-v2 portal " << p.id << " echo " << std::quoted(sanitizePortalName(p.name))
              << " enabled=" << (p.enabled ? 1 : 0) << " x=" << p.pos.x << " y=" << p.pos.y << " z=" << p.pos.z << " az=" << p.azimuthDeg
              << " width=" << p.widthM << " level=" << p.levelDb << " delayMode=" << echoDelayModeName(p.echo.delayMode)
              << " delayMs=" << p.echo.delayMs << " feedback=" << p.echo.feedback << " taps=" << p.echo.taps << " diffusion=" << p.echo.diffusion
              << " damping=" << p.echo.damping << " spread=" << p.echo.spread << " modDepth=" << p.echo.modDepth;
            if (!portalIsPlainEcho(p)) {
                o << " echoOn=" << (p.echo.enabled ? 1 : 0) << " dispOn=" << (p.disp.enabled ? 1 : 0) << " dispLen=" << p.disp.lengthMs
                  << " dispCentre=" << p.disp.centreHz << " dispWidth=" << p.disp.widthOct << " dispDir=" << dispersionDirectionName(p.disp.direction)
                  << " dispBuild=" << (p.disp.buildUp ? 1 : 0) << " order=";
                for (int k = 0; k < kPortalModules; ++k) o << (k ? "," : "") << portalModuleName(p.order[(size_t)k]);
            }
            o << "\n";
        }
        o.precision(keepPrecision);
    }
    if (!s.stateAxes.empty()) {  // nothing at all is written without state axes (older scene text stays byte-identical)
        const std::streamsize keepPrecision = o.precision(std::numeric_limits<double>::max_digits10);
        for (const StateAxis& ax : s.stateAxes) {
            o << "#@verbroom-editor-v2 stateAxis " << ax.id << ' ' << std::quoted(sanitizeStateName(ax.name, "State"))
              << " interp " << stateInterpName(ax.interp) << " minMs " << ax.minMs << "\n";
            std::vector<const StateKey*> sortedKeys;
            sortedKeys.reserve(ax.keys.size());
            for (const auto& k : ax.keys) sortedKeys.push_back(&k);
            std::stable_sort(sortedKeys.begin(), sortedKeys.end(), [](const StateKey* a, const StateKey* b) {
                if (a->pos != b->pos) return a->pos < b->pos;
                return a->index < b->index;
            });
            for (const StateKey* kp : sortedKeys) {
                o << "#@verbroom-editor-v2 stateKey " << ax.id << ' ' << kp->index << ' '
                  << std::quoted(sanitizeStateName(kp->name, kp->index == 0 ? "Base" : "Key"))
                  << " pos " << kp->pos << "\n";
            }
            for (const StateKey* kp : sortedKeys) {
                if (kp->index == 0) continue;
                for (const StateOverride& ov : kp->overrides) {
                    auto itMat = name.find(ov.mat);
                    if (itMat == name.end()) continue;
                    if (ov.targetKind == StateOverrideTarget::Group) {
                        o << "#@verbroom-editor-v2 stateSet " << ax.id << ' ' << kp->index << " group "
                          << std::quoted(sanitizeStateGroup(ov.targetGroup)) << ' ' << itMat->second << "\n";
                    } else {
                        auto itTarget = name.find(ov.targetMat);
                        if (itTarget == name.end()) continue;
                        o << "#@verbroom-editor-v2 stateSet " << ax.id << ' ' << kp->index << " material "
                          << itTarget->second << ' ' << itMat->second << "\n";
                    }
                }
            }
        }
        o.precision(keepPrecision);
    }
    return o.str();
}

inline Scene loadScene(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open scene file: " + path);
    return parseScene(in, path);
}

// Uniform authoring/effective geometry scale. Caller selects origin and legacy height limits.
// Furniture dimensions, physical microphone spacing, materials and air are unchanged.
inline void scaleRoomGeometry(Scene& s, double f, double cx=0, double cy=0, bool heights=true) {
    if(f==1.)return;
    for(auto& w:s.walls) {
        w.ax=cx+(w.ax-cx)*f;w.ay=cy+(w.ay-cy)*f;
        w.bx=cx+(w.bx-cx)*f;w.by=cy+(w.by-cy)*f;
        if(heights){w.z0*=f;if(w.z1<1e8)w.z1*=f;}
    }
    for(auto* zones:{&s.floorZones,&s.ceilZones})for(auto& z:*zones) {
        for(auto& p:z.poly){p.first=cx+(p.first-cx)*f;p.second=cy+(p.second-cy)*f;}
        if(heights&&z.z>=0)z.z*=f;
    }
    for(auto& p:s.portals) {  // echo portals follow the room: position, aperture width and (with heights) elevation
        p.pos.x=cx+(p.pos.x-cx)*f;p.pos.y=cy+(p.pos.y-cy)*f;
        p.widthM=std::min(std::max(p.widthM*f,0.5),40.0);
        if(heights)p.pos.z=std::min(std::max(p.pos.z*f,0.0),30.0);
    }
    if(heights)s.height*=f;
}
}  // namespace verb
