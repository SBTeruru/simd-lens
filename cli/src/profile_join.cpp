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
    double weight = 0.0;
    double seconds = 0.0;
    bool has_seconds = false;
    long long samples = 0;
    bool has_samples = false;
    double cpi_weighted = 0.0;  // sum of cpi * weight
    double cpi_weight = 0.0;    // sum of weight for rows with a CPI

    void add(const LineStats& o) {
        weight += o.weight;
        seconds += o.seconds;
        has_seconds |= o.has_seconds;
        samples += o.samples;
        has_samples |= o.has_samples;
        cpi_weighted += o.cpi_weighted;
        cpi_weight += o.cpi_weight;
    }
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

JoinStats attach_profile(const ProfileTable& table, std::map<std::string, FileEntry>& files,
                         const std::map<std::string, std::string>& key_to_abs,
                         const std::function<std::string(std::string_view)>& normalize_abs,
                         bool case_insensitive) {
    JoinStats stats;
    std::unordered_map<std::string, std::string> abs_to_key;  // folded abs -> key
    for (const auto& [key, abs] : key_to_abs) abs_to_key.emplace(fold(abs, case_insensitive), key);

    // Resolve each distinct profiler file name once.
    std::unordered_map<std::string, std::optional<std::string>> resolved;
    std::unordered_map<std::string, bool> ambiguous;
    const auto key_for = [&](const std::string& file) -> std::optional<std::string> {
        if (const auto it = resolved.find(file); it != resolved.end()) return it->second;
        std::optional<std::string> key;
        bool amb = false;
        const std::string host = path::to_host_form(file, kWindowsHost);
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
        ambiguous[file] = amb;
        resolved.emplace(file, key);
        return key;
    };

    std::unordered_map<std::string, std::map<int, LineStats>> by_file;
    for (const ProfileRow& row : table.rows) {
        const auto key = key_for(row.source_file);
        if (!key) {
            ++(ambiguous[row.source_file] ? stats.ambiguous_rows : stats.unmatched_rows);
            continue;
        }
        ++stats.matched_rows;
        LineStats one;
        one.weight = row.weight;
        if (row.cpu_time_sec) {
            one.seconds = *row.cpu_time_sec;
            one.has_seconds = true;
        }
        if (row.samples) {
            one.samples = *row.samples;
            one.has_samples = true;
        }
        if (row.cpi_rate) {
            one.cpi_weighted = *row.cpi_rate * row.weight;
            one.cpi_weight = row.weight;
        }
        by_file[*key][row.source_line].add(one);
    }

    for (auto& [key, entry] : files) {
        const auto it = by_file.find(key);
        for (Remark& r : entry.remarks) {
            r.profile.reset();
            if (it == by_file.end()) continue;
            const int last = std::max(r.line, r.end_line.value_or(r.line));
            bool any = false;
            LineStats sum;
            for (auto l = it->second.lower_bound(r.line); l != it->second.end() && l->first <= last; ++l) {
                any = true;
                sum.add(l->second);
            }
            if (!any) continue;
            ProfileStats p;
            if (sum.has_seconds) p.cpu_time_sec = round_to(sum.seconds, 1e4);
            p.cpu_time_percent =
                table.total_weight > 0 ? round_to(sum.weight / table.total_weight * 100.0, 1e2) : 0.0;
            if (sum.has_samples) p.samples = sum.samples;
            if (sum.cpi_weight > 0) p.cpi_rate = round_to(sum.cpi_weighted / sum.cpi_weight, 1e3);
            r.profile = p;
        }
    }
    return stats;
}

}  // namespace simd_lens
