#include "simd_lens/yaml_parser.hpp"

#include <charconv>
#include <cstdint>

namespace simd_lens {

namespace {

constexpr std::string_view kWhitespace = " \t\r";

std::string_view trim(std::string_view s) {
    const auto b = s.find_first_not_of(kWhitespace);
    if (b == std::string_view::npos) return {};
    const auto e = s.find_last_not_of(kWhitespace);
    return s.substr(b, e - b + 1);
}

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Reads one scalar starting at s[pos]. In flow context a plain scalar stops
// at ',' or '}'. On return pos points just past the scalar.
std::string read_scalar(std::string_view s, std::size_t& pos, bool flow) {
    std::string out;
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t')) ++pos;
    if (pos >= s.size()) return out;

    if (s[pos] == '\'') {
        ++pos;
        while (pos < s.size()) {
            if (s[pos] == '\'') {
                if (pos + 1 < s.size() && s[pos + 1] == '\'') {
                    out += '\'';
                    pos += 2;
                    continue;
                }
                ++pos;
                break;
            }
            out += s[pos++];
        }
        return out;
    }

    if (s[pos] == '"') {
        ++pos;
        while (pos < s.size() && s[pos] != '"') {
            if (s[pos] != '\\' || pos + 1 >= s.size()) {
                out += s[pos++];
                continue;
            }
            const char e = s[pos + 1];
            pos += 2;
            switch (e) {
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                case '0': out += '\0'; break;
                case '\\': out += '\\'; break;
                case '"': out += '"'; break;
                case '/': out += '/'; break;
                case ' ': out += ' '; break;
                case 'x':
                case 'u':
                case 'U': {
                    const std::size_t digits = e == 'x' ? 2 : (e == 'u' ? 4 : 8);
                    std::uint32_t cp = 0;
                    std::size_t n = 0;
                    for (; n < digits && pos < s.size(); ++n, ++pos) {
                        const int v = hex_value(s[pos]);
                        if (v < 0) break;
                        cp = cp * 16 + static_cast<std::uint32_t>(v);
                    }
                    append_utf8(out, cp);
                    break;
                }
                default: out += e; break;
            }
        }
        if (pos < s.size()) ++pos;  // closing quote
        return out;
    }

    const std::size_t start = pos;
    while (pos < s.size() && !(flow && (s[pos] == ',' || s[pos] == '}'))) ++pos;
    return std::string(trim(s.substr(start, pos - start)));
}

int to_int(std::string_view s) {
    int v = 0;
    s = trim(s);
    std::from_chars(s.data(), s.data() + s.size(), v);
    return v;
}

// Parses "{ File: x, Line: 1, Column: 2 }".
bool parse_debug_loc(std::string_view s, RawRemark& r) {
    std::size_t pos = s.find('{');
    if (pos == std::string_view::npos) return false;
    ++pos;
    bool has_file = false;
    while (pos < s.size()) {
        while (pos < s.size() && (s[pos] == ' ' || s[pos] == ',')) ++pos;
        if (pos >= s.size() || s[pos] == '}') break;
        const auto colon = s.find(':', pos);
        if (colon == std::string_view::npos) break;
        const auto key = trim(s.substr(pos, colon - pos));
        pos = colon + 1;
        const std::string value = read_scalar(s, pos, /*flow=*/true);
        if (key == "File") {
            r.file = value;
            has_file = true;
        } else if (key == "Line") {
            r.line = to_int(value);
        } else if (key == "Column") {
            r.column = to_int(value);
        }
    }
    return has_file && r.line > 0;
}

// True when a quoted scalar starting in `v` is closed on this line.
bool quoted_complete(std::string_view v) {
    v = trim(v);
    if (v.empty() || (v[0] != '\'' && v[0] != '"')) return true;
    const char q = v[0];
    for (std::size_t i = 1; i < v.size(); ++i) {
        if (q == '"' && v[i] == '\\') {
            ++i;
        } else if (v[i] == q) {
            if (q == '\'' && i + 1 < v.size() && v[i + 1] == '\'') {
                ++i;
            } else {
                return true;
            }
        }
    }
    return false;
}

// Splits "Key: value" (value may be empty). Returns false if no ':' found.
bool split_key_value(std::string_view line, std::string_view& key, std::string_view& value) {
    const auto colon = line.find(':');
    if (colon == std::string_view::npos) return false;
    key = trim(line.substr(0, colon));
    value = line.substr(colon + 1);
    return true;
}

class LineCursor {
public:
    explicit LineCursor(std::string_view text) : text_(text) {}

