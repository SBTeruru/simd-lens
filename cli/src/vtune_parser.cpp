#include "simd_lens/vtune_parser.hpp"

#include <charconv>

namespace simd_lens {

namespace {

std::string_view trim(std::string_view s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string_view::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

// Reads one CSV record starting at pos; handles quoted fields with embedded
// delimiters, doubled quotes and newlines. Returns false at end of input.
bool read_record(std::string_view text, std::size_t& pos, char delim, std::vector<std::string>& out) {
    out.clear();
    if (pos >= text.size()) return false;
    std::string field;
    bool quoted = false;
    while (pos < text.size()) {
        const char c = text[pos++];
        if (quoted) {
            if (c == '"') {
                if (pos < text.size() && text[pos] == '"') {
                    field += '"';
                    ++pos;
                } else {
                    quoted = false;
                }
            } else {
                field += c;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == delim) {
            out.push_back(std::move(field));
            field.clear();
        } else if (c == '\n') {
            break;
        } else if (c != '\r') {
            field += c;
        }
    }
    out.push_back(std::move(field));
    return true;
}

std::optional<double> to_double(std::string_view s) {
    s = trim(s);
    if (s.ends_with('s')) s.remove_suffix(1);  // tolerate "1.23s"
    if (s.empty()) return std::nullopt;
    double v = 0.0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size()) return std::nullopt;
    return v;
}

std::optional<int> to_int(std::string_view s) {
    s = trim(s);
    int v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size() || v <= 0) return std::nullopt;
    return v;
}

int find_column(const std::vector<std::string>& header, std::initializer_list<std::string_view> names) {
    for (const auto name : names) {
        for (std::size_t i = 0; i < header.size(); ++i) {
            if (trim(header[i]) == name) return static_cast<int>(i);
        }
    }
    return -1;
}

// Strips a BOM, skips blank lines before the header, detects the delimiter
// from the header and reads it. Returns false for an empty CSV.
bool read_header(std::string_view& text, std::size_t& pos, char& delim, std::vector<std::string>& header) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    pos = 0;
    while (pos < text.size() && (text[pos] == '\n' || text[pos] == '\r')) ++pos;
    const auto header_end = text.find('\n', pos);
    const std::string_view header_line = text.substr(pos, header_end == std::string_view::npos
                                                              ? std::string_view::npos
                                                              : header_end - pos);
    delim = ',';
    if (header_line.find(',') == std::string_view::npos) {
        if (header_line.find('\t') != std::string_view::npos) {
            delim = '\t';
        } else if (header_line.find(';') != std::string_view::npos) {
            delim = ';';
        }
    }
    return read_record(text, pos, delim, header);
}

// "[Loop at line 52 in accumulate]" -> 52. Other frames (functions, loops
// without a line such as "[Loop@0x140001e50 in f]") -> nullopt.
std::optional<int> loop_frame_line(std::string_view name) {
    if (!name.starts_with("[Loop")) return std::nullopt;
    constexpr std::string_view kAt = " at line ";
    const auto at = name.find(kAt);
    if (at == std::string_view::npos) return std::nullopt;
    const auto digits = name.substr(at + kAt.size());
    int v = 0;
    const auto [p, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), v);
    if (ec != std::errc{} || v <= 0) return std::nullopt;
    return v;
}

}  // namespace

