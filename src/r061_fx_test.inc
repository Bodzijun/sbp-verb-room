// R061-D4: FX portal modules (Echo, Dispersion, order, Build-up). VERB_ONLY_R061_FX=1 runs the DSP / scene checks;
// VERB_R061_AUDIO=<dir> also writes a few control WAVs (48 kHz, 24-bit) and group-delay tables for the plots.
// Included from rt_test.cpp after e10_test.inc. Replaces the R061-D1 Dispersive-portal checks.
#include "dispersion.hpp"
#include <complex>
#include <cstring>
#include <fstream>

namespace r061fx {

constexpr double kPiT = 3.14159265358979323846;

static Scene clearing(double sr = 48000) {  // open clearing: grass, open sky, far absorbing boundary
    Scene sc;
    sc.sr = sr;
    sc.length = 0.6;
    sc.height = 30.0;
    sc.order = 1;
    sc.mats = surfacePresets();
    const int ab = presetIndexByName("Absorber");
    sc.floorMat = presetIndexByName("Grass");
    sc.ceilMat = -1;
    sc.ceilingInfinite = true;
    sc.walls = {{0, 0, 80, 0, ab}, {80, 0, 80, 80, ab}, {80, 80, 0, 80, ab}, {0, 80, 0, 0, ab}};
    Transducer src;
    src.name = "S";
    src.pos = {44.0, 40.0, 1.6};
    src.azimuthDeg = 180.0;
    sc.sources.push_back(src);
    sc.hasListener = true;
    sc.listenerPos = {40.0, 40.0, 1.5};
    sc.listenerYaw = 0.0;
    ReceiverArrayOptions opts;
    opts.spacingM = 2.4;
    opts.centerForwardM = 1.6;
    sc.receivers = makeReceiverArray(Layout::StereoORTF, sc.listenerPos, 0.1, 2, opts);
    return sc;
}
// The D1 "Treeline" portal: 24 m to the left-front of the listener, facing it.
struct Fx { bool echo = true, disp = false; double lenMs = 15, centre = 1000, width = 3; DispersionDirection dir = DispersionDirection::Down; bool build = false, dispFirst = false; };
static Portal treeline(const Fx& f) {
    Portal p;
    p.id = 1;
    p.name = "Treeline";
    p.pos = {48.0, 64.0, 4.0};
    p.azimuthDeg = -105.0;
    p.widthM = 14.0;
    p.levelDb = 0.0;
    p.echo.enabled = f.echo;
    p.echo.delayMs = 40.0;
    p.echo.feedback = 0.30;
    p.echo.taps = 4;
    p.disp.enabled = f.disp;
    p.disp.lengthMs = f.lenMs;
    p.disp.centreHz = f.centre;
    p.disp.widthOct = f.width;
    p.disp.direction = f.dir;
    p.disp.buildUp = f.build;
    if (f.dispFirst) p.order = {PortalModule::Dispersion, PortalModule::Echo};
    return p;
}
static void cleanEcho(Portal& p) { p.echo.feedback = 0; p.echo.taps = 1; p.echo.diffusion = 0; p.echo.spread = 0; p.echo.modDepth = 0; }
static EngineConfig cfg() {
    EngineConfig c;
    c.erOrder = 1;
    c.tailRays = 4000;
    c.tailThread = false;
    return c;
}
using Out = std::vector<std::vector<float>>;
static Out render(Engine& eng, const std::vector<float>& in, int block) {
    const int R = eng.numReceivers();
    const size_t N = in.size();
    Out out((size_t)R, std::vector<float>(N, 0.f));
    std::vector<float*> op((size_t)R);
    for (size_t pos = 0; pos < N; pos += (size_t)block) {
        const int m = (int)std::min<size_t>((size_t)block, N - pos);
        const float* ip[1] = {in.data() + pos};
        for (int r = 0; r < R; ++r) op[(size_t)r] = out[(size_t)r].data() + pos;
        eng.process(ip, op.data(), m);
    }
    return out;
}
static Out renderScene(const Scene& s, const std::vector<float>& in, int block) { Engine e(s, cfg()); return render(e, in, block); }
static std::vector<float> click(size_t n) { std::vector<float> v(n, 0.f); v[0] = 1.f; return v; }
static std::vector<float> noiseBurst(size_t n, double sr, double sec, uint32_t seed = 7) {
    std::vector<float> v(n, 0.f);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> u(-0.5f, 0.5f);
    const size_t m = std::min(n, (size_t)(sec * sr));
    for (size_t i = 0; i < m; ++i) {
        const double env = std::min(1.0, std::min(i, m - i) / (0.002 * sr));
        v[i] = (float)(u(rng) * env);
    }
    return v;
}
static std::vector<float> diff(const Out& a, const Out& b, int ch) {
    std::vector<float> d(a[(size_t)ch].size());
    for (size_t i = 0; i < d.size(); ++i) d[i] = a[(size_t)ch][i] - b[(size_t)ch][i];
    return d;
}
static uint64_t hashOut(const Out& o) {
    uint64_t h = 1469598103934665603ull;
    for (const auto& ch : o)
        for (float f : ch) {
            uint32_t u; std::memcpy(&u, &f, 4);
            for (int k = 0; k < 4; ++k) { h ^= (u >> (8 * k)) & 0xffu; h *= 1099511628211ull; }
        }
    return h;
}
static bool writeWav24(const std::string& path, const Out& o, int sr) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    const uint32_t ch = (uint32_t)o.size(), n = (uint32_t)o[0].size(), bytes = n * ch * 3;
    auto u32 = [&](uint32_t v) { f.put((char)(v & 255)); f.put((char)((v >> 8) & 255)); f.put((char)((v >> 16) & 255)); f.put((char)(v >> 24)); };
    auto u16 = [&](uint16_t v) { f.put((char)(v & 255)); f.put((char)(v >> 8)); };
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16); u16(1); u16((uint16_t)ch); u32((uint32_t)sr);
    u32((uint32_t)sr * ch * 3); u16((uint16_t)(ch * 3)); u16(24); f.write("data", 4); u32(bytes);
    for (uint32_t i = 0; i < n; ++i)
        for (uint32_t c = 0; c < ch; ++c) {
            const double v = std::max(-1.0, std::min(1.0, (double)o[c][i]));
            const int32_t q = (int32_t)std::lround(v * 8388607.0);
            f.put((char)(q & 255)); f.put((char)((q >> 8) & 255)); f.put((char)((q >> 16) & 255));
        }
    return (bool)f;
}
// group delay (s) of x at f from the phase slope of its DTFT (x is a portal-only impulse response)
static double gdAt(const std::vector<float>& x, double f, double sr, size_t i0 = 0, size_t i1 = (size_t)-1) {
    i1 = std::min(i1, x.size());
    auto dtft = [&](double fq) {
        std::complex<double> acc = 0;
        const std::complex<double> rot = std::polar(1.0, -2 * kPiT * fq / sr);
        std::complex<double> zz = std::polar(1.0, -2 * kPiT * fq / sr * (double)i0);
        for (size_t i = i0; i < i1; ++i) { acc += (double)x[i] * zz; zz *= rot; if ((i & 4095) == 4095) zz /= std::abs(zz); }
        return acc;
    };
    const double dl = 0.5;
    return -std::arg(dtft(f + dl) * std::conj(dtft(f - dl))) / (2 * kPiT * 2 * dl);
}
static double smoothedGd(const DispersionDesign& d, double f, double sr) {  // 1/3-octave mean, samples
    double m = 0; int c = 0;
    for (double q = f / std::pow(2.0, 1.0 / 6.0); q <= f * std::pow(2.0, 1.0 / 6.0); q *= std::pow(2.0, 1.0 / 96.0), ++c)
        m += dispersionGroupDelay(d, 2 * kPiT * q / sr);
    return m / c;
}