    bool next(std::string_view& line) {
        if (pos_ >= text_.size()) return false;
        auto nl = text_.find('\n', pos_);
        if (nl == std::string_view::npos) nl = text_.size();
        line = text_.substr(pos_, nl - pos_);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        pos_ = nl + 1;
        return true;
    }

private:
    std::string_view text_;
    std::size_t pos_ = 0;
};

// Returns the value text, joining continuation lines of an unterminated
// quoted scalar (folded with single spaces, as YAML does).
std::string full_value(std::string_view value, LineCursor& cursor) {
    std::string joined(trim(value));
    std::string_view more;
    while (!quoted_complete(joined) && cursor.next(more)) {
        joined += ' ';
        joined += trim(more);
    }
    return joined;
}

// True when the flow map opened in `v` is closed ('}' outside quotes).
bool flow_complete(std::string_view v) {
    char quote = 0;
    for (std::size_t i = 0; i < v.size(); ++i) {
        const char c = v[i];
        if (quote == '"' && c == '\\') {
            ++i;
        } else if (quote != 0) {
            if (c == quote) quote = 0;  // '' inside '...' closes and reopens: harmless
        } else if (c == '\'' || c == '"') {
            quote = c;
        } else if (c == '}') {
            return true;
        }
    }
    return false;
}

// LLVM wraps long flow maps ("{ File: '<long path>',\n   Line: 1, Column: 0 }").
std::string full_flow_value(std::string_view value, LineCursor& cursor) {
    std::string joined(trim(value));
    std::string_view more;
    while (!flow_complete(joined) && cursor.next(more)) {
        joined += ' ';
        joined += trim(more);
    }
    return joined;
}

std::string scalar_of(std::string_view value) {
    std::size_t pos = 0;
    return read_scalar(value, pos, /*flow=*/false);
}

}  // namespace

bool is_target_pass(std::string_view pass) {
    return pass == "loop-vectorize" || pass == "slp-vectorizer" || pass == "intel-slp-vectorizer";
}

std::string canonical_pass(std::string_view pass) {
    if (pass == "intel-slp-vectorizer") return "slp-vectorizer";
    return std::string(pass);
}

std::vector<RawRemark> parse_opt_yaml(std::string_view text) {
    std::vector<RawRemark> out;
    LineCursor cursor(text);
    std::string_view line;

    bool in_doc = false;
    bool skip = false;
    bool in_args = false;
    bool has_loc = false;
    RawRemark cur;

    const auto finish = [&] {
        if (in_doc && !skip && has_loc && is_target_pass(cur.pass)) out.push_back(std::move(cur));
        in_doc = false;
        cur = RawRemark{};
    };

    while (cursor.next(line)) {
        if (line.starts_with("---")) {
            finish();
            in_doc = true;
            skip = false;
            in_args = false;
            has_loc = false;
            const auto bang = line.find('!');
            const auto tag = bang == std::string_view::npos
                                 ? std::string_view{}
                                 : trim(line.substr(bang + 1));
            if (tag == "Passed") {
                cur.kind = RemarkKind::Passed;
            } else if (tag == "Missed") {
                cur.kind = RemarkKind::Missed;
            } else {
                cur.kind = RemarkKind::Analysis;  // Analysis, AnalysisFPCommute, ...
            }
            continue;
        }
        if (line == "...") {
            finish();
            continue;
        }
        if (!in_doc || skip || trim(line).empty()) continue;

        std::string_view key;
        std::string_view value;
        if (line[0] != ' ') {
            in_args = false;
            if (!split_key_value(line, key, value)) continue;
            if (key == "Pass") {
                cur.pass = scalar_of(full_value(value, cursor));
                if (is_target_pass(cur.pass)) {
                    cur.pass = canonical_pass(cur.pass);
                } else {
                    skip = true;
                }
            } else if (key == "Name") {
                cur.name = scalar_of(full_value(value, cursor));
            } else if (key == "Function") {
                cur.function = scalar_of(full_value(value, cursor));
            } else if (key == "DebugLoc") {
                has_loc = parse_debug_loc(full_flow_value(value, cursor), cur);
            } else if (key == "Args") {
                in_args = true;
            }
            continue;
        }

        if (!in_args) continue;
        const auto body = trim(line);
        if (!body.starts_with("- ")) continue;  // nested key of an Args item (e.g. DebugLoc)
        if (!split_key_value(body.substr(2), key, value)) continue;
        if (key == "DebugLoc") continue;
        const std::string v = scalar_of(full_value(value, cursor));
        cur.message += v;
        if (key == "VectorizationFactor") {
            cur.vector_width = to_int(v);
        } else if (key == "InterleaveCount") {
            cur.interleave_count = to_int(v);
        }
    }
    finish();
    return out;
}

}  // namespace simd_lens
