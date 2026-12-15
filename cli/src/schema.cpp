#include "simd_lens/schema.hpp"

#include <format>

namespace simd_lens {

std::string_view to_string(Status status) {
    switch (status) {
        case Status::Vectorized: return "vectorized";
        case Status::Missed: return "missed";
        case Status::Partial: return "partial";
    }
    return "missed";
}

namespace {

void append_string(std::string& out, std::string_view s) {
    out += '"';
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += std::format("\\u{:04x}", c);
                } else {
                    out += ch;  // UTF-8 passes through unchanged
                }
        }
    }
    out += '"';
}

template <class T>
void append_optional(std::string& out, const std::optional<T>& v) {
    if (v) {
        out += std::format("{}", *v);
    } else {
        out += "null";
    }
}

void append_remark(std::string& out, const Remark& r, std::string_view ind) {
    out += std::format("{}{{\n", ind);
    out += std::format("{}  \"line\": {},\n", ind, r.line);
    out += std::format("{}  \"column\": {},\n", ind, r.column);
    out += std::format("{}  \"end_line\": ", ind);
    append_optional(out, r.end_line);
    out += std::format(",\n{}  \"status\": \"{}\",\n", ind, to_string(r.status));
    out += std::format("{}  \"pass\": ", ind);
    append_string(out, r.pass);
    out += std::format(",\n{}  \"vector_width\": ", ind);
    append_optional(out, r.vector_width);
    out += std::format(",\n{}  \"interleave_count\": ", ind);
    append_optional(out, r.interleave_count);
    out += std::format(",\n{}  \"instances\": {{ \"vectorized\": {}, \"missed\": {} }},\n", ind,
                       r.vectorized_instances, r.missed_instances);
    out += std::format("{}  \"messages\": [", ind);
    for (std::size_t i = 0; i < r.messages.size(); ++i) {
        out += i == 0 ? "\n" : ",\n";
        out += std::format("{}    ", ind);
        append_string(out, r.messages[i]);
    }
    out += r.messages.empty() ? "],\n" : std::format("\n{}  ],\n", ind);
    out += std::format("{}  \"profile\": ", ind);
    if (r.profile) {
        out += "{ \"cpu_time_sec\": ";
        append_optional(out, r.profile->cpu_time_sec);
        out += std::format(", \"cpu_time_percent\": {}, \"samples\": ", r.profile->cpu_time_percent);
        append_optional(out, r.profile->samples);
        out += ", \"cpi_rate\": ";
        append_optional(out, r.profile->cpi_rate);
        out += std::format(", \"includes_callees\": {} }}", r.profile->includes_callees);
    } else {
        out += "null";
    }
    out += std::format("\n{}}}", ind);
}

}  // namespace

std::string to_json(const Report& report) {
    std::string out;
    out += "{\n";
    out += std::format("  \"version\": {},\n", kSchemaVersion);
    out += "  \"generator\": ";
    append_string(out, kGeneratorName);
    out += ",\n  \"generated_at\": ";
    append_string(out, report.generated_at);
    out += ",\n  \"workspace_root\": ";
    append_string(out, report.workspace_root);
    out += ",\n  \"profile_source\": ";
    if (report.profile_source) {
        append_string(out, *report.profile_source);
    } else {
        out += "null";
    }
    out += ",\n";
    out += "  \"files\": {";
    bool first_file = true;
    for (const auto& [key, entry] : report.files) {
        out += first_file ? "\n" : ",\n";
        first_file = false;
        out += "    ";
        append_string(out, key);
        out += ": {\n      \"hash\": ";
        if (entry.hash) {
            append_string(out, *entry.hash);
        } else {
            out += "null";
        }
        out += ",\n      \"remarks\": [";
        for (std::size_t i = 0; i < entry.remarks.size(); ++i) {
            out += i == 0 ? "\n" : ",\n";
            append_remark(out, entry.remarks[i], "        ");
        }
        out += entry.remarks.empty() ? "]\n    }" : "\n      ]\n    }";
    }
    out += first_file ? "}\n" : "\n  }\n";
    out += "}\n";
    return out;
}

}  // namespace simd_lens
