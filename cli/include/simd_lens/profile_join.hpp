// Attaches VTune CPU time to aggregated remarks (docs/SPECIFICATION.md §5.4).
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>

#include "simd_lens/schema.hpp"
#include "simd_lens/vtune_parser.hpp"

namespace simd_lens {

struct JoinStats {
    std::size_t matched_rows = 0;    // rows attributed to a report file
    std::size_t unmatched_rows = 0;  // rows of files without remarks
    std::size_t ambiguous_rows = 0;  // bare file names matching several report files
};

// `key_to_abs` maps each report file key to its normalized absolute path.
// `normalize_abs` turns an absolute VTune path into the same normalized form.
// Rows are matched by full path when VTune gives an absolute path, otherwise
// by path suffix ("solver.cpp" or "src/solver.cpp"); ambiguous suffixes are dropped.
// Each remark gets the CPU time summed over [line, end_line] (or `line`),
// its share of table.total_cpu_time, and a CPU-time-weighted CPI.
JoinStats attach_vtune(const VTuneTable& table, std::map<std::string, FileEntry>& files,
                       const std::map<std::string, std::string>& key_to_abs,
                       const std::function<std::string(std::string_view)>& normalize_abs,
                       bool case_insensitive);

}  // namespace simd_lens