// The R061-D1 design (3 octaves ending at the corner, 64 sections, 30 ms at amount 1), kept here as the reference for the
// legacy mapping of D1 test scenes.
static DispersionDesign d1Design(double amount, double cornerHz, bool up, double sr) {
    if (!(amount > 0.0)) return {};
    const double fc = std::min({std::max(cornerHz, 100.0), 8000.0, 0.40 * sr});
    double flo, fhi;
    if (!up) { flo = fc; fhi = std::max(fc * 1.25, std::min(fc * 8.0, 0.45 * sr)); }
    else     { flo = std::min(fc / 1.25, std::max(fc / 8.0, 20.0)); fhi = fc; }
    const double wlo = 2.0 * kPiT * flo / sr, whi = 2.0 * kPiT * fhi / sr, L = std::log(whi / wlo);
    const double GT = up ? (whi * std::log(whi / wlo) - (whi - wlo)) / L : ((whi - wlo) - wlo * std::log(whi / wlo)) / L;
    const double ts = std::min(amount, 1.0) * std::min(0.030 * sr, 64 * 2.0 * kPiT / GT);
    return designDispersionBand(flo, fhi, up, ts, sr);
}

// ---- (a) magnitude, (b) group delay: centre, symmetry, direction, length; (c) length 0; section / length table
static void designChecks() {
    double worstMagDb = 0.0;
    int designs = 0;
    for (double sr : {44100.0, 48000.0, 96000.0})
        for (bool up : {false, true})
            for (double hz : {100.0, 1000.0, 8000.0})
                for (double w : {0.5, 3.0, 6.0})
                    for (double len : {5.0, 100.0}) {
                        const DispersionDesign d = designDispersion(len, hz, w, up, sr);
                        ++designs;
                        const size_t N = (size_t)1 << 17;
                        std::vector<double> st(kDispStateStride, 0.0), h(N);
                        for (size_t i = 0; i < N; ++i) h[i] = dispersionTick(d, st.data(), i == 0 ? 1.0 : 0.0);
                        for (double f = 31.25; f < 0.49 * sr; f *= 1.6) {
                            const std::complex<double> rot = std::polar(1.0, -2.0 * kPiT * f / sr);
                            std::complex<double> z(1.0, 0.0), acc(0.0, 0.0);
                            for (size_t i = 0; i < N; ++i) { acc += h[i] * z; z *= rot; if ((i & 4095) == 4095) z /= std::abs(z); }
                            worstMagDb = std::max(worstMagDb, std::fabs(20.0 * std::log10(std::abs(acc))));
                        }
                    }
    std::printf("  FX design: %d cascades, worst |magnitude| %.3g dB (impulse of the real code)\n", designs, worstMagDb);
    check(worstMagDb <= 1e-3, "FX (a) cascade magnitude = 1 +- 1e-3 dB (centre 100/1000/8000 x width 0.5/3/6 x length 5/100 ms x Down/Up x 44.1/48/96 kHz)");

    // (b) at 48 kHz: band symmetric about the centre (octaves), last edge arrives Length later than the first, the centre
    // arrives at about half the chirp, the delay is monotonic across the band in the chosen direction
    const double sr = 48000;
    int monoBad = 0, monoChecked = 0, symBad = 0, lenBad = 0, midBad = 0, lenChecked = 0, fewSections = 0, dirBad = 0;
    double worstLenErr = 0, worstMid = 0, worstSym = 0, worstReversal = 0;
    for (bool up : {false, true})
        for (double hz : {300.0, 1000.0, 2000.0})
            for (double w : {1.0, 3.0, 6.0})
                for (double len : {10.0, 30.0, 60.0}) {
                    const DispersionDesign d = designDispersion(len, hz, w, up, sr);
                    if (d.n < 8) { ++fewSections; continue; }  // time x bandwidth too small for a sweep: a short "ring", checked by (a) only
                    const double sym = std::max(std::fabs(std::log2(d.loHz * d.hiHz / (hz * hz))), std::fabs(std::log2(d.hiHz / d.loHz) - w));
                    const bool clamped = d.loHz <= kDispBandMinHz * 1.0001 || d.hiHz >= 0.45 * sr * 0.9999;
                    if (!clamped) { worstSym = std::max(worstSym, sym); symBad += sym > 1e-9; }
                    // the test's own measure: 1/3-octave smoothed group delay on a 1/12-octave grid across the band
                    double mx = -1e300, mn = 1e300, fMx = 0, fMn = 0;
                    for (double f = d.loHz; f <= d.hiHz * 1.0001; f *= std::pow(2.0, 1.0 / 12.0)) {
                        const double v = smoothedGd(d, f, sr);
                        if (v > mx) { mx = v; fMx = f; }
                        if (v < mn) { mn = v; fMn = f; }
                    }
                    const double spreadMs = (mx - mn) / sr * 1e3, fc = std::sqrt(d.loHz * d.hiHz);
                    dirBad += up ? !(fMx > fc && fMn < fc) : !(fMx < fc && fMn > fc);
                    if (d.chirpSec * 1e3 >= 0.97 * len) {  // not capped by the section budget
                        ++lenChecked;
                        const double err = std::fabs(spreadMs - len);
                        worstLenErr = std::max(worstLenErr, err / len);
                        lenBad += err > std::max(0.10 * len, 1.0);
                        if (err > std::max(0.10 * len, 1.0))
                            std::printf("    length miss: %s %.0f Hz W%.0f %.0f ms (%d sections): %.2f ms\n", up ? "Up" : "Down", hz, w, len, d.n, spreadMs);
                    }
                    if (!clamped) {
                        const double mid = (smoothedGd(d, fc, sr) - mn) / (mx - mn);
                        worstMid = std::max(worstMid, std::fabs(mid - 0.5));
                        midBad += std::fabs(mid - 0.5) > 0.2;
                        if (std::fabs(mid - 0.5) > 0.2)
                            std::printf("    centre miss: %s %.0f Hz W%.0f %.0f ms (%d sections): %.3f\n", up ? "Up" : "Down", hz, w, len, d.n, mid);
                    }
                    const double a = d.loHz * std::pow(2.0, 0.34), b = d.hiHz / std::pow(2.0, 0.34);
                    if (b > a * 1.4) {
                        ++monoChecked;
                        double prev = up ? -1e300 : 1e300, worstRev = 0;
                        for (double f = a; f <= b; f *= std::pow(2.0, 0.25)) {
                            const double m = smoothedGd(d, f, sr);
                            worstRev = std::max(worstRev, (up ? prev - m : m - prev) / (mx - mn));
                            prev = m;
                        }
                        worstReversal = std::max(worstReversal, worstRev);
                        if (worstRev > 0.05) {
                            ++monoBad;
                            std::printf("    not monotonic: %s %.0f Hz W%.0f %.0f ms (%d sections): reversal %.1f %% of the chirp\n", up ? "Up" : "Down", hz, w,
                                        len, d.n, 100 * worstRev);
                        }
                    }
                }
    std::printf("  FX (b) 54 designs @48k (%d with < 8 sections skipped: a ring, not a sweep): band symmetry worst %.2g oct; chirp length worst rel. error "
                "%.3f over %d uncapped; centre arrives at 0.5 +- %.3f of the chirp; %d/%d sweeps not monotonic (worst reversal %.1f %% of the chirp); "
                "%d with the wrong direction\n", fewSections, worstSym, worstLenErr, lenChecked, worstMid, monoBad, monoChecked, 100 * worstReversal, dirBad);
    check(symBad == 0, "FX (b) the swept band is centre * 2^(+-Width/2) (symmetric in octaves about Frequency) when not clamped");
    check(lenBad == 0 && lenChecked >= 20, "FX (b) chirp length = Length: spread of the 1/3-octave group delay across the band (uncapped designs, 10 % / 1 ms)");
    check(dirBad == 0, "FX (b) direction: Down - the last arrival is below the centre, the first above it; Up - the reverse");
    check(midBad == 0, "FX (b) the centre frequency arrives at about half the chirp (+-0.2, unclamped bands)");
    check(monoBad == 0 && monoChecked > 20, "FX (b) group delay is monotonic across the band (ripple < 5 % of the chirp): Down later toward the bottom (pitch falls), Up toward the top (pitch rises)");
    // width really widens: wider band -> more sections for the same length
    {
        const DispersionDesign n1 = designDispersion(30, 1000, 1, false, sr), n3 = designDispersion(30, 1000, 3, false, sr), n6 = designDispersion(30, 1000, 6, false, sr);
        std::printf("  FX width 1/3/6 oct (30 ms, 1 kHz, Down): %d / %d / %d sections, bands %.0f..%.0f / %.0f..%.0f / %.0f..%.0f Hz\n", n1.n, n3.n, n6.n,
                    n1.loHz, n1.hiHz, n3.loHz, n3.hiHz, n6.loHz, n6.hiHz);
        check(n1.n < n3.n && n3.n < n6.n, "FX (b) Width widens the band (more sections for the same Length)");
    }
    // (c) Length 0 designs nothing
    check(designDispersion(0.0, 1000, 3, false, sr).n == 0 && designDispersion(0.0, 300, 6, true, sr).n == 0, "FX (c) Length 0 = no sections (transparent)");
    // the budget table (48 kHz): sections and the designed chirp for the full Length
    std::printf("  FX budget table @48k (Length %.0f ms; n sections / designed chirp ms):\n", kDispLengthMaxMs);
    std::printf("    centre   width |   Down          |   Up\n");
    int capped = 0, total = 0;
    for (double hz : {100.0, 300.0, 1000.0, 2000.0, 4000.0, 8000.0})
        for (double w : {1.0, 3.0, 6.0}) {
            const DispersionDesign dn = designDispersion(kDispLengthMaxMs, hz, w, false, sr), du = designDispersion(kDispLengthMaxMs, hz, w, true, sr);
            const DispersionDesign dn60 = designDispersion(60, hz, w, false, sr), du60 = designDispersion(60, hz, w, true, sr);
            std::printf("    %6.0f  %4.1f  | %3d / %6.1f   | %3d / %6.1f    (60 ms: %5.1f / %5.1f)\n", hz, w, dn.n, dn.chirpSec * 1e3, du.n, du.chirpSec * 1e3,
                        dn60.chirpSec * 1e3, du60.chirpSec * 1e3);
            total += 2; capped += (dn.chirpSec * 1e3 < kDispLengthMaxMs - 1e-6) + (du.chirpSec * 1e3 < kDispLengthMaxMs - 1e-6);
        }
    std::printf("  FX budget: %d of %d (centre, width, direction) combinations are capped below %.0f ms by %d sections\n", capped, total, kDispLengthMaxMs, kDispMaxSections);
    {
        const DispersionDesign a = designDispersion(60, 1000, 3, false, sr), b = designDispersion(60, 1000, 3, true, sr);
        std::printf("  FX 60 ms at 1000 Hz / W3: Down %d sections %.2f ms, Up %d sections %.2f ms\n", a.n, a.chirpSec * 1e3, b.n, b.chirpSec * 1e3);
        check(std::fabs(a.chirpSec - 0.060) < 0.0015 && std::fabs(b.chirpSec - 0.060) < 0.0015, "FX 60 ms at the default centre / width is reachable in both directions (budget)");
    }
    // legacy D1 mapping: same band and direction; the length is now the real one (the D1 density design reached only
    // 65-80 % of its nominal 30 ms x amount, and its 64-section cap shortened high corners further)
    {
        int cmp = 0, bandBad = 0, lenBad = 0;
        for (bool up : {false, true})
            for (double fc : {400.0, 700.0, 1000.0, 2000.0})
                for (double amt : {0.25, 0.5, 1.0}) {
                    const DispersionParams m = dispersionFromD1(amt, fc, up ? DispersionDirection::Up : DispersionDirection::Down);
                    const DispersionDesign o = d1Design(amt, fc, up, sr), nw = designDispersion(m.lengthMs, m.centreHz, m.widthOct, up, sr);
                    bandBad += !(std::fabs(o.loHz - nw.loHz) < 1e-6 * o.loHz && std::fabs(o.hiHz - nw.hiHz) < 1e-6 * o.hiHz);
                    const double dOld = dispersionSpread(o, sr) / sr * 1e3, dNew = nw.chirpSec * 1e3, nominal = 30.0 * amt;
                    const bool newCapped = nw.n == kDispMaxSections && dNew < 0.97 * nominal;
                    if (nw.n >= 8 && !newCapped && std::fabs(dNew - nominal) > std::max(0.05 * nominal, 2.0 * nominal / nw.n)) {  // 5 % or two sections (n is whole: short chirps are quantised)
                        ++lenBad;
                        std::printf("    D1 %s corner %.0f amount %.2f: %.1f ms vs nominal %.1f\n", up ? "Up" : "Down", fc, amt, dNew, nominal);
                    }
                    if (amt == 1.0)
                        std::printf("    D1 %s corner %4.0f amount 1: D1 %2d sections, real chirp %5.1f ms -> now %3d sections %5.1f ms (nominal 30)\n",
                                    up ? "Up  " : "Down", fc, o.n, dOld, nw.n, dNew);
                    ++cmp;
                }
        std::printf("  FX legacy D1 mapping: %d cases (corner 400..2000 Hz, amount 0.25..1, Down/Up): %d with another band, %d not at 30 x amount (5 %% or two sections)\n",
                    cmp, bandBad, lenBad);
        check(bandBad == 0 && lenBad == 0, "FX legacy D1 scenes keep the D1 band and direction; the chirp is now the nominal 30 ms x amount");
    }
}

