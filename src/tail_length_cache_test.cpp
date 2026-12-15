#include "tail.hpp"
#include "bake_pool.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <random>

using namespace verb;

namespace {
constexpr int order = 1, rays = 1024;
int checks = 0, failures = 0;

void check(bool good, const char* name) {
    ++checks;
    if (!good) {
        ++failures;
        std::printf("FAIL %s\n", name);
    }
}

Scene room() {
    std::istringstream input(R"(
length 0.5
height 3
material Room 0.38 0.32 0.28 0.26 0.26 0.3 0.35 0.1 0.2
material Soft 0.65 0.65 0.7 0.7 0.72 0.75 0.8 0.1 0.2
floor Room
ceiling Room
wall 0 0 8 0 Room
wall 8 0 8 6 Room
wall 8 6 0 6 Room
wall 0 6 0 0 Room
zone floor Soft 1 1 3 1 3 3 1 3
zone ceiling Soft at 2.5 5 1 7 1 7 3 5 3
listener 5 4 1.3 0
source S1 2 2 1.4 20 0.4 0 0
source S2 2 3 1.4 10 0 0 0
receiver L 5 3.91 1.3 0 0.5 0 0
receiver R 5 4.09 1.3 0 0.5 0 0
#@verbroom-editor-v1 wall 1 "Right" "Surface" 0 0
#@verbroom-editor-v2 stateAxis 1 "Material" interp linear minMs 20
#@verbroom-editor-v2 stateKey 1 0 "Base" pos 0
#@verbroom-editor-v2 stateKey 1 1 "Soft" pos 1
#@verbroom-editor-v2 stateSet 1 1 group "Surface" Soft
)");
    return parseScene(input, "K1 length probe fixture");
}

std::optional<double> lookup(const Scene& sc, int er = order, double absorption = 1., int count = rays) {
    return cachedEffectiveTailSeconds(sc, er, absorption, false, {}, {}, count);
}

bool same(std::optional<double> cached, double fresh) {
    return cached && std::memcmp(&*cached, &fresh, sizeof fresh) == 0;
}
}  // namespace

