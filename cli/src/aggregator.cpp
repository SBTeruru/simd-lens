#include "simd_lens/aggregator.hpp"

#include <algorithm>
#include <cstdlib>
#include <tuple>
#include <unordered_set>

namespace simd_lens {

namespace {

// Picks the !Missed remark an !Analysis remark explains, or -1.
// Priority: same line; same function at the nearest line at or above;
// same function at the nearest line in either direction.
std::ptrdiff_t find_missed_target(const RawRemark& analysis,
                                  const std::vector<RawRemark>& remarks,
                                  const std::vector<std::size_t>& missed) {
    std::ptrdiff_t same_line = -1;
    std::ptrdiff_t above = -1;
    std::ptrdiff_t nearest = -1;
    int above_line = 0;
    int nearest_dist = 0;
    for (const std::size_t i : missed) {
        const RawRemark& m = remarks[i];
        if (m.pass != analysis.pass || m.file != analysis.file) continue;
        if (m.line == analysis.line) {
            same_line = static_cast<std::ptrdiff_t>(i);
            break;
        }
        if (m.function != analysis.function) continue;
        if (m.line < analysis.line && (above < 0 || m.line > above_line)) {
            above = static_cast<std::ptrdiff_t>(i);
            above_line = m.line;
        }
        const int dist = std::abs(m.line - analysis.line);
        if (nearest < 0 || dist < nearest_dist) {
            nearest = static_cast<std::ptrdiff_t>(i);
            nearest_dist = dist;
        }
    }
    if (same_line >= 0) return same_line;
    if (above >= 0) return above;
    return nearest;
}

// For an !Analysis on a loop header: the !Missed remark of the same loop
// (same file, line, pass and function), or -1. `vectorized` tells whether
// that loop has a !Passed remark there instead.
std::ptrdiff_t find_header_target(const RawRemark& analysis, const std::vector<RawRemark>& remarks,
                                  bool& vectorized) {
    vectorized = false;
    for (std::size_t i = 0; i < remarks.size(); ++i) {
        const RawRemark& m = remarks[i];
        if (m.kind == RemarkKind::Analysis || m.line != analysis.line || m.pass != analysis.pass ||
            m.function != analysis.function || m.file != analysis.file) {
            continue;
        }
        if (m.kind == RemarkKind::Missed) return static_cast<std::ptrdiff_t>(i);
        vectorized = true;
    }
    return -1;
}

struct Group {
    Remark remark;
    std::unordered_set<std::string> seen_messages;
};

void add_message(Group& g, const std::string& msg) {
    if (msg.empty()) return;
    if (g.seen_messages.insert(msg).second) g.remark.messages.push_back(msg);
}

template <class T>
void keep_max(std::optional<T>& acc, const std::optional<T>& v) {
    if (v && (!acc || *v > *acc)) acc = v;
}

}  // namespace

std::map<std::string, std::vector<Remark>> aggregate(const std::vector<RawRemark>& remarks) {
    // 1. Attach each !Analysis to a !Missed remark of the same pass.
    std::vector<std::size_t> missed;
    for (std::size_t i = 0; i < remarks.size(); ++i) {
        if (remarks[i].kind == RemarkKind::Missed) missed.push_back(i);
    }
    // An !Analysis on a loop header explains only that loop. When the loop has
    // no !Missed there (Clang 22 reports some early-exit loops with the
    // !Analysis alone), the first such !Analysis stands for the !Missed.
    std::vector<std::vector<std::size_t>> explanations(remarks.size());
    std::vector<bool> stands_for_missed(remarks.size(), false);
    std::map<std::tuple<std::string, int, std::string, std::string>, std::size_t> standing;
    for (std::size_t i = 0; i < remarks.size(); ++i) {
        const RawRemark& a = remarks[i];
        if (a.kind != RemarkKind::Analysis) continue;
        std::ptrdiff_t target = -1;
        if (a.at_loop_header) {
            bool vectorized = false;
            target = find_header_target(a, remarks, vectorized);
            if (target < 0) {
                if (vectorized) continue;  // nothing missed to explain
                const auto [it, first] = standing.try_emplace({a.file, a.line, a.pass, a.function}, i);
                if (first) {
                    stands_for_missed[i] = true;
                    continue;
                }
                target = static_cast<std::ptrdiff_t>(it->second);
            }
        } else {
            target = find_missed_target(a, remarks, missed);
        }
        if (target >= 0) explanations[static_cast<std::size_t>(target)].push_back(i);
    }

    // 2. Aggregate Passed / Missed remarks by (file, line, pass).
    std::map<std::tuple<std::string, int, std::string>, Group> groups;
    for (std::size_t i = 0; i < remarks.size(); ++i) {
        const RawRemark& r = remarks[i];
        if (r.kind == RemarkKind::Analysis && !stands_for_missed[i]) continue;
        Group& g = groups[{r.file, r.line, r.pass}];
        Remark& out = g.remark;
        if (out.line == 0) {
            out.line = r.line;
            out.pass = r.pass;
        }
        if (r.column > 0 && (out.column == 0 || r.column < out.column)) out.column = r.column;
        if (r.kind == RemarkKind::Passed) {
            ++out.vectorized_instances;
            keep_max(out.vector_width, r.vector_width);
            keep_max(out.interleave_count, r.interleave_count);
        } else {
            ++out.missed_instances;
        }
        add_message(g, r.message);
        for (const std::size_t a : explanations[i]) add_message(g, remarks[a].message);
    }

    // 3. Decide status and emit per file. std::map order gives (line, pass) sorting.
    std::map<std::string, std::vector<Remark>> files;
    for (auto& [key, g] : groups) {
        Remark& out = g.remark;
        if (out.missed_instances == 0) {
            out.status = Status::Vectorized;
        } else if (out.vectorized_instances == 0) {
            out.status = Status::Missed;
        } else {
            out.status = Status::Partial;
        }
        if (out.pass == "slp-vectorizer") {
            out.vector_width.reset();
            out.interleave_count.reset();
        }
        files[std::get<0>(key)].push_back(std::move(out));
    }
    return files;
}

}  // namespace simd_lens
