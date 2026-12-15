// Output data model for simd-lens.json (docs/SPECIFICATION.md §4.3).
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace simd_lens {

inline constexpr int kSchemaVersion = 1;
inline constexpr std::string_view kGeneratorName = "simd-lens-cli 0.1.0";

enum class Status { Vectorized, Missed, Partial };

std::string_view to_string(Status status);

struct VTuneStats {
    double cpu_time_sec = 0.0;
    double cpu_time_percent = 0.0;
    std::optional<double> cpi_rate;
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
    std::optional<VTuneStats> vtune;
};

struct FileEntry {
    std::optional<std::string> hash;
    std::vector<Remark> remarks;
};

struct Report {
    std::string generated_at;
    std::string workspace_root;
    bool vtune_available = false;
    std::map<std::string, FileEntry> files;  // ordered for deterministic output
};

std::string to_json(const Report& report);

}  // namespace simd_lens
