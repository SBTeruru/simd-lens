// Attaches profile samples (VTune or perf) to aggregated remarks
// (docs/SPECIFICATION.md §5.4).
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "simd_lens/perf_parser.hpp"
#include "simd_lens/profile.hpp"
#include "simd_lens/schema.hpp"
#include "simd_lens/vtune_parser.hpp"

namespace simd_lens {

// Maps profiler file names to report file keys (§4.2.1). Absolute paths match
// by full path, others by path suffix ("solver.cpp" or "src/solver.cpp");
// a suffix matching several files is ambiguous and matches nothing.
class FileMatcher {
public:
    // `key_to_abs` maps each report file key to its normalized absolute path.
    // `normalize_abs` turns an absolute profiler path into the same normalized form.
    FileMatcher(const std::map<std::string, std::string>& key_to_abs,
                std::function<std::string(std::string_view)> normalize_abs, bool case_insensitive);

    std::optional<std::string> match(const std::string& file);
    bool ambiguous(const std::string& file) const;

private:
    std::string fold(std::string_view s) const;

    std::function<std::string(std::string_view)> normalize_abs_;
    bool case_insensitive_;
    std::unordered_map<std::string, std::string> abs_to_key_;  // folded abs -> key
    std::unordered_map<std::string, std::optional<std::string>> resolved_;
    std::unordered_map<std::string, bool> ambiguous_;
};

struct JoinStats {
    std::size_t matched_rows = 0;    // rows attributed to a report file
    std::size_t unmatched_rows = 0;  // rows of files without remarks
    std::size_t ambiguous_rows = 0;  // bare file names matching several report files
};

// Each remark gets the weight summed over [line, end_line] (or `line`) as a
// share of table.total_weight, plus the summed seconds / samples and a
// weight-averaged CPI where the rows have them.
JoinStats attach_profile(const ProfileTable& table, std::map<std::string, FileEntry>& files,
                         FileMatcher& matcher);

struct LoopJoinStats {
    std::size_t matched_loops = 0;    // loop frames attributed to a loop-vectorize entry
    std::size_t unmatched_loops = 0;  // frames of other files, or of lines without an entry
    std::size_t ambiguous_loops = 0;
};

// §5.4.1: replaces the profile of loop-vectorize entries with VTune's total
// time of their loop (callees included). A frame belongs to the innermost
// entry whose [line, end_line] holds its line; the frames of one entry are
// summed unless one is nested in another (recursion). The CPI of the
// line-based profile, if any, is kept.
LoopJoinStats attach_loop_totals(const LoopTable& table, std::map<std::string, FileEntry>& files,
                                 FileMatcher& matcher);

// §5.4.2: replaces the profile of loop-vectorize entries with the samples
// whose call stack has a frame in [line, end_line] (each sample counted once
// per entry). Returns the number of entries that got samples.
std::size_t attach_stack_totals(const PerfStacks& stacks, std::map<std::string, FileEntry>& files,
                                FileMatcher& matcher);

}  // namespace simd_lens
