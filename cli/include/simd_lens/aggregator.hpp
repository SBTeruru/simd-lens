// !Analysis attachment and same-line aggregation (docs/SPECIFICATION.md §5.3).
#pragma once

#include <map>
#include <string>
#include <vector>

#include "simd_lens/schema.hpp"
#include "simd_lens/yaml_parser.hpp"

namespace simd_lens {

// `remarks[i].file` must already be the final output key (normalized path).
// Returns remarks grouped by file key, each list sorted by (line, pass).
std::map<std::string, std::vector<Remark>> aggregate(const std::vector<RawRemark>& remarks);

}  // namespace simd_lens