// ---- scene text: keys only for non-plain portals, round trip, sanitising, the D1 keys
static void sceneChecks() {
    Scene base = clearing();
    Portal plain = treeline({});
    Scene s1 = base;
    s1.portals = {plain};
    const std::string t1 = serializeScene(s1);
    check(t1.find("echoOn=") == std::string::npos && t1.find("order=") == std::string::npos && t1.find("kind=") == std::string::npos,
          "FX scene: a plain Echo portal is written with the 0.6.0 keys only");
    Portal fx = treeline({false, true, 42.5, 1234.5678901234, 4.25, DispersionDirection::Up, true, true});
    Portal q = treeline({true, false, 15, 1000, 3, DispersionDirection::Down, false, true});
    q.id = 2;
    Scene s2 = base;
    s2.portals = {fx, q, plain};
    s2.portals[2].id = 3;
    const std::string t2 = serializeScene(s2);
    std::istringstream is(t2);
    const Scene r2 = parseScene(is, "fx");
    check(r2.portals.size() == 3 && r2.portals[0] == s2.portals[0] && r2.portals[1] == s2.portals[1] && r2.portals[2] == s2.portals[2],
          "FX scene round trip keeps echo.enabled, every Dispersion field, Build-up and the order exactly (max_digits10)");
    check(t2.find("echoOn=0 dispOn=1 dispLen=42.5 dispCentre=1234.5678901234 dispWidth=4.25 dispDir=up dispBuild=1 order=dispersion,echo") != std::string::npos
              && t2.find("echoOn=1 dispOn=0 dispLen=15 dispCentre=1000 dispWidth=3 dispDir=down dispBuild=0 order=dispersion,echo") != std::string::npos,
          "FX scene keys: echoOn dispOn dispLen dispCentre dispWidth dispDir dispBuild order (also for a disabled Dispersion with a non-default order)");
    // sanitising: unknown / partial / duplicate order, out-of-range values, unknown direction
    {
        const std::string line = "#@verbroom-editor-v2 portal 4 echo \"S\" x=1 y=2 z=3 echoOn=0 dispOn=1 dispLen=500 dispCentre=20 dispWidth=99 dispDir=sideways order=pitch,dispersion,dispersion\n";
        std::istringstream in2(t1 + line);
        const Scene r = parseScene(in2, "s");
        const Portal* p = r.portals.size() == 2 ? &r.portals[1] : nullptr;
        check(p && !p->echo.enabled && p->disp.enabled && p->disp.lengthMs == kDispLengthMaxMs && p->disp.centreHz == kDispCentreMinHz
                  && p->disp.widthOct == kDispWidthMaxOct && p->disp.direction == DispersionDirection::Down
                  && p->order[0] == PortalModule::Dispersion && p->order[1] == PortalModule::Echo,
              "FX scene parser clamps Length / centre / width, keeps an unknown direction at Down and sanitises order to a permutation");
        std::istringstream in3(t1 + "#@verbroom-editor-v2 portal 5 echo \"T\" x=1 y=2 z=3 order=\n");
        const Scene r3 = parseScene(in3, "t");
        check(r3.portals.size() == 2 && r3.portals[1].order == kDefaultPortalOrder && portalIsPlainEcho(r3.portals[1]), "FX scene: an empty order is the default");
    }
    // R061-D1 keys -> Echo on + Dispersion (Build-up, Width 3, Length 30 x amount, centre 1.5 octaves from the corner)
    {
        std::istringstream in4(t1 + "#@verbroom-editor-v2 portal 1 echo \"P1\" x=30 y=50 z=3 delayMs=45 kind=dispersive disp=0.8 dispHz=700 dispDir=up\n"
                               "#@verbroom-editor-v2 portal 2 echo \"P2\" x=30 y=50 z=3 kind=dispersive disp=0.5 dispHz=1000 dispDir=down\n"
                               "#@verbroom-editor-v2 portal 3 echo \"P3\" x=30 y=50 z=3 kind=other disp=0.5 dispHz=1000\n");
        Scene r = parseScene(in4, "d1");
        if (!r.portals.empty()) r.portals.erase(r.portals.begin());  // the plain portal of t1
        bool ok = r.portals.size() == 3;
        if (ok) {
            const auto& a = r.portals[0].disp; const auto& b = r.portals[1].disp;
            ok = r.portals[0].echo.enabled && a.enabled && a.buildUp && a.widthOct == 3.0 && std::fabs(a.lengthMs - 24.0) < 1e-12
                && std::fabs(a.centreHz - 700.0 / std::sqrt(8.0)) < 1e-9 && a.direction == DispersionDirection::Up
                && b.enabled && b.buildUp && std::fabs(b.lengthMs - 15.0) < 1e-12 && std::fabs(b.centreHz - 1000.0 * std::sqrt(8.0)) < 1e-9
                && b.direction == DispersionDirection::Down && portalIsPlainEcho(r.portals[2]) && r.portals[0].echo.delayMs == 45.0;
        }
        check(ok, "FX D1 test scenes (kind=dispersive) open as Echo + Dispersion with Build-up, Width 3, Length 30 x amount, centre 2^1.5 above (Down) / below (Up) the corner");
    }
}

