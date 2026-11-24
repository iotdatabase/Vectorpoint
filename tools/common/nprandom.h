// numpy's default random generator (np.random.default_rng(seed): SeedSequence + PCG64), so tools ported from Python
// draw the same numbers: random() and choice(n, size, p).
#pragma once

#include <cstdint>
#include <vector>

namespace tk {

class NpRng {
public:
    explicit NpRng(uint32_t seed);
    uint64_t nextU64();
    double random() { return (double)(nextU64() >> 11) * (1.0 / 9007199254740992.0); }
    // Generator.choice(len(p), size, p=p): indices drawn by the cumulative distribution.
    std::vector<int> choice(const std::vector<double>& p, size_t size);

private:
    uint64_t stateHi_ = 0, stateLo_ = 0, incHi_ = 0, incLo_ = 0;
    void step();
};

}  // namespace tk
