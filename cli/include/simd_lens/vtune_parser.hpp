// VTune hotspots CSV (source-line grouping) parser, docs/SPECIFICATION.md §4.2.
// Columns are located by header name, so their order does not matter.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace simd_lens {

struct VTuneRow {
    std::string source_file;  // as written by VTune (may be a bare file name)
    int source_line = 0;
    double cpu_time_sec = 0.0;
    std::optional<double> cpi_rate;
};

struct VTuneTable {
    std::vector<VTuneRow> rows;   // rows with a usable file and line
    double total_cpu_time = 0.0;  // sum over every row, including unattributed ones
    bool has_cpi = false;
};

struct VTuneParseResult {
    std::optional<VTuneTable> table;
    std::string error;  // set when table is empty
};

// Accepts comma, tab or semicolon delimiters (detected from the header),
// RFC 4180 quoting, a leading UTF-8 BOM and CRLF line ends.
VTuneParseResult parse_vtune_csv(std::string_view text);

}  // namespace simd_lens
