// Output data model for simd-lens.json (docs/SPECIFICATION.md §4.3).
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace simd_lens {

inline constexpr int kSchemaVersion = 2;
inline constexpr std::string_view kGeneratorName = "simd-lens-cli 0.2.0";

enum class Status { Vectorized, Missed, Partial };

std::string_view to_string(Status status);

// Profile data of one entry, from VTune or perf.
struct ProfileStats {
    std::optional<double> cpu_time_sec;  // VTune only
    double cpu_time_percent = 0.0;
    std::optional<long long> samples;  // perf only
    std::optional<double> cpi_rate;    // VTune only, when the CSV has it
    bool includes_callees = false;     // total time from the VTune loop tree (§5.4.1)
};

// One aggregated entry, keyed by (file, line, pass).
struct Remark {
    int line = 0;
    int column = 0;  // 0 = unknown
    std::optional<int> end_line;
    Status status = Status::Missed;
    std::string pass;
    std::optional<int> vector_width;
    std::optional<int> interleave_count;
    int vectorized_instances = 0;
    int missed_instances = 0;
    std::vector<std::string> messages;
    std::optional<ProfileStats> profile;
};

struct FileEntry {
    std::optional<std::string> hash;
    std::vector<Remark> remarks;
};

struct Report {
    std::string generated_at;
    std::string workspace_root;
    std::optional<std::string> profile_source;  // "vtune" / "perf"
    std::map<std::string, FileEntry> files;  // ordered for deterministic output
};

std::string to_json(const Report& report);

}  // namespace simd_lens
