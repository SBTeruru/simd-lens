// Linux `perf report` (srcline sort, stdio) parser, docs/SPECIFICATION.md §4.2.
//
//   perf report --stdio --no-children --sort srcline -F overhead,sample,srcline \
//               --percent-limit 0 > perf.txt
//
// Each data line is "<overhead>%  [<samples>]  <file>:<line>"; '#' lines are
// comments. Rows are weighted by samples, or by overhead when there is no
// samples column. perf gives no seconds and no CPI.
#pragma once

#include <string_view>

#include "simd_lens/profile.hpp"

namespace simd_lens {

ProfileParseResult parse_perf_report(std::string_view text);

}  // namespace simd_lens
