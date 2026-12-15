#include "simd_lens/profile_join.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <unordered_map>

#include "simd_lens/path_normalizer.hpp"

namespace simd_lens {

namespace {

struct LineStats {
    double cpu = 0.0;
    double cpi_weighted = 0.0;  // sum of cpi * cpu
    double cpi_weight = 0.0;    // sum of cpu for rows with a CPI
};

std::string fold(std::string_view s, bool case_insensitive) {
    std::string out(s);
    if (case_insensitive) {
        for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

double round_to(double v, double scale) { return std::round(v * scale) / scale; }

}  // namespace

JoinStats attach_vtune(const VTuneTable& table, std::map<std::string, FileEntry>& files,
                       const std::map<std::string, std::string>& key_to_abs,
                       const std::function<std::string(std::string_view)>& normalize_abs,
                       bool case_insensitive) {
    JoinStats stats;
    std::unordered_map<std::string, std::string> abs_to_key;  // folded abs -> key
    for (const auto& [key, abs] : key_to_abs) abs_to_key.emplace(fold(abs, case_insensitive), key);

    // Resolve each distinct VTune file name once.
    std::unordered_map<std::string, std::optional<std::string>> resolved;  // vtune name -> key
    std::unordered_map<std::string, bool> ambiguous;
    const auto key_for = [&](const std::string& vtune_file) -> std::optional<std::string> {
        if (const auto it = resolved.find(vtune_file); it != resolved.end()) return it->second;
        std::optional<std::string> key;
        bool amb = false;
        const std::string host = path::to_host_form(vtune_file, kWindowsHost);
        if (path::is_absolute(host)) {
            if (const auto it = abs_to_key.find(fold(normalize_abs(host), case_insensitive));
                it != abs_to_key.end()) {
                key = it->second;
            }
        } else {
            const std::string suffix = "/" + fold(path::lexically_normal(host), case_insensitive);
            for (const auto& [folded_abs, k] : abs_to_key) {
                if (!folded_abs.ends_with(suffix)) continue;
                if (key) {
                    amb = true;
                    key.reset();
                    break;
                }
                key = k;
            }
        }
        ambiguous[vtune_file] = amb;
        resolved.emplace(vtune_file, key);
        return key;
    };

    std::unordered_map<std::string, std::map<int, LineStats>> by_file;
    for (const VTuneRow& row : table.rows) {
        const auto key = key_for(row.source_file);
        if (!key) {
            ++(ambiguous[row.source_file] ? stats.ambiguous_rows : stats.unmatched_rows);
            continue;
        }
        ++stats.matched_rows;
        LineStats& ls = by_file[*key][row.source_line];
        ls.cpu += row.cpu_time_sec;
        if (row.cpi_rate) {
            ls.cpi_weighted += *row.cpi_rate * row.cpu_time_sec;
            ls.cpi_weight += row.cpu_time_sec;
        }
    }

    for (auto& [key, entry] : files) {
        const auto it = by_file.find(key);
        for (Remark& r : entry.remarks) {
            r.vtune.reset();
            if (it == by_file.end()) continue;
            const int last = std::max(r.line, r.end_line.value_or(r.line));
            bool any = false;
            LineStats sum;
            for (auto l = it->second.lower_bound(r.line); l != it->second.end() && l->first <= last; ++l) {
                any = true;
                sum.cpu += l->second.cpu;
                sum.cpi_weighted += l->second.cpi_weighted;
                sum.cpi_weight += l->second.cpi_weight;
            }
            if (!any) continue;
            VTuneStats v;
            v.cpu_time_sec = round_to(sum.cpu, 1e4);
            v.cpu_time_percent =
                table.total_cpu_time > 0 ? round_to(sum.cpu / table.total_cpu_time * 100.0, 1e2) : 0.0;
            if (sum.cpi_weight > 0) v.cpi_rate = round_to(sum.cpi_weighted / sum.cpi_weight, 1e3);
            r.vtune = v;
        }
    }
    return stats;
}

}  // namespace simd_lens
