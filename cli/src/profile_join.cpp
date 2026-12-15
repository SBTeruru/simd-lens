#include "simd_lens/profile_join.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <vector>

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

double round_to(double v, double scale) { return std::round(v * scale) / scale; }

}  // namespace

FileMatcher::FileMatcher(const std::map<std::string, std::string>& key_to_abs,
                         std::function<std::string(std::string_view)> normalize_abs, bool case_insensitive)
    : normalize_abs_(std::move(normalize_abs)), case_insensitive_(case_insensitive) {
    for (const auto& [key, abs] : key_to_abs) abs_to_key_.emplace(fold(abs), key);
}

std::string FileMatcher::fold(std::string_view s) const {
    std::string out(s);
    if (case_insensitive_) {
        for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::optional<std::string> FileMatcher::match(const std::string& file) {
    if (const auto it = resolved_.find(file); it != resolved_.end()) return it->second;
    std::optional<std::string> key;
    bool amb = false;
    const std::string host = path::to_host_form(file, kWindowsHost);
    if (path::is_absolute(host)) {
        if (const auto it = abs_to_key_.find(fold(normalize_abs_(host))); it != abs_to_key_.end()) {
            key = it->second;
        }
    } else {
        const std::string suffix = "/" + fold(path::lexically_normal(host));
        for (const auto& [folded_abs, k] : abs_to_key_) {
            if (!folded_abs.ends_with(suffix)) continue;
            if (key) {
                amb = true;
                key.reset();
                break;
            }
            key = k;
        }
    }
    ambiguous_[file] = amb;
    resolved_.emplace(file, key);
    return key;
}

bool FileMatcher::ambiguous(const std::string& file) const {
    const auto it = ambiguous_.find(file);
    return it != ambiguous_.end() && it->second;
}

JoinStats attach_profile(const ProfileTable& table, std::map<std::string, FileEntry>& files,
                         FileMatcher& matcher) {
    JoinStats stats;
    std::unordered_map<std::string, std::map<int, LineStats>> by_file;
    for (const ProfileRow& row : table.rows) {
        const auto key = matcher.match(row.source_file);
        if (!key) {
            ++(matcher.ambiguous(row.source_file) ? stats.ambiguous_rows : stats.unmatched_rows);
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

LoopJoinStats attach_loop_totals(const LoopTable& table, std::map<std::string, FileEntry>& files,
                                 FileMatcher& matcher) {
    LoopJoinStats stats;
    // Target entry of each frame, or null.
    std::vector<Remark*> target(table.loops.size(), nullptr);
    for (std::size_t i = 0; i < table.loops.size(); ++i) {
        const LoopFrame& f = table.loops[i];
        const auto key = matcher.match(f.source_file);
        if (!key) {
            ++(matcher.ambiguous(f.source_file) ? stats.ambiguous_loops : stats.unmatched_loops);
            continue;
        }
        const auto file = files.find(*key);
        if (file == files.end()) {
            ++stats.unmatched_loops;
            continue;
        }
        Remark* best = nullptr;
        for (Remark& r : file->second.remarks) {
            if (r.pass != "loop-vectorize") continue;
            if (f.line < r.line || f.line > r.end_line.value_or(r.line)) continue;
            // Innermost: the latest header; for the same header, the shortest range.
            if (!best || r.line > best->line ||
                (r.line == best->line && r.end_line.value_or(r.line) < best->end_line.value_or(best->line))) {
                best = &r;
            }
        }
        if (!best) {
            ++stats.unmatched_loops;
            continue;
        }
        ++stats.matched_loops;
        target[i] = best;
    }

    std::unordered_map<Remark*, double> totals;
    for (std::size_t i = 0; i < table.loops.size(); ++i) {
        if (!target[i]) continue;
        bool nested = false;  // an enclosing frame of the same entry already counts this time
        for (int p = table.loops[i].parent; p >= 0; p = table.loops[static_cast<std::size_t>(p)].parent) {
            if (target[static_cast<std::size_t>(p)] == target[i]) {
                nested = true;
                break;
            }
        }
        if (!nested) totals[target[i]] += table.loops[i].total_sec;
    }
    for (const auto& [r, sec] : totals) {
        ProfileStats p;
        p.cpu_time_sec = round_to(sec, 1e4);
        p.cpu_time_percent = round_to(sec / table.total_sec * 100.0, 1e2);
        if (r->profile) p.cpi_rate = r->profile->cpi_rate;
        p.includes_callees = true;
        r->profile = p;
    }
    return stats;
}

std::size_t attach_stack_totals(const PerfStacks& stacks, std::map<std::string, FileEntry>& files,
                                FileMatcher& matcher) {
    // Loop entries of each perf file name.
    std::vector<std::vector<Remark*>> loops_of(stacks.files.size());
    for (std::size_t f = 0; f < stacks.files.size(); ++f) {
        const auto key = matcher.match(stacks.files[f]);
        if (!key) continue;
        const auto file = files.find(*key);
        if (file == files.end()) continue;
        for (Remark& r : file->second.remarks) {
            if (r.pass == "loop-vectorize") loops_of[f].push_back(&r);
        }
    }

    std::unordered_map<Remark*, long long> hits;
    std::vector<Remark*> in_stack;
    for (const auto& [locs, count] : stacks.stacks) {
        in_stack.clear();
        for (const SourceLoc& loc : locs) {
            for (Remark* r : loops_of[loc.file]) {
                if (loc.line >= r->line && loc.line <= r->end_line.value_or(r->line)) in_stack.push_back(r);
            }
        }
        std::sort(in_stack.begin(), in_stack.end());
        in_stack.erase(std::unique(in_stack.begin(), in_stack.end()), in_stack.end());
        for (Remark* r : in_stack) hits[r] += count;
    }
    for (const auto& [r, n] : hits) {
        ProfileStats p;
        p.cpu_time_percent = round_to(static_cast<double>(n) / static_cast<double>(stacks.total_samples) * 100.0, 1e2);
        p.samples = n;
        p.includes_callees = true;
        r->profile = p;
    }
    return hits.size();
}

}  // namespace simd_lens
