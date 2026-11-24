#include "nprandom.h"

#include <algorithm>
#include <intrin.h>

namespace tk {

namespace {

// 128-bit helpers (hi, lo).
void mul128(uint64_t ah, uint64_t al, uint64_t bh, uint64_t bl, uint64_t& rh, uint64_t& rl) {
    uint64_t hi;
    rl = _umul128(al, bl, &hi);
    rh = hi + al * bh + ah * bl;
}
void add128(uint64_t& h, uint64_t& l, uint64_t bh, uint64_t bl) {
    uint64_t nl = l + bl;
    h = h + bh + (nl < l ? 1 : 0);
    l = nl;
}

// numpy's SeedSequence(seed).generate_state(4, uint64) for one 32-bit entropy word.
void seedSequence(uint32_t entropy, uint64_t out[4]) {
    const uint32_t INIT_A = 0x43b0d7e5, MULT_A = 0x931e8875, INIT_B = 0x8b51f9dd, MULT_B = 0x58f38ded;
    const uint32_t MIX_MULT_L = 0xca01f9dd, MIX_MULT_R = 0x4973f715;
    uint32_t hashConst = INIT_A;
    auto hashmix = [&](uint32_t v) {
        v ^= hashConst;
        hashConst *= MULT_A;
        v *= hashConst;
        v ^= v >> 16;
        return v;
    };
    auto mix = [](uint32_t x, uint32_t y) {
        uint32_t r = MIX_MULT_L * x - MIX_MULT_R * y;
        r ^= r >> 16;
        return r;
    };
    uint32_t pool[4];
    for (int i = 0; i < 4; ++i) pool[i] = hashmix(i == 0 ? entropy : 0u);
    for (int s = 0; s < 4; ++s)
        for (int d = 0; d < 4; ++d)
            if (s != d) pool[d] = mix(pool[d], hashmix(pool[s]));
    uint32_t words[8];
    hashConst = INIT_B;
    for (int i = 0; i < 8; ++i) {
        uint32_t v = pool[i % 4];
        v ^= hashConst;
        hashConst *= MULT_B;
        v *= hashConst;
        v ^= v >> 16;
        words[i] = v;
    }
    for (int i = 0; i < 4; ++i) out[i] = (uint64_t)words[2 * i] | ((uint64_t)words[2 * i + 1] << 32);
}

const uint64_t MULT_HI = 2549297995355413924ull, MULT_LO = 4865540595714422341ull;

}  // namespace

void NpRng::step() {
    uint64_t h, l;
    mul128(stateHi_, stateLo_, MULT_HI, MULT_LO, h, l);
    add128(h, l, incHi_, incLo_);
    stateHi_ = h;
    stateLo_ = l;
}

NpRng::NpRng(uint32_t seed) {
    uint64_t v[4];
    seedSequence(seed, v);
    // pcg64_set_seed: seed = (v[0] << 64) | v[1], inc = (v[2] << 64) | v[3]; pcg_setseq_128_srandom_r.
    const uint64_t initHi = v[0], initLo = v[1], seqHi = v[2], seqLo = v[3];
    incHi_ = (seqHi << 1) | (seqLo >> 63);
    incLo_ = (seqLo << 1) | 1u;
    stateHi_ = stateLo_ = 0;
    step();
    add128(stateHi_, stateLo_, initHi, initLo);
    step();
}

uint64_t NpRng::nextU64() {
    step();
    const uint64_t x = stateHi_ ^ stateLo_;
    const unsigned rot = (unsigned)(stateHi_ >> 58);
    return (x >> rot) | (x << ((64 - rot) & 63));
}

std::vector<int> NpRng::choice(const std::vector<double>& p, size_t size) {
    std::vector<double> cdf(p.size());
    double acc = 0;
    for (size_t i = 0; i < p.size(); ++i) cdf[i] = acc += p[i];
    const double last = cdf.back();
    for (double& c : cdf) c /= last;
    std::vector<int> out(size);
    for (size_t k = 0; k < size; ++k) {
        const double u = random();
        out[k] = (int)(std::upper_bound(cdf.begin(), cdf.end(), u) - cdf.begin());
    }
    return out;
}

}  // namespace tk
