// VTune hotspots CSV (source-line grouping) parser, docs/SPECIFICATION.md §4.2.
// Columns are located by header name, so their order does not matter.
#pragma once

#include <string_view>

#include "simd_lens/profile.hpp"

namespace simd_lens {

// Accepts comma, tab or semicolon delimiters (detected from the header),
// RFC 4180 quoting, a leading UTF-8 BOM and CRLF line ends.
// Rows are weighted by CPU Time (seconds).
ProfileParseResult parse_vtune_csv(std::string_view text);

}  // namespace simd_lens
