// Parser for Intel icx/icpx optimization reports (*.optrpt, -qopt-report=3),
// docs/SPECIFICATION.md §4.1.1. icx/icpx keep loop vectorization results out
// of the YAML record; this report is the only place they appear.
#pragma once

#include <string_view>
#include <vector>

#include "simd_lens/yaml_parser.hpp"

namespace simd_lens {

// Returns one loop-vectorize remark per reported loop that has a
// vectorization verdict: Passed for "LOOP WAS VECTORIZED", Missed for
// "loop was not vectorized: ...", plus Analysis remarks carrying the
// details of a missed loop. Remainder and peeled loops and loops at line 0
// are skipped, and so are two verdicts that do not describe the loop itself:
// "outer loop is not an auto-vectorization candidate" (#15541) and the
// multiversioning fall-back (#15615, taken only when a runtime check fails).
std::vector<RawRemark> parse_optrpt(std::string_view text);

}  // namespace simd_lens