static void engineChecks() {
    const double sr = 48000;
    const size_t N = (size_t)(2.0 * sr);
    const Scene base = clearing(sr);
    Scene off = base;
    auto with = [&](const Portal& p) { Scene s = base; s.portals = {p}; return s; };
    const Out refClick = renderScene(off, click(N), 128);
    // (c) Dispersion on with Length 0, and a Dispersion off portal that carries FX state, are bit for bit the plain Echo
    {
        bool same = true;
        for (int blk : {100, 256})
            for (int kind = 0; kind < 2; ++kind) {
                const auto in = kind ? noiseBurst(N, sr, 0.3) : click(N);
                const Out a = renderScene(with(treeline({})), in, blk);
                Fx z; z.disp = true; z.lenMs = 0;
                const Out b = renderScene(with(treeline(z)), in, blk);
                Fx zp = z; zp.dispFirst = true;
                const Out c = renderScene(with(treeline(zp)), in, blk);
                Fx zb = z; zb.build = true;
                const Out d = renderScene(with(treeline(zb)), in, blk);
                same &= a == b && a == c && a == d;
            }
        check(same, "FX (c) Dispersion Length 0 (before / after / build-up) is bit-identical to the plain Echo (click, noise; blocks 100 / 256)");
        // an Echo portal that once had Dispersion on (FX state allocated) and has it off again: same as plain from then on
        Engine a(with(treeline({})), cfg());
        Fx on; on.disp = true; on.lenMs = 30;
        Engine b(with(treeline(on)), cfg());
        b.setPortals({treeline({})});
        const auto in = noiseBurst(N, sr, 0.3);
        const Out oa = render(a, in, 128), ob = render(b, in, 128);
        check(oa == ob, "FX (c) Dispersion switched off before the first block: bit-identical to the plain Echo");
    }
    // (e) Echo off + Dispersion off: one clean arrival at the physical travel time, nothing else (also with Time mode set)
    const double c = speedOfSound(base.tempC);
    const Vec3 src = base.sources[0].pos, por{48.0, 64.0, 4.0};
    double tExpect[2];
    for (int r = 0; r < 2; ++r) tExpect[r] = (norm(src - por) + norm(base.receivers[(size_t)r].pos - por)) / c;
    auto window = [&](const std::vector<float>& x, double t0, double t1) {
        double in = 0, all = 0;
        for (size_t i = 0; i < x.size(); ++i) { const double e = (double)x[i] * x[i]; all += e; if (i >= (size_t)std::max(0.0, t0 * sr) && i < (size_t)(t1 * sr)) in += e; }
        return std::pair<double, double>{in, all};
    };
    auto peakAt = [&](const std::vector<float>& x) {
        size_t k = 0; float m = 0;
        for (size_t i = 0; i < x.size(); ++i) if (std::fabs(x[i]) > m) { m = std::fabs(x[i]); k = i; }
        return (double)k / sr;
    };
    {
        Fx g; g.echo = false;
        Portal p = treeline(g);
        Portal pt = p; pt.echo.delayMode = EchoDelayMode::Time; pt.echo.delayMs = 500; pt.echo.feedback = 0.85; pt.echo.taps = 8;
        bool ok = true;
        double worstOut = 0, worstT = 0;
        for (const Portal& pp : {p, pt}) {
            const Out o = renderScene(with(pp), click(N), 128);
            for (int ch = 0; ch < 2; ++ch) {
                const auto x = diff(o, refClick, ch);
                const double tp = peakAt(x);
                const auto w = window(x, tp - 0.002, tp + 0.010);
                worstOut = std::max(worstOut, 1.0 - w.first / w.second);
                worstT = std::max(worstT, std::fabs(tp - tExpect[ch]));
                ok &= w.second > 0;
            }
        }
        std::printf("  FX (e) Echo off + Dispersion off: energy outside [peak -2, +10 ms] %.2g, |arrival - (source->portal->receiver)/c| worst %.2f ms\n",
                    worstOut, worstT * 1e3);
        check(ok && worstOut < 1e-4, "FX (e) Echo off + Dispersion off: one arrival, no repeat / tap / tail (energy outside 12 ms < -40 dB), also with Time 500 ms / Feedback 0.85 / 8 taps set");
        check(worstT < 0.0015, "FX (e) the arrival is the physical travel source -> portal -> receiver (3D, Echo Delay / Time mode ignored), within 1.5 ms");
    }
    // (f) Echo off + Dispersion on: only the stretched arrival
    {
        Fx g; g.echo = false; g.disp = true; g.lenMs = 60; g.centre = 1000; g.width = 3;
        const Out o = renderScene(with(treeline(g)), click(N), 128);
        double worstOut = 0, spreadMin = 1e9;
        for (int ch = 0; ch < 2; ++ch) {
            const auto x = diff(o, refClick, ch);
            const auto w = window(x, tExpect[ch] - 0.003, tExpect[ch] + 0.060 + 0.030);
            worstOut = std::max(worstOut, 1.0 - w.first / w.second);
            // 10 % .. 90 % energy span
            double acc = 0, t10 = 0, t90 = 0;
            for (size_t i = 0; i < x.size(); ++i) {
                acc += (double)x[i] * x[i];
                if (t10 == 0 && acc >= 0.1 * w.second) t10 = i / sr;
                if (t90 == 0 && acc >= 0.9 * w.second) { t90 = i / sr; break; }
            }
            spreadMin = std::min(spreadMin, t90 - t10);
        }
        std::printf("  FX (f) Echo off + Dispersion 60 ms: energy outside [arrival, +90 ms] %.2g, 10-90 %% energy span %.1f ms\n", worstOut, spreadMin * 1e3);
        check(worstOut < 1e-3 && spreadMin > 0.020, "FX (f) Echo off + Dispersion: one stretched arrival (span > 20 ms), no repeats (outside the chirp < -30 dB)");
        // its group delay follows the design (bypass path, measured in the engine)
        Fx g0 = g; g0.disp = false;
        const Out o0 = renderScene(with(treeline(g0)), click(N), 128);
        const DispersionDesign dd = designDispersion(60, 1000, 3, false, sr);
        const auto xd = diff(o, refClick, 0), x0 = diff(o0, refClick, 0);
        double worst = 0, prev = 1e9;
        bool dirOk = true;
        for (double f : {450.0, 700.0, 1000.0, 1500.0, 2200.0}) {
            const double m = (gdAt(xd, f, sr) - gdAt(x0, f, sr)) * 1e3, a = dispersionGroupDelay(dd, 2 * kPiT * f / sr) / sr * 1e3;
            worst = std::max(worst, std::fabs(m - a));
            dirOk &= m < prev; prev = m;
        }
        std::printf("  FX (f) engine vs design group delay (Echo off, 60 ms Down): worst %.3f ms\n", worst);
        check(worst < 0.5 && dirOk, "FX (f) the bypass chirp matches the designed group delay (0.5 ms) and falls in pitch (Down)");
    }
    // (g) order without Build-up: echo -> dispersion (after the taps) and dispersion -> echo (before the loop) are both run
    // and give the same result within float rounding (LTI: no Wind, level below the soft ceiling)
    {
        Fx a; a.disp = true; a.lenMs = 30;
        Fx b = a; b.dispFirst = true;
        Portal pa = treeline(a), pb = treeline(b);
        pa.echo.modDepth = pb.echo.modDepth = 0;
        pa.echo.feedback = pb.echo.feedback = 0.5;
        const auto in = noiseBurst(N, sr, 0.25);
        Engine ea(with(pa), cfg()), eb(with(pb), cfg());
        const Out oa = render(ea, in, 128), ob = render(eb, in, 128);
        PortalFxProbe qa, qb;
        const bool ga = ea.portalFxProbe(1, qa), gb = eb.portalFxProbe(1, qb);
        double mx = 0, md = 0;
        for (int ch = 0; ch < 2; ++ch)
            for (size_t i = 0; i < N; ++i) { mx = std::max(mx, (double)std::fabs(oa[(size_t)ch][i])); md = std::max(md, (double)std::fabs(oa[(size_t)ch][i] - ob[(size_t)ch][i])); }
        std::printf("  FX (g) order: echo->disp post %llu / pre %llu samples, disp->echo pre %llu / post %llu; max |diff| %.3g of peak %.3g (%.2g rel.)\n",
                    (unsigned long long)qa.postSamples, (unsigned long long)qa.preSamples, (unsigned long long)qb.preSamples, (unsigned long long)qb.postSamples,
                    md, mx, md / mx);
        check(ga && gb && qa.echoChainPos == 2 && qa.postSamples > 0 && qa.preSamples == 0 && qa.loopSamples == 0
                  && qb.echoChainPos == 0 && qb.preSamples > 0 && qb.postSamples == 0 && qb.loopSamples == 0,
              "FX (g) the engine runs the cascade where the order says: echo -> dispersion after the taps, dispersion -> echo before the loop");
        check(oa != ob && md < 1e-4 * mx, "FX (g) both orders give the same sound within float rounding (1e-4 of the peak) without Build-up (LTI)");
        // with Wind mod (time-varying) the two differ a little more: report only
        Portal pa2 = treeline(a), pb2 = treeline(b);
        const Out oa2 = renderScene(with(pa2), in, 128), ob2 = renderScene(with(pb2), in, 128);
        double mx2 = 0, md2 = 0;
        for (int ch = 0; ch < 2; ++ch)
            for (size_t i = 0; i < N; ++i) { mx2 = std::max(mx2, (double)std::fabs(oa2[(size_t)ch][i])); md2 = std::max(md2, (double)std::fabs(oa2[(size_t)ch][i] - ob2[(size_t)ch][i])); }
        std::printf("  FX (g) with the default Wind 0.2 (time-varying loop): max |diff| %.2g of the peak (info)\n", md2 / mx2);
    }
    // (h) Build-up accumulates the chirp: repeat k carries k chirps; without it every repeat carries one
    {
        auto spread = [&](bool build) {
            Fx g; g.disp = true; g.lenMs = 20; g.centre = 1000; g.width = 3; g.build = build;
            Portal p = treeline(g);
            cleanEcho(p);
            p.echo.feedback = 0.6; p.echo.delayMode = EchoDelayMode::Time; p.echo.delayMs = 250;
            const Out o = renderScene(with(p), click((size_t)(1.2 * sr)), 128);
            const Out o0 = renderScene(off, click((size_t)(1.2 * sr)), 128);
            const auto x = diff(o, o0, 0);
            double r[3];
            for (int k = 1; k <= 3; ++k) {
                const size_t i0 = (size_t)((0.25 * k - 0.02) * sr), i1 = (size_t)((0.25 * k + 0.15) * sr);
                // Down: the bottom of the band (lo) arrives last
                r[k - 1] = (gdAt(x, 470, sr, i0, i1) - gdAt(x, 1700, sr, i0, i1)) * 1e3;
            }
            return std::array<double, 3>{r[0], r[1], r[2]};
        };
        const auto b = spread(true), n = spread(false);
        std::printf("  FX (h) lo-hi arrival difference per repeat 1/2/3: Build-up %.1f / %.1f / %.1f ms, sequential %.1f / %.1f / %.1f ms\n",
                    b[0], b[1], b[2], n[0], n[1], n[2]);
        check(b[0] > 5 && std::fabs(b[1] / b[0] - 2.0) < 0.25 && std::fabs(b[2] / b[0] - 3.0) < 0.35, "FX (h) Build-up: repeat k carries k chirps (D1 behaviour)");
        check(n[0] > 5 && std::fabs(n[1] / n[0] - 1.0) < 0.1 && std::fabs(n[2] / n[0] - 1.0) < 0.1, "FX (h) without Build-up every repeat carries one chirp");
    }
    // (i) stability: Feedback 0.85, Taps 8, Wind 1, +12 dB, Dispersion 100 ms / width 6 at every placement, 30 s
    {
        const size_t L = (size_t)(30.0 * sr);
        double worstPeak = 0, slowest = 0;
        bool fin = true;
        int runs = 0;
        struct Pl { const char* n; bool echo, build, first; };
        // the first placement is the reference: the plain Echo portal with the same settings (no cascade), so the ratio
        // measures what the FX modules add to the engine's own silent / driven cost
        const Pl pls[] = {{"plain", true, false, false}, {"build-up", true, true, false}, {"before", true, false, true}, {"after", true, false, false}, {"echo off", false, false, false}};
        double plainSlowest = 0;
        const std::pair<double, DispersionDirection> bands[] = {{100.0, DispersionDirection::Up}, {1000.0, DispersionDirection::Down}, {8000.0, DispersionDirection::Up}};
        for (const auto& pl : pls)
            for (const auto& bd : bands)
                for (int kind = 0; kind < 3; ++kind) {
                    const bool plain = std::string(pl.n) == "plain";
                    if (plain && &bd != &bands[0]) continue;
                    Fx g; g.echo = pl.echo; g.disp = !plain; g.lenMs = kDispLengthMaxMs; g.width = kDispWidthMaxOct; g.centre = bd.first; g.dir = bd.second;
                    g.build = pl.build; g.dispFirst = pl.first;
                    Portal p = treeline(g);
                    p.echo.feedback = 0.85; p.echo.taps = 8; p.echo.modDepth = 1.0; p.echo.delayMs = 120; p.levelDb = 12.0;
                    std::vector<float> in(L, 0.f);
                    if (kind == 0) in[0] = 1.f;
                    else if (kind == 1) in = noiseBurst(L, sr, 4.0, 3);
                    else for (size_t i = 0; i < (size_t)(4.0 * sr); ++i) in[i] = (float)(0.5 * std::sin(2 * kPiT * bd.first * 0.97 * i / sr));
                    Engine e(with(p), cfg());
                    const int R = e.numReceivers();
                    Out o((size_t)R, std::vector<float>(L));
                    double tDrive = 0, tSilent = 0;
                    for (size_t pos = 0; pos < L; pos += 256) {
                        const int m = (int)std::min<size_t>(256, L - pos);
                        const float* ip[1] = {in.data() + pos};
                        float* op[2] = {o[0].data() + pos, o[1].data() + pos};
                        const auto t0 = std::chrono::steady_clock::now();
                        e.process(ip, op, m);
                        const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                        (pos < (size_t)(4.0 * sr) ? tDrive : tSilent) += dt;
                    }
                    tDrive /= 4.0; tSilent /= 26.0;
                    (plain ? plainSlowest : slowest) = std::max(plain ? plainSlowest : slowest, tSilent / std::max(tDrive, 1e-9));
                    if (std::getenv("VERB_R061_STALL_LOG"))
                        std::printf("    stall %-9s %5.0f Hz kind %d: driven %.3f s / s, silent %.3f s / s (ratio %.2f)\n", pl.n, bd.first, kind, tDrive, tSilent,
                                    tSilent / std::max(tDrive, 1e-9));
                    for (int ch = 0; ch < 2; ++ch) {
                        fin &= finite(o[(size_t)ch]);
                        for (float v : o[(size_t)ch]) worstPeak = std::max(worstPeak, (double)std::fabs(v));
                    }
                    runs += !plain;
                }
        std::printf("  FX (i) stress %d runs x 30 s (Feedback 0.85, Taps 8, Wind 1, +12 dB, Dispersion %.0f ms / %.0f oct; build-up / before / after / "
                    "echo off; impulse / noise / sine): peak %.3f FS, silent/driven CPU %.2f (plain Echo, same settings, no cascade: %.2f)\n", runs, kDispLengthMaxMs,
                    kDispWidthMaxOct, worstPeak, slowest, plainSlowest);
        check(fin && worstPeak < 64.0, "FX (i) maximum settings at every placement stay finite and bounded for 30 s");
        check(slowest < 1.5 * plainSlowest + 0.5, "FX (i) no denormal CPU stall while the cascades ring out (silent / driven cost within 1.5 x the plain Echo's)");
    }
    // Portal level delta (mod matrix) on every module combination
    {
        const auto in = click(N);
        double worst = 0;
        bool avail = true;
        Fx combos[4];
        combos[0].echo = false;                                       // geometry only
        combos[1].echo = false; combos[1].disp = true;                // dispersion solo
        combos[2].disp = true; combos[2].dispFirst = true;            // dispersion -> echo
        combos[3].disp = true; combos[3].build = true;                // build-up
        for (const Fx& g : combos) {
            const Out oa = renderScene(with(treeline(g)), in, 128);
            Engine b(with(treeline(g)), cfg());
            const PortalLevelDelta lv{1, -6.0};
            Out ob(2, std::vector<float>(N, 0.f));
            bool av = false;
            for (size_t pos = 0; pos < N; pos += 128) {
                const int m = (int)std::min<size_t>(128, N - pos);
                const float* ip[1] = {in.data() + pos};
                float* op[2] = {ob[0].data() + pos, ob[1].data() + pos};
                b.process(ip, op, m, nullptr, 0.0, &lv, 1);
                av |= b.portalLevelAvailable(1);
            }
            double Ea = 0, Eb = 0;
            for (int ch = 0; ch < 2; ++ch) { Ea += energy(diff(oa, refClick, ch), 0, N); Eb += energy(diff(ob, refClick, ch), 0, N); }
            worst = std::max(worst, std::fabs(10 * std::log10(Eb / Ea) + 6.0));
            avail &= av;
        }
        std::printf("  FX Portal level delta -6 dB on 4 module combinations: worst error %.3f dB\n", worst);
        check(avail && worst < 0.3, "FX Portal level delta works for every module combination (geometry only, dispersion solo, dispersion -> echo, build-up)");
    }
    // tail length covers the chirp; Echo off is short
    {
        Fx g; g.disp = true; g.lenMs = 100;
        Fx go; go.echo = false;
        Engine a(with(treeline({})), cfg()), b(with(treeline(g)), cfg()), e(with(treeline(go)), cfg());
        std::printf("  FX tailSeconds: Echo %.3f, Echo + Dispersion 100 ms %.3f, Echo off %.3f\n", a.tailSeconds(), b.tailSeconds(), e.tailSeconds());
        check(b.tailSeconds() > a.tailSeconds(), "FX tailSeconds covers the chirp");
    }
    // (j) determinism
    {
        Fx g; g.disp = true; g.lenMs = 45; g.width = 5; g.dir = DispersionDirection::Up;
        const auto in = noiseBurst(N, sr, 0.5, 21);
        Engine a(with(treeline(g)), cfg()), b(with(treeline(g)), cfg());
        Fx g2 = g; g2.echo = false;
        Engine c2(with(treeline(g2)), cfg()), d2(with(treeline(g2)), cfg());
        const Out oa = render(a, in, 193), ob = render(b, in, 193), oc = render(c2, in, 193), od = render(d2, in, 193);
        std::printf("  FX (j) determinism %016llx / %016llx, echo off %016llx / %016llx\n", (unsigned long long)hashOut(oa), (unsigned long long)hashOut(ob),
                    (unsigned long long)hashOut(oc), (unsigned long long)hashOut(od));
        check(oa == ob && oc == od, "FX (j) two runs are bit-identical (Echo + Dispersion after; Echo off + Dispersion)");
    }
    // (k) no allocations in process(), also while modules / order / parameters change live
    {
        Engine ea(with(treeline({})), cfg());
        std::mt19937 rng(5);
        std::normal_distribution<float> nd(0.f, 0.1f);
        std::vector<float> in(256), l(256), r(256);
        auto run = [&](int blocks) {
            const size_t before = e10Allocations;
            for (int k = 0; k < blocks; ++k) {
                for (auto& v : in) v = nd(rng);
                const float* ip[1] = {in.data()};
                float* op[2] = {l.data(), r.data()};
                e10Audio = true;
                ea.process(ip, op, k % 3 == 0 ? 77 : 256);
                e10Audio = false;
            }
            return e10Allocations - before;
        };
        size_t allocs = run(20);
        Fx g; g.disp = true; g.lenMs = 100; g.width = 6;
        ea.setPortals({treeline(g)}); allocs += run(30);
        g.dispFirst = true; ea.setPortals({treeline(g)}); allocs += run(30);
        g.build = true; ea.setPortals({treeline(g)}); allocs += run(30);
        g.echo = false; ea.setPortals({treeline(g)}); allocs += run(30);
        g.centre = 4000; g.dir = DispersionDirection::Up; ea.setPortals({treeline(g)}); allocs += run(30);
        g.disp = false; ea.setPortals({treeline(g)}); allocs += run(30);
        g.echo = true; ea.setPortals({treeline(g)}); allocs += run(30);
        Portal q = treeline({false, true, 30, 300, 2, DispersionDirection::Down, false, false}); q.id = 2;
        ea.setPortals({treeline(g), q}); allocs += run(30);
        std::printf("  FX (k) audio-thread allocations: %zu\n", allocs);
        check(allocs == 0, "FX (k) process() allocates nothing with FX portals and live module / order / parameter changes");
    }
    // (l) live changes: no discontinuity beyond the steady-state slope of a sine
    {
        const double f0 = 440.0;
        struct Ev { double t; Fx f; const char* what; };
        Fx e0;                                                   // plain Echo
        Fx d1 = e0; d1.disp = true; d1.lenMs = 30;               // + Dispersion (after)
        Fx d2 = d1; d2.lenMs = 80;                               // length
        Fx d3 = d2; d3.width = 6;                                // width
        Fx d4 = d3; d4.dispFirst = true;                         // order: dispersion -> echo
        Fx d5 = d4; d5.build = true;                             // Build-up on
        Fx d6 = d5; d6.echo = false;                             // Echo off (dispersion solo)
        Fx d7 = d6; d7.centre = 300; d7.dir = DispersionDirection::Up;
        Fx d8 = d7; d8.disp = false;                             // all modules off (geometry only)
        Fx d9 = d8; d9.echo = true;                              // Echo back on
        Fx d10 = d9; d10.disp = true; d10.build = false;         // Dispersion back on, before Echo
        const std::vector<Ev> evs = {{1.5, d1, "Dispersion on (after Echo)"}, {2.5, d2, "Length 30 -> 80 ms"}, {3.5, d3, "Width 3 -> 6 oct"},
                                     {4.5, d4, "order echo,disp -> disp,echo"}, {5.5, d5, "Build-up on"}, {6.5, d6, "Echo off"},
                                     {7.5, d7, "centre 1000 -> 300 Hz, Up"}, {8.5, d8, "Dispersion off (geometry only)"},
                                     {9.5, d9, "Echo on"}, {10.5, d10, "Dispersion on, Build-up off"}};
        const size_t L = (size_t)(12.0 * sr);
        std::vector<float> in(L);
        for (size_t i = 0; i < L; ++i) in[i] = (float)(0.25 * std::sin(2 * kPiT * f0 * i / sr));
        Engine e(with(treeline(e0)), cfg()), eref(off, cfg());
        Out o(2, std::vector<float>(L)), oref(2, std::vector<float>(L));
        size_t ev = 0;
        for (size_t pos = 0; pos < L; pos += 128) {
            const double t = pos / sr;
            if (ev < evs.size() && t >= evs[ev].t) { e.setPortals({treeline(evs[ev].f)}); ++ev; }
            const float* ip[1] = {in.data() + pos};
            float* op[2] = {o[0].data() + pos, o[1].data() + pos};
            float* opr[2] = {oref[0].data() + pos, oref[1].data() + pos};
            const int m = (int)std::min<size_t>(128, L - pos);
            e.process(ip, op, m);
            eref.process(ip, opr, m);
        }
        auto maxD3 = [&](double t0, double t1) {
            double mx = 0;
            for (int ch = 0; ch < 2; ++ch)
                for (size_t i = (size_t)(t0 * sr) + 3; i < (size_t)(t1 * sr); ++i) {
                    auto v = [&](size_t k) { return (double)o[(size_t)ch][k] - oref[(size_t)ch][k]; };
                    mx = std::max(mx, std::fabs(v(i) - 3 * v(i - 1) + 3 * v(i - 2) - v(i - 3)));
                }
            return mx;
        };
        double steady = 0, worst = 0, amp = 0;
        for (const auto& w : evs) steady = std::max(steady, maxD3(w.t - 0.45, w.t - 0.02));
        for (int ch = 0; ch < 2; ++ch)
            for (size_t i = (size_t)(1.0 * sr); i < L; ++i) amp = std::max(amp, std::fabs((double)o[(size_t)ch][i] - oref[(size_t)ch][i]));
        for (const auto& w : evs) {
            const double v = maxD3(w.t, w.t + 0.5);
            std::printf("    %-34s third difference %.3g (%.2f x steady)\n", w.what, v, v / steady);
            worst = std::max(worst, v);
        }
        std::printf("  FX (l) live changes (440 Hz sine, portal peak %.3g): worst %.3g vs steady %.3g (ratio %.2f; a 1%% step would be %.3g)\n",
                    amp, worst, steady, worst / steady, 0.01 * amp);
        check(finite(o[0]) && finite(o[1]) && worst <= 2.0 * steady,
              "FX (l) live module on/off, order, Build-up, Length, Width, centre, direction: no click (third difference <= 2 x steady state)");
    }
}

