#pragma once

// NumPy's default random stream, bit for bit: numpy.random.default_rng(seed).standard_normal().
// The glitch repair seeds a generator from each hole and shapes its fill with the draws, so the
// port needs the same numbers as the Python reference.

#include <cstdint>
#include <vector>

namespace afix::core::glitch {

class NumpyGenerator {
public:
    // default_rng(entropy) for a list of non-negative integers. One value is default_rng(int).
    explicit NumpyGenerator(const std::vector<std::uint64_t>& entropy);

    // Generator.standard_normal(): one draw.
    double standardNormal();

private:
    std::uint64_t next();
    double nextDouble();

    std::uint64_t stateHigh = 0, stateLow = 0, incHigh = 0, incLow = 0;
};

} // namespace afix::core::glitch
