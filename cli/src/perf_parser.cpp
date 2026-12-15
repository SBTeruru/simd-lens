#include "simd_lens/perf_parser.hpp"

#include <charconv>
#include <string>

namespace simd_lens {

namespace {

std::string_view trim(std::string_view s) {
    const auto b = s.find_first_not_of(" \t\r");
    if (b == std::string_view::npos) return {};
    const auto e = s.find_last_not_of(" \t\r");
    return s.substr(b, e - b + 1);
}

// Splits off the first whitespace-separated token.
std::string_view next_token(std::string_view& s) {
    s = trim(s);
    const auto end = s.find_first_of(" \t");
    const auto token = s.substr(0, end);
    s = end == std::string_view::npos ? std::string_view{} : s.substr(end);
    return token;
}

template <class T>
std::optional<T> parse_number(std::string_view s) {
    T v{};
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size()) return std::nullopt;
    return v;
}

// "path/file.cpp:42", optionally followed by " (discriminator 3)".
bool split_srcline(std::string_view srcline, std::string& file, int& line) {
    if (const auto paren = srcline.find(" ("); paren != std::string_view::npos) {
        srcline = trim(srcline.substr(0, paren));
    }
    const auto colon = srcline.rfind(':');
    if (colon == std::string_view::npos || colon == 0) return false;
    const auto n = parse_number<int>(srcline.substr(colon + 1));
    const auto f = trim(srcline.substr(0, colon));
    if (!n || *n <= 0 || f.empty() || f == "??" || f.starts_with('[')) return false;
    file = std::string(f);
    line = *n;
    return true;
}

}  // namespace

ProfileParseResult parse_perf_report(std::string_view text) {
    ProfileTable table;
    table.source = "perf";
    bool any_data = false;
    bool with_samples = false;

    std::size_t pos = 0;
    while (pos < text.size()) {
        auto nl = text.find('\n', pos);
        if (nl == std::string_view::npos) nl = text.size();
        std::string_view rest = trim(text.substr(pos, nl - pos));
        pos = nl + 1;
        if (rest.empty() || rest.starts_with('#')) continue;

        const auto overhead_tok = next_token(rest);
        if (!overhead_tok.ends_with('%')) continue;  // not a data line
        const auto overhead = parse_number<double>(overhead_tok.substr(0, overhead_tok.size() - 1));
        if (!overhead) continue;

        std::optional<long long> samples;
        std::string_view after = rest;
        const auto maybe_samples = next_token(after);
        if (const auto n = parse_number<long long>(maybe_samples)) {
            samples = n;
            rest = after;
        }
        if (!any_data) {
            with_samples = samples.has_value();
            any_data = true;
        }
        // Weight by samples when the column exists (exact), else by overhead.
        const double weight = with_samples ? static_cast<double>(samples.value_or(0)) : *overhead;
        table.total_weight += weight;

        ProfileRow row;
        if (!split_srcline(trim(rest), row.source_file, row.source_line)) {
            ++table.unresolved_rows;
            continue;
        }
        row.weight = weight;
        row.samples = samples;
        table.rows.push_back(std::move(row));
    }

    if (!any_data) {
        return {std::nullopt,
                "no data lines found (expected `perf report --stdio --no-children --sort srcline "
                "-F overhead,sample,srcline`)"};
    }
    return {std::move(table), {}};
}

}  // namespace simd_lens
