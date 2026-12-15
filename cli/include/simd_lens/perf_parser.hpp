// Linux perf parsers, docs/SPECIFICATION.md §4.2.2 and §4.2.4.
#pragma once

#include <compare>
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "simd_lens/profile.hpp"

namespace simd_lens {

// `perf report` (srcline sort, stdio):
//
//   perf report --stdio --no-children --sort srcline -F overhead,sample,srcline \
//               --percent-limit 0 > perf.txt
//
// Each data line is "<overhead>%  [<samples>]  <file>:<line>"; '#' lines are
// comments. Rows are weighted by samples, or by overhead when there is no
// samples column. perf gives no seconds and no CPI.
ProfileParseResult parse_perf_report(std::string_view text);

struct SourceLoc {
    std::size_t file = 0;  // index into PerfStacks::files
    int line = 0;
    auto operator<=>(const SourceLoc&) const = default;
};

// Call stacks of `perf script -F ip,sym,srcline` (§4.2.4).
struct PerfStacks {
    std::vector<std::string> files;  // file names as perf printed them
    // Distinct source locations of one sample's stack (sorted) -> samples with that set.
    std::map<std::vector<SourceLoc>, long long> stacks;
    long long total_samples = 0;
    std::size_t max_depth = 0;  // deepest stack, in frames; 1 = recorded without call graphs
    ProfileTable self;          // innermost frame of each sample, as parse_perf_report would give
};

struct PerfStacksResult {
    std::optional<PerfStacks> stacks;
    std::string error;
};

// A sample is a block of frame lines ("\t<ip> <sym>") separated by blank
// lines; the line after a frame that reads "<file>:<line>" (optionally
// " (inlined)") is that frame's source location.
PerfStacksResult parse_perf_script(std::string_view text);

}  // namespace simd_lens