int main() {
    Scene base = room();
    base.seed = 481251;
    auto profile = std::make_shared<DirectivityProfile>();
    profile->order = 0;
    for (auto& band : profile->coeffs) band = {1.f};
    base.receivers[0].directivity = profile;
    const double reference = effectiveTailSeconds(base, order, {}, {}, rays);
    check(!lookup(base), "cold lookup");
    check(same(cachedEffectiveTailSeconds(base, order, 1., true, {}, {}, rays), reference), "cold result");
    check(same(lookup(base), reference), "warm result");
    auto miss = [&](const char* name, auto edit) {
        Scene changed = base;
        edit(changed);
        check(!lookup(changed), name);
    };
    miss("seed", [](Scene& s) { ++s.seed; });
    miss("sample rate", [](Scene& s) { s.sr = 96000; });
    miss("minimum", [](Scene& s) { s.length += .01; });
    miss("height", [](Scene& s) { s.height += .01; });
    miss("temperature", [](Scene& s) { s.tempC += .01; });
    miss("humidity", [](Scene& s) { s.humidity += .01; });
    miss("sphere", [](Scene& s) { s.detectRadius += .01; });
    miss("infinite ceiling", [](Scene& s) { s.ceilingInfinite = true; });
    miss("wall corner", [](Scene& s) { s.walls[1].ax = std::nextafter(s.walls[1].ax, 9.); });
    miss("wall height", [](Scene& s) { s.walls[1].z0 += .01; });
    miss("wall material", [](Scene& s) { s.walls[1].mat = s.floorZones[0].mat; });
    miss("floor material", [](Scene& s) { s.floorMat = s.floorZones[0].mat; });
    miss("ceiling material", [](Scene& s) { s.ceilMat = -1; });
    miss("zone polygon", [](Scene& s) { s.floorZones[0].poly[0].first += .01; });
    miss("zone material", [](Scene& s) { s.floorZones[0].mat = s.floorMat; });
    miss("plate height", [](Scene& s) { s.ceilZones[0].z += .01; });
    miss("plate material", [](Scene& s) { s.ceilZones[0].mat = s.ceilMat; });
    miss("material absorption", [](Scene& s) { s.mats[s.floorMat].alpha[1] += .01; });
    miss("material transmission below text cutoff", [](Scene& s) { s.mats[s.floorMat].tau[1] = 1e-14; });
    miss("material scattering LF", [](Scene& s) { s.mats[s.floorMat].scatter += .01; });
    miss("material scattering HF", [](Scene& s) { s.mats[s.floorMat].scatterHf += .01; });
    miss("listener position", [](Scene& s) { s.listenerPos.z += .01; });
    miss("listener yaw", [](Scene& s) { s.listenerYaw += .01; });
    miss("first source position", [](Scene& s) { s.sources[0].pos.x += .01; });
    miss("second source position", [](Scene& s) { s.sources[1].pos.y += .01; });
    miss("source azimuth", [](Scene& s) { s.sources[0].azimuthDeg += .01; });
    miss("source elevation", [](Scene& s) { s.sources[0].elevationDeg += .01; });
    miss("source pattern", [](Scene& s) { s.sources[0].pattern += .01; });
    miss("source gain", [](Scene& s) { s.sources[0].gainDb += .01; });
    miss("receiver position", [](Scene& s) { s.receivers[1].pos.x += .01; });
    miss("receiver order", [](Scene& s) { std::swap(s.receivers[0], s.receivers[1]); });
    miss("receiver pattern HF", [](Scene& s) { s.receivers[1].patternHf = .5; });
    miss("receiver AmbiX index", [](Scene& s) { s.receivers[1].shIndex = 0; });
    miss("receiver gain", [](Scene& s) { s.receivers[1].gainDb += .01; });
    miss("profile aim", [](Scene& s) { s.receivers[0].aimRollDeg += .01; });
    miss("profile amount", [](Scene& s) { s.receivers[0].instrumentAmount -= .01; });
    miss("profile coefficients with unchanged ID", [&](Scene& s) {
        auto changed = std::make_shared<DirectivityProfile>(*profile);
        changed->coeffs[3][0] += .01f;
        s.receivers[0].directivity = changed;
    });
    miss("clutter seed", [](Scene& s) { ++s.clutter.seed; });
    miss("roughness", [](Scene& s) { s.roughness = .01; });
    miss("state override", [](Scene& s) { s.stateAxes[0].keys[1].overrides[0].mat = s.floorMat; });
    miss("state key position", [](Scene& s) { s.stateAxes[0].keys[1].pos = .9; });
    miss("state surface group", [](Scene& s) { s.walls[1].editor.group = "Other"; });
    check(!lookup(base, order + 1), "ER order");
    check(!lookup(base, order, .95), "absorption scale");
    check(!lookup(base, order, 1., rays + 1), "probe ray count");
    Scene copy = base;
    copy.receivers[0].directivity = std::make_shared<DirectivityProfile>(*profile);
    check(same(lookup(copy), reference), "profile with identical contents at another address");
    copy.portals.emplace_back();
    check(same(lookup(copy), reference), "Echo portal is outside the trace");

    const auto closed = buildStateKeyScene(base, 1, 0);
    const auto opened = buildStateKeyScene(base, 1, 1);
    cachedEffectiveTailSeconds(closed, order, 1., true, {}, {}, rays);
    check(!lookup(opened), "resolved material key changes the cache key at the same pose");
    auto scaled = opened;
    constexpr double absorption = .87;
    for (auto& m : scaled.mats)
        for (auto& alpha : m.alpha) alpha *= absorption;  // the fixture uses opaque, unclipped materials
    const double scaledReference = effectiveTailSeconds(scaled, order, {}, {}, rays);
    check(same(cachedEffectiveTailSeconds(opened, order, absorption, true, {}, {}, rays), scaledReference),
          "absorption is applied exactly once");

    BakePool pool(4);
    std::mt19937 rng(59391);
    std::uniform_real_distribution<double> offset(-.26, .26);
    for (int i = 0; i < 10; ++i) {
        auto pose = buildStateKeyScene(base, 1, i % 2);
        pose.seed += i + 1;
        pose.height += offset(rng);
        pose.mats[pose.floorMat].scatter += .15 * offset(rng);
        for (auto& source : pose.sources) {
            source.pos.x += offset(rng);
            source.azimuthDeg += 100 * offset(rng);
        }
        const Vec3 move{offset(rng), offset(rng), offset(rng)};
        for (auto& receiver : pose.receivers) receiver.pos = receiver.pos + move;
        pose.listenerPos = pose.listenerPos + move;
        const auto serial = effectiveTailSeconds(pose, order, {}, {}, 2051);
        check(same(cachedEffectiveTailSeconds(pose, order, 1., true, {}, {&pool, 4}, 2051), serial),
              "random material key and pose cold, parallel vs serial");
        check(same(lookup(pose, order, 1., 2051), serial), "random material key and pose warm");
    }
    auto interrupted = base;
    interrupted.seed += 90;
    int polls = 0;
    const auto cancel = [&] { return ++polls > 4; };
    try {
        cachedEffectiveTailSeconds(interrupted, order, 1., true, cancel, {}, rays);
        check(false, "cancel during tracing throws");
    } catch (const std::runtime_error&) {
        check(polls > 4 && !lookup(interrupted), "cancelled trace leaves no entry");
    }
    const auto fresh = effectiveTailSeconds(interrupted, order, {}, {}, rays);
    auto a = std::async(std::launch::async, [&] {
        return cachedEffectiveTailSeconds(interrupted, order, 1., true, {}, {}, rays);
    });
    check(same(cachedEffectiveTailSeconds(interrupted, order, 1., true, {}, {}, rays), fresh) &&
          same(a.get(), fresh) && same(lookup(interrupted), fresh), "concurrent retry has exact result");

    auto emptyRoom = base;
    emptyRoom.walls.clear();
    emptyRoom.seed = 59023;
    polls = 0;
    try {
        cachedEffectiveTailSeconds(emptyRoom, order, 1., true, [&] { return ++polls == 2; }, {}, rays);
        check(false, "cancel before publication throws");
    } catch (const std::runtime_error&) {
        check(!lookup(emptyRoom), "cancel before publication leaves no entry");
    }
    auto fill = [&](int seed) {
        emptyRoom.seed = seed;
        cachedEffectiveTailSeconds(emptyRoom, order, 1., true, {}, {}, rays);
    };
    for (int seed = 0; seed < 64; ++seed) fill(seed);
    emptyRoom.seed = 0;
    check(lookup(emptyRoom).has_value(), "64th most recent entry is retained and touched");
    fill(64);
    emptyRoom.seed = 1;
    check(!lookup(emptyRoom), "least recently used entry is evicted");
    emptyRoom.seed = 0;
    check(lookup(emptyRoom).has_value(), "touched entry survives eviction");
    std::printf("Tail length cache %d/%d\n", checks - failures, checks);
    return failures != 0;
}
