#pragma once
// Dispersion module of the FX portal (0.6.1; R061-D1 cascade, R061-D4 centre / width / length model): a cascade of
// second-order all-pass sections that delays frequencies by different amounts (a "pew"/"zap" chirp), with exactly unit
// magnitude at every frequency.
//
// Design. A stable all-pass section with poles r*e^{+-i*theta} adds a positive group-delay "bell" centred at theta whose
// area over the unit circle is 2*pi (per pole), whatever its radius. So the group delay of a cascade is, to a good
// approximation, 2*pi times the local density of section centres (sections per radian). The designer chooses the wanted
// arrival time of every frequency of the sweep, places the centres at equal steps of the cumulative phase (the integral of
// that delay, the first centre on the last-arriving edge) and gives every section a bandwidth of ~1.5 x the local spacing so
// neighbouring bells overlap into a smooth curve.
//
// Band. Frequency = centre, Width = span in octaves: lo = centre * 2^(-W/2), hi = centre * 2^(+W/2), clamped to
// [40 Hz, 0.45 fs] (at least a 1.25 ratio). The wanted delay is linear in log-frequency across the band:
//   Down: hi arrives first (delay 0), lo last (delay = Length) -> the pitch falls in time.
//   Up:   lo arrives first, hi last                           -> the pitch rises in time.
// So the centre frequency arrives at half the chirp, the band is symmetric about it in octaves, and the group delay
// peaks at the last-arriving edge. Outside the band the delay falls back to ~0.
// Length (ms) is the chirp time first -> last edge, measured: the designer is calibrated so that the spread (max - min) of
// the 1/5-octave smoothed group delay inside the band equals Length. (The raw density design falls 20-35 % short: the
// bells of the edge sections spill half their area outside the band and low bells are kept wide.) The number of
// sections is (time x bandwidth): n ~ Length * integral of the normalised delay over the band in Hz; it is capped at
// kDispMaxSections, which caps the length of wide / high bands (`chirpSec` reports the spread actually reached). Length 0
// = no sections = transparent. Coefficients depend only on (length, centre, width, direction, sample rate).
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace verb {

constexpr int kDispMaxSections = 128;
constexpr double kDispBandMinHz = 40.0;

struct DispersionDesign {
    int n = 0;                       // sections; 0 = transparent (never processed)
    uint64_t id = 0;                 // identity of the coefficient set inside one engine (0 = transparent)
    double a1[kDispMaxSections] = {}, a2[kDispMaxSections] = {};  // H_k(z) = (a2 + a1 z^-1 + z^-2) / (1 + a1 z^-1 + a2 z^-2)
    double chirpSec = 0.0;           // chirp length reached: in-band spread of the smoothed group delay, seconds
    double designTs = 0.0;           // density-design length (samples) behind the coefficients; capped by the section budget
    double peakSec = 0.0;            // largest smoothed group delay in the band, seconds (how long a fresh state takes to settle)
    double loHz = 0.0, hiHz = 0.0;   // swept band
};

// The swept band of (centre, width) at `sr`: lo, hi in Hz.
inline void dispersionBand(double centreHz, double widthOct, double sr, double& lo, double& hi) {
    const double fc = std::min({std::max(std::isfinite(centreHz) ? centreHz : 1000.0, 20.0), 20000.0, 0.40 * sr});
    const double w = std::min(std::max(std::isfinite(widthOct) ? widthOct : 3.0, 0.1), 12.0);
    const double half = std::pow(2.0, 0.5 * w);
    const double top = 0.45 * sr;
    lo = std::max(kDispBandMinHz, fc / half);
    hi = std::min(top, fc * half);
    if (hi < lo * 1.25) {  // a band squeezed against a limit keeps a minimal span on the free side
        if (hi >= top) lo = std::max(kDispBandMinHz, hi / 1.25);
        else hi = std::min(top, lo * 1.25);
    }
}

// Cascade for the band [flo, fhi]; `ts` = wanted chirp length in samples (capped by the section budget); up = false: Down.
inline DispersionDesign designDispersionBand(double flo, double fhi, bool up, double ts, double sr) {
    DispersionDesign d;
    if (!(ts > 0.0) || !(sr > 0.0) || !(fhi > flo) || !(flo > 0.0)) return d;
    constexpr double kPi = 3.14159265358979323846;
    const double wlo = 2.0 * kPi * flo / sr, whi = 2.0 * kPi * fhi / sr;
    const double L = std::log(whi / wlo);
    // g(w) in [0, 1]: 1 at the last-arriving edge, 0 at the first one; G(w) = integral of g from wlo.
    auto g = [&](double w) { return up ? std::log(w / wlo) / L : std::log(whi / w) / L; };
    auto G = [&](double w) {
        return up ? (w * std::log(w / wlo) - (w - wlo)) / L : ((w - wlo) + w * std::log(whi / w) - wlo * std::log(whi / wlo)) / L;
    };
    const double GT = G(whi);
    if (!(GT > 0.0)) return d;
    ts = std::min(ts, kDispMaxSections * 2.0 * kPi / GT);
    const double nReal = ts * GT / (2.0 * kPi);
    const int n = std::min(kDispMaxSections, std::max(1, (int)std::lround(nReal)));
    double rEdge = 0.0;
    for (int k = 0; k < n; ++k) {
        // centres at equal steps of cumulative phase, the first one on the last-arriving edge (so even 1-3 sections peak there)
        const double uk = k / (n - 0.5);
        const double target = up ? GT * (1.0 - uk) : GT * uk;
        double a = wlo, b = whi;
        for (int it = 0; it < 60; ++it) {
            const double m = 0.5 * (a + b);
            if (G(m) < target) a = m; else b = m;
        }
        const double w = 0.5 * (a + b);
        const double tau = ts * std::max(g(w), 0.12);
        const double spacing = (2.0 * kPi * nReal / n) / tau;  // radians between neighbouring centres
        // bandwidth ~1.5 x the spacing (smooth sum), never wider than half the centre frequency (a low bell must not merge
        // with its mirror at DC), and no section rings longer than the edge one (the peak stays on the edge)
        double r = std::min(std::max({1.0 - 1.5 * spacing, 1.0 - 0.5 * w, 0.30}), 0.99985);
        if (k == 0) rEdge = r; else r = std::min(r, rEdge);
        d.a1[k] = -2.0 * r * std::cos(w);
        d.a2[k] = r * r;
    }
    d.n = n;
    d.chirpSec = ts / sr;
    d.designTs = ts;
    d.loHz = flo; d.hiHz = fhi;
    return d;
}

inline double dispersionGroupDelay(const DispersionDesign& d, double w);

// Chirp length reached by a design (samples): max - min over [lo, hi] of the group delay smoothed over 5 points 1/24 octave
// apart (~1/5 octave), so the ripple of sparse sections does not count.
inline double dispersionSpread(const DispersionDesign& d, double sr, double* peak = nullptr) {
    if (d.n <= 0 || !(d.hiHz > d.loHz)) return 0.0;
    constexpr double kPi = 3.14159265358979323846;
    const double step = std::pow(2.0, 1.0 / 24.0);
    const int nb = (int)std::ceil(std::log2(d.hiHz / d.loHz) * 24.0);
    double win[5] = {}, sum = 0.0, mx = -1e300, mn = 1e300;
    for (int i = -2; i <= nb + 2; ++i) {
        const double v = dispersionGroupDelay(d, 2.0 * kPi * std::min(d.loHz * std::pow(step, i), 0.499 * sr) / sr);
        sum += v - win[(i + 5) % 5];
        win[(i + 5) % 5] = v;
        if (i >= 2) { mx = std::max(mx, sum / 5.0); mn = std::min(mn, sum / 5.0); }  // window centred on point i - 2 in [0, nb]
    }
    if (peak) *peak = std::max(mx, 0.0);
    return mx > mn ? mx - mn : 0.0;
}

// Calibrated cascade for the band: the density-design length is scaled until the measured spread equals `T` samples
// (a few secant-free iterations; the best one is kept), within the section budget.
inline DispersionDesign designDispersionCalibrated(double flo, double fhi, bool up, double T, double sr) {
    DispersionDesign best;
    if (!(T > 0.0) || !(sr > 0.0)) return best;
    double ts = T, bestErr = 1e300;
    for (int it = 0; it < 6; ++it) {
        DispersionDesign d = designDispersionBand(flo, fhi, up, ts, sr);
        if (d.n <= 0) break;
        double pk = 0.0;
        const double c = dispersionSpread(d, sr, &pk);
        if (!(c > 0.0)) break;
        const bool capped = d.designTs < ts * (1.0 - 1e-9);
        d.chirpSec = c / sr;
        d.peakSec = pk / sr;
        if (std::fabs(c - T) < bestErr) { bestErr = std::fabs(c - T); best = d; }
        if (capped && c < T) break;  // the section budget is reached: the longest chirp this band allows
        const double next = d.designTs * T / c;
        if (std::fabs(next - ts) < 1e-4 * ts || bestErr < 1e-3 * T) break;
        ts = next;
    }
    return best;
}

// The module parameters: lengthMs >= 0 (0 = transparent), centreHz, widthOct, up = false: Down, true: Up.
inline DispersionDesign designDispersion(double lengthMs, double centreHz, double widthOct, bool up, double sr) {
    if (!(lengthMs > 0.0) || !(sr > 0.0)) return {};
    double lo = 0.0, hi = 0.0;
    dispersionBand(centreHz, widthOct, sr, lo, hi);
    return designDispersionCalibrated(lo, hi, up, lengthMs * 1e-3 * sr, sr);
}

// One cascade's state: per section x[n-1], x[n-2], y[n-1], y[n-2] (double; DF-I all-pass, 2 multiplies per section).
constexpr int kDispStateStride = 4 * kDispMaxSections;
inline double dispersionTick(const DispersionDesign& d, double* st, double x) {
    for (int k = 0; k < d.n; ++k) {
        double* q = st + 4 * k;
        const double y = d.a2[k] * (x - q[3]) + d.a1[k] * (q[0] - q[2]) + q[1];
        q[1] = q[0]; q[0] = x; q[3] = q[2]; q[2] = y;
        x = y;
    }
    return x;
}
// Two independent signals through the same coefficients (the two aperture edges): the chains interleave, so the second
// one costs little. Bit for bit the same as two dispersionTick calls.
inline void dispersionTick2(const DispersionDesign& d, double* st0, double* st1, double& x0, double& x1) {
    double u = x0, v = x1;
    for (int k = 0; k < d.n; ++k) {
        double* q = st0 + 4 * k;
        double* r = st1 + 4 * k;
        const double a1 = d.a1[k], a2 = d.a2[k];
        const double y = a2 * (u - q[3]) + a1 * (q[0] - q[2]) + q[1];
        const double z = a2 * (v - r[3]) + a1 * (r[0] - r[2]) + r[1];
        q[1] = q[0]; q[0] = u; q[3] = q[2]; q[2] = y;
        r[1] = r[0]; r[0] = v; r[3] = r[2]; r[2] = z;
        u = y; v = z;
    }
    x0 = u; x1 = v;
}
inline void dispersionFlush(const DispersionDesign& d, double* st) {  // no denormals once the input is silent
    for (int i = 0; i < 4 * d.n; ++i)
        if (std::fabs(st[i]) < 1e-30) st[i] = 0.0;
}
// Analytic group delay (samples) of the cascade at normalised angular frequency w (tests, docs).
inline double dispersionGroupDelay(const DispersionDesign& d, double w) {
    double t = 0.0;
    for (int k = 0; k < d.n; ++k) {
        const double r = std::sqrt(d.a2[k]);
        const double th = std::acos(std::min(1.0, std::max(-1.0, -d.a1[k] / (2.0 * r))));
        for (double ph : {th, -th}) t += (1.0 - r * r) / (1.0 - 2.0 * r * std::cos(w - ph) + r * r);
    }
    return t;
}

}  // namespace verb