ProfileParseResult parse_vtune_csv(std::string_view text) {
    std::size_t pos = 0;
    char delim = ',';
    std::vector<std::string> header;
    if (!read_header(text, pos, delim, header)) return {std::nullopt, "empty CSV"};

    const int col_file = find_column(header, {"Source File"});
    const int col_line = find_column(header, {"Source Line"});
    int col_cpu = find_column(header, {"CPU Time", "CPU Time:Self", "CPU Time:Total"});
    if (col_cpu < 0) {
        for (std::size_t i = 0; i < header.size(); ++i) {
            if (trim(header[i]).starts_with("CPU Time")) {
                col_cpu = static_cast<int>(i);
                break;
            }
        }
    }
    // Hardware sampling only. "CPI Rate" in a Microarchitecture Exploration
    // report; hotspots with sampling-mode=hw nests it under Microarchitecture
    // Usage (both seen with VTune 2025.8, §4.2.1). Never the per-core-type
    // "CPI Rate:Performance-core (P-core)".
    const int col_cpi = find_column(header, {"CPI Rate", "Microarchitecture Usage:CPI Rate"});
    if (col_file < 0 || col_line < 0 || col_cpu < 0) {
        std::string missing;
        for (const auto& [col, name] : {std::pair{col_file, "Source File"}, std::pair{col_line, "Source Line"},
                                        std::pair{col_cpu, "CPU Time"}}) {
            if (col < 0) missing += std::string(missing.empty() ? "" : ", ") + name;
        }
        return {std::nullopt, "missing column(s): " + missing +
                                  " (expected `vtune -report hotspots -group-by=source-line -format=csv`)"};
    }

    ProfileTable table;
    table.source = "vtune";
    std::vector<std::string> rec;
    const auto field = [&](int col) -> std::string_view {
        return col < static_cast<int>(rec.size()) ? std::string_view(rec[static_cast<std::size_t>(col)])
                                                  : std::string_view{};
    };
    while (read_record(text, pos, delim, rec)) {
        if (rec.size() == 1 && trim(rec[0]).empty()) continue;
        const auto cpu = to_double(field(col_cpu));
        if (!cpu) continue;
        table.total_weight += *cpu;
        const auto line = to_int(field(col_line));
        const auto file = trim(field(col_file));
        if (!line || file.empty() || file.starts_with('[')) {  // "[Unknown]" etc.
            ++table.unresolved_rows;
            continue;
        }
        ProfileRow row;
        row.source_file = std::string(file);
        row.source_line = *line;
        row.weight = *cpu;
        row.cpu_time_sec = *cpu;
        if (col_cpi >= 0) row.cpi_rate = to_double(field(col_cpi));
        table.rows.push_back(std::move(row));
    }
    return {std::move(table), {}};
}

LoopParseResult parse_vtune_loops_csv(std::string_view text) {
    std::size_t pos = 0;
    char delim = ',';
    std::vector<std::string> header;
    if (!read_header(text, pos, delim, header)) return {std::nullopt, "empty CSV"};

    const int col_stack = find_column(header, {"Function Stack"});
    const int col_total = find_column(header, {"CPU Time:Total"});
    const int col_file = find_column(header, {"Source File"});
    if (col_stack < 0 || col_total < 0 || col_file < 0) {
        return {std::nullopt,
                "missing column(s) Function Stack, CPU Time:Total or Source File (expected `vtune -report "
                "top-down -loop-mode=loop-and-function -show-as=values -format=csv`)"};
    }

    LoopTable table;
    std::optional<double> total_row;
    double top_level = 0.0;  // fallback when there is no "Total" row
    // Open frames: (depth, index of the nearest loop frame at or above it).
    std::vector<std::pair<std::size_t, int>> open;
    std::vector<std::string> rec;
    const auto field = [&](int col) -> std::string_view {
        return col < static_cast<int>(rec.size()) ? std::string_view(rec[static_cast<std::size_t>(col)])
                                                  : std::string_view{};
    };
    while (read_record(text, pos, delim, rec)) {
        const std::string_view stack = field(col_stack);
        const auto name_at = stack.find_first_not_of(' ');
        if (name_at == std::string_view::npos) continue;
        const auto total = to_double(field(col_total));
        if (!total) continue;
        const std::string_view name = trim(stack.substr(name_at));
        if (name_at == 0) {
            if (name == "Total") {
                total_row = *total;
            } else {
                top_level += *total;
            }
        }
        while (!open.empty() && open.back().first >= name_at) open.pop_back();
        int nearest = open.empty() ? -1 : open.back().second;
        if (const auto line = loop_frame_line(name)) {
            const auto file = trim(field(col_file));
            if (!file.empty() && !file.starts_with('[')) {
                table.loops.push_back({std::string(file), *line, *total, nearest});
                nearest = static_cast<int>(table.loops.size()) - 1;
            }
        }
        open.emplace_back(name_at, nearest);
    }
    table.total_sec = total_row.value_or(top_level);
    if (table.total_sec <= 0.0) return {std::nullopt, "no CPU time in the top-down tree"};
    return {std::move(table), {}};
}

}  // namespace simd_lens