static void writeAudio(const std::string& dir) {
    const double sr = 48000;
    const size_t N = (size_t)(3.0 * sr);
    const Scene base = clearing(sr);
    std::ofstream readme(dir + "/README.txt");
    readme << "R061-D4 FX portal control set (48 kHz, 24-bit stereo ORTF, open clearing, 1 source 4 m in front, portal 'Treeline'\n"
              "24 m left-front, Echo: Delay 40 ms Distance, Feedback 0.30, Taps 4). Input: one click. Not normalised.\n\n";
    struct C { const char* name; Fx f; const char* what; };
    Fx echo;
    Fx solo; solo.echo = false; solo.disp = true; solo.lenMs = 60;
    Fx geo; geo.echo = false;
    Fx seq; seq.disp = true; seq.lenMs = 30;
    Fx bld = seq; bld.build = true;
    const C all[] = {{"click_echo.wav", echo, "plain Echo (0.6.0)"}, {"click_geometry-only.wav", geo, "Echo off, Dispersion off: one arrival"},
                     {"click_dispersion-solo-60ms.wav", solo, "Echo off, Dispersion 60 ms 1 kHz 3 oct Down"},
                     {"click_echo-then-dispersion-30ms.wav", seq, "Echo -> Dispersion 30 ms (every repeat one chirp)"},
                     {"click_buildup-30ms.wav", bld, "Echo + Dispersion 30 ms Build-up (repeat k: k chirps)"}};
    for (const auto& cc : all) {
        Scene s = base;
        s.portals = {treeline(cc.f)};
        Engine e(s, cfg());
        const auto o = render(e, click(N), 256);
        double pk = 0;
        for (const auto& ch : o) for (float v : ch) pk = std::max(pk, (double)std::fabs(v));
        check(writeWav24(dir + "/" + cc.name, o, (int)sr) && pk < 1.0, (std::string("FX audio ") + cc.name).c_str());
        readme << cc.name << " | " << cc.what << " | peak " << 20 * std::log10(pk) << " dBFS\n";
    }
    // group-delay curves for the plot: width 1/3/6 (Down) and Down/Up (width 3), 60 ms at 1 kHz
    std::ofstream gd(dir + "/group_delay.csv");
    gd << "f_hz,w1_down,w3_down,w6_down,w3_up\n";
    const DispersionDesign a = designDispersion(60, 1000, 1, false, sr), b = designDispersion(60, 1000, 3, false, sr),
                           c = designDispersion(60, 1000, 6, false, sr), d = designDispersion(60, 1000, 3, true, sr);
    for (double f = 30; f < 0.45 * sr; f *= std::pow(2.0, 1.0 / 24.0)) {
        const double w = 2 * kPiT * f / sr;
        gd << f << "," << dispersionGroupDelay(a, w) / sr * 1e3 << "," << dispersionGroupDelay(b, w) / sr * 1e3 << ","
           << dispersionGroupDelay(c, w) / sr * 1e3 << "," << dispersionGroupDelay(d, w) / sr * 1e3 << "\n";
    }
}

}  // namespace r061fx

static void testR061Fx() {
    std::printf("R061-D4 FX portal modules ...\n");
    r061fx::designChecks();
    r061fx::sceneChecks();
    r061fx::engineChecks();
    if (const char* dir = std::getenv("VERB_R061_AUDIO")) r061fx::writeAudio(dir);
}
