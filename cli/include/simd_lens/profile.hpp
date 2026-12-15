// Profile samples per source line, common to the VTune and perf importers
// (docs/SPECIFICATION.md §4.2).
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace simd_lens {

struct ProfileRow {
    std::string source_file;  // as written by the profiler (may be a bare file name)
    int source_line = 0;
    double weight = 0.0;  // what cpu_time_percent is computed from (seconds or samples)
    std::optional<double> cpu_time_sec;
    std::optional<long long> samples;
    std::optional<double> cpi_rate;
};

struct ProfileTable {
    std::string source;          // "vtune" or "perf"
    std::vector<ProfileRow> rows;  // rows with a usable file and line
    double total_weight = 0.0;   // sum over every row, including unattributed ones
    std::size_t unresolved_rows = 0;  // rows without a source location (e.g. perf "main+1056")
};

struct ProfileParseResult {
    std::optional<ProfileTable> table;
    std::string error;  // set when table is empty
};

}  // namespace simd_lens
