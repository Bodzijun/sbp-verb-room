// R081-F3: the work after the tail trace runs on the pool (finalizeTail: smoothTailTransition per band;
// combineBands: receivers in passes, merge per frequency range, inverse FFTs per receiver). Its result must be
// byte-identical to the one-thread code for any pool width.
#include "state_test_support.hpp"
#include "bake_pool.hpp"

#include <random>

namespace {
bool sameHist(const TailHist& a, const TailHist& b) {
    if (a.nBins != b.nBins || a.h.size() != b.h.size() || a.reliableEnd != b.reliableEnd) return false;
    for (size_t r = 0; r < a.h.size(); ++r)
        for (int band = 0; band < NB; ++band)
            if (a.h[r][band].size() != b.h[r][band].size() ||
                std::memcmp(a.h[r][band].data(), b.h[r][band].data(), a.h[r][band].size() * sizeof(double)))
                return false;
    return true;
}

bool sameIr(const std::vector<std::vector<float>>& a, const std::vector<std::vector<float>>& b) {
    if (a.size() != b.size()) return false;
    for (size_t r = 0; r < a.size(); ++r)
        if (a[r].size() != b[r].size() || std::memcmp(a[r].data(), b[r].data(), a[r].size() * sizeof(float))) return false;
    return true;
}

// A long decaying field whose rays thin out with time (the extrapolation and the transition smoothing both run).
TailHist syntheticHist(int receivers, size_t bins, uint64_t seed) {
    TailHist h;
    h.nBins = bins;
    h.binDur = .001;
    h.h.resize((size_t)receivers);
    h.h2.resize((size_t)receivers);
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> u(.2, 1.8);
    for (int r = 0; r < receivers; ++r)
        for (int b = 0; b < NB; ++b) {
            const double rt = .5 + .35 * (NB - b) + .1 * r;
            auto& e = h.h[(size_t)r][(size_t)b];
            auto& e2 = h.h2[(size_t)r][(size_t)b];
            e.assign(bins, 0.);
            e2.assign(bins, 0.);
            for (size_t k = 3 + (size_t)b; k < bins; ++k) {
                const double t = (double)k * h.binDur;
                const double ess = 4000. * std::exp(-t / (.35 + .05 * b));
                e[k] = std::exp(-6.9 * t / rt) * u(rng) * (k % 97 == 0 ? 8. : 1.);
                e2[k] = e[k] * e[k] / std::max(.5, ess);
            }
        }
    return h;
}

void finalizeMatches(const char* name, const TailHist& raw, BakePool& pool) {
    auto serial = raw;
    finalizeTail(serial);
    auto serialExplicit = raw;
    finalizeTail(serialExplicit, true, {});
    bool same = sameHist(serial, serialExplicit);
    for (unsigned width : {2u, 3u, 7u, 14u}) {
        auto parallel = raw;
        finalizeTail(parallel, true, {&pool, width, {}});
        same = same && sameHist(serial, parallel);
        auto noSmooth = raw, noSmoothSerial = raw;
        finalizeTail(noSmooth, false, {&pool, width, {}});
        finalizeTail(noSmoothSerial, false);
        same = same && sameHist(noSmooth, noSmoothSerial);
    }
    char label[160];
    std::snprintf(label, sizeof label, "%s: finalizeTail on the pool (widths 2, 3, 7, 14) is byte-identical to one thread", name);
    check(same, label);
}

void combineMatches(const char* name, int receivers, size_t samples, BakePool& pool) {
    BandBuf buf((size_t)receivers);
    std::mt19937_64 rng(977 + samples);
    std::normal_distribution<double> n(0., 1.);
    for (auto& row : buf)
        for (int b = 0; b < NB; ++b) {
            row[(size_t)b].resize(samples);
            for (size_t i = 0; i < samples; ++i) row[(size_t)b][i] = n(rng) * std::exp(-3. * (double)i / (double)samples);
        }
    const auto serial = combineBands(buf, 48000.);
    bool same = true;
    for (unsigned width : {2u, 3u, 7u, 14u}) same = same && sameIr(serial, combineBands(buf, 48000., {&pool, width, {}}));
    char label[200];
    std::snprintf(label, sizeof label, "%s: combineBands, %d receivers x %zu samples, on the pool (widths 2, 3, 7, 14) is byte-identical to one thread",
                  name, receivers, samples);
    check(same, label);
}

}

int main() {
    BakePool pool(14);
    {
        const auto scene = smallRoom(1, 2);
        const auto traced = traceTail(scene, scene.sources[0], scene.receivers, 1, 6000, 211, false);
        finalizeMatches("traced small room, 2 receivers", traced, pool);
        const auto ambi = smallRoom(1, 16);
        finalizeMatches("traced small room, 16 receivers", traceTail(ambi, ambi.sources[0], ambi.receivers, 1, 6000, 223, false), pool);
    }
    finalizeMatches("synthetic sparse 4 s tail, 2 receivers", syntheticHist(2, 4000, 5), pool);
    finalizeMatches("synthetic sparse 2 s tail, 1 receiver", syntheticHist(1, 2000, 7), pool);
    combineMatches("short (below the pool threshold)", 2, 20000, pool);
    combineMatches("stereo, all receivers in one pass", 2, 80000, pool);
    combineMatches("16 receivers, several passes", 16, 70000, pool);
    combineMatches("long stereo, one receiver per pass", 2, 600000, pool);
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
