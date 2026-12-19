// Lightweight parser for LLVM optimization records (*.opt.yaml),
// docs/SPECIFICATION.md §4.1. Handles only the subset LLVM emits:
// "--- !Tag" documents with top-level "Key: scalar", a flow-map DebugLoc
// and an Args block sequence of single-key maps.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace simd_lens {

enum class RemarkKind { Passed, Missed, Analysis };

struct RawRemark {
    RemarkKind kind = RemarkKind::Analysis;
    std::string pass;
    std::string name;
    std::string file;
    int line = 0;
    int column = 0;
    std::string function;
    std::string message;  // Args values concatenated
    std::optional<int> vector_width;
    std::optional<int> interleave_count;
    // Set by the caller from the source: `line` is the header of a loop
    // (§5.4). An !Analysis there explains only that loop (§5.3).
    bool at_loop_header = false;
};

// Returns true for the passes simd-lens extracts: loop-vectorize and
// slp-vectorizer, plus icx/icpx's intel-slp-vectorizer.
bool is_target_pass(std::string_view pass);

// The name a target pass is reported under: intel-slp-vectorizer becomes
// slp-vectorizer, so the extension treats both alike. Others are unchanged.
std::string canonical_pass(std::string_view pass);

// Parses one .opt.yaml document stream. Documents of other passes and
// documents without a DebugLoc are dropped. Malformed lines are skipped.
std::vector<RawRemark> parse_opt_yaml(std::string_view text);

}  // namespace simd_lens
