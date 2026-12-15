// Attaches profile samples (VTune or perf) to aggregated remarks
// (docs/SPECIFICATION.md §5.4).
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>

#include "simd_lens/profile.hpp"
#include "simd_lens/schema.hpp"

namespace simd_lens {

struct JoinStats {
    std::size_t matched_rows = 0;    // rows attributed to a report file
    std::size_t unmatched_rows = 0;  // rows of files without remarks
    std::size_t ambiguous_rows = 0;  // bare file names matching several report files
};

// `key_to_abs` maps each report file key to its normalized absolute path.
// `normalize_abs` turns an absolute profiler path into the same normalized form.
// Rows are matched by full path when the profiler gives an absolute path,
// otherwise by path suffix ("solver.cpp" or "src/solver.cpp"); ambiguous
// suffixes are dropped. Each remark gets the weight summed over
// [line, end_line] (or `line`) as a share of table.total_weight, plus the
// summed seconds / samples and a weight-averaged CPI where the rows have them.
JoinStats attach_profile(const ProfileTable& table, std::map<std::string, FileEntry>& files,
                         const std::map<std::string, std::string>& key_to_abs,
                         const std::function<std::string(std::string_view)>& normalize_abs,
                         bool case_insensitive);

}  // namespace simd_lens
