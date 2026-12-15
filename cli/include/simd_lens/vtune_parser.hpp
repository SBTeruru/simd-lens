// VTune hotspots CSV (source-line grouping) parser, docs/SPECIFICATION.md §4.2.
// Columns are located by header name, so their order does not matter.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "simd_lens/profile.hpp"

namespace simd_lens {

// Accepts comma, tab or semicolon delimiters (detected from the header),
// RFC 4180 quoting, a leading UTF-8 BOM and CRLF line ends.
// Rows are weighted by CPU Time (seconds).
ProfileParseResult parse_vtune_csv(std::string_view text);

// One "[Loop at line N in func]" frame of the VTune top-down tree (§4.2.3).
struct LoopFrame {
    std::string source_file;  // as written by VTune (may be a bare file name)
    int line = 0;
    double total_sec = 0.0;  // CPU Time:Total, callees included
    int parent = -1;         // index of the nearest enclosing loop frame, -1 if none
};

struct LoopTable {
    std::vector<LoopFrame> loops;
    double total_sec = 0.0;  // the tree's "Total" row
};

struct LoopParseResult {
    std::optional<LoopTable> table;
    std::string error;  // set when table is empty
};

// Parses `vtune -report top-down -loop-mode=loop-and-function -show-as=values
// -format=csv`. Tree depth is the number of leading spaces in "Function Stack".
LoopParseResult parse_vtune_loops_csv(std::string_view text);

}  // namespace simd_lens
