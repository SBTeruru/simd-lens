#include "simd_lens/loop_scanner.hpp"

#include <algorithm>
#include <cctype>

namespace simd_lens {

namespace {

bool is_ident_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool is_ident_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

constexpr int kMaxDepth = 256;  // guards recursion on pathological input

}  // namespace

LoopScanner::LoopScanner(std::string_view s) {
    int line = 1;
    bool line_start = true;  // only whitespace so far on this line
    std::size_t i = 0;
    const auto n = s.size();
    const auto newline = [&] {
        ++line;
        line_start = true;
    };

    while (i < n) {
        const char c = s[i];
        if (c == '\n') {
            newline();
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            ++i;
            continue;
        }
        // Preprocessor directive, including backslash continuations.
        if (c == '#' && line_start) {
            while (i < n && s[i] != '\n') {
                if (s[i] == '\\' && i + 1 < n && (s[i + 1] == '\n' || s[i + 1] == '\r')) {
                    i += s[i + 1] == '\r' && i + 2 < n && s[i + 2] == '\n' ? 3 : 2;
                    ++line;
                    continue;
                }
                if (s[i] == '/' && i + 1 < n && s[i + 1] == '*') break;  // comment handled below
                ++i;
            }
            continue;
        }
        line_start = false;
        // Comments.
        if (c == '/' && i + 1 < n && s[i + 1] == '/') {
            while (i < n && s[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            i += 2;
            while (i < n && !(s[i] == '*' && i + 1 < n && s[i + 1] == '/')) {
                if (s[i] == '\n') ++line;
                ++i;
            }
            i = std::min(n, i + 2);
            continue;
        }
        // Identifiers, including literal prefixes (u8"", L'', R"(...)").
        if (is_ident_start(c)) {
            std::size_t j = i;
            while (j < n && is_ident_char(s[j])) ++j;
            const std::string_view word = s.substr(i, j - i);
            if (j < n && s[j] == '"' && !word.empty() && word.back() == 'R' &&
                (word == "R" || word == "u8R" || word == "uR" || word == "UR" || word == "LR")) {
                // Raw string: R"delim( ... )delim"
                const auto open = s.find('(', j + 1);
                if (open == std::string_view::npos) {
                    i = n;
                    continue;
                }
                const std::string close = ")" + std::string(s.substr(j + 1, open - j - 1)) + "\"";
                const auto end = s.find(close, open + 1);
                const auto stop = end == std::string_view::npos ? n : end + close.size();
                line += static_cast<int>(std::count(s.begin() + static_cast<long>(i),
                                                    s.begin() + static_cast<long>(stop), '\n'));
                i = stop;
                tokens_.push_back({"\"\"", line});
                continue;
            }
            if (j < n && (s[j] == '"' || s[j] == '\'') &&
                (word == "u8" || word == "u" || word == "U" || word == "L")) {
                i = j;  // prefix of an ordinary literal: fall through to it
                continue;
            }
            tokens_.push_back({std::string(word), line});
            i = j;
            continue;
        }
        // Numbers, including digit separators (1'000) and exponents.
        if (std::isdigit(static_cast<unsigned char>(c)) ||
            (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(s[i + 1])))) {
            std::size_t j = i + 1;
            while (j < n) {
                const char d = s[j];
                if (is_ident_char(d) || d == '.' ||
                    (d == '\'' && j + 1 < n && is_ident_char(s[j + 1]))) {
                    ++j;
                } else if ((d == '+' || d == '-') && (s[j - 1] == 'e' || s[j - 1] == 'E' ||
                                                      s[j - 1] == 'p' || s[j - 1] == 'P')) {
                    ++j;
                } else {
                    break;
                }
            }
            tokens_.push_back({"0", line});
            i = j;
            continue;
        }
        // String and character literals.
        if (c == '"' || c == '\'') {
            std::size_t j = i + 1;
            while (j < n && s[j] != c && s[j] != '\n') j += s[j] == '\\' ? 2 : 1;
            i = std::min(n, j + 1);
            tokens_.push_back({"\"\"", line});
            continue;
        }
        tokens_.push_back({std::string(1, c), line});
        ++i;
    }

    // Mark the "while" of each do-while, so that it is not taken for a loop
    // header. "} while" alone is not enough: "if (c) { ... } while (d) {}".
    do_while_tail_.assign(tokens_.size(), false);
    for (std::size_t k = 0; k < tokens_.size(); ++k) {
        if (tokens_[k].text != "do") continue;
        const long body_end = statement_end(static_cast<long>(k) + 1, 0);
        const auto tail = static_cast<std::size_t>(body_end + 1);
        if (body_end >= 0 && tail < tokens_.size() && tokens_[tail].text == "while") do_while_tail_[tail] = true;
    }
}

long LoopScanner::match(long open) const {
    const std::string& o = tokens_[static_cast<std::size_t>(open)].text;
    const std::string c = o == "(" ? ")" : o == "[" ? "]" : "}";
    int depth = 0;
    for (auto i = static_cast<std::size_t>(open); i < tokens_.size(); ++i) {
        const std::string& t = tokens_[i].text;
        if (t == o) ++depth;
        if (t == c && --depth == 0) return static_cast<long>(i);
    }
    return -1;
}

long LoopScanner::statement_end(long i, int depth) const {
    const auto size = static_cast<long>(tokens_.size());
    if (i < 0 || i >= size || depth > kMaxDepth) return -1;
    const auto text = [&](long k) -> const std::string& {
        static const std::string empty;
        return k >= 0 && k < size ? tokens_[static_cast<std::size_t>(k)].text : empty;
    };
    const std::string& t = text(i);

    if (t == "{") return match(i);
    if (t == ";") return i;
    if (t == "for" || t == "while" || t == "switch" || t == "if") {
        long head = i + 1;
        if (t == "if" && (text(head) == "constexpr" || text(head) == "consteval")) ++head;
        if (text(head) != "(") return -1;
        const long close = match(head);
        if (close < 0) return -1;
        const long body_end = statement_end(close + 1, depth + 1);
        if (t == "if" && body_end >= 0 && text(body_end + 1) == "else") {
            return statement_end(body_end + 2, depth + 1);
        }
        return body_end;
    }
    if (t == "do") {
        const long body_end = statement_end(i + 1, depth + 1);
        if (body_end < 0 || text(body_end + 1) != "while" || text(body_end + 2) != "(") return -1;
        const long close = match(body_end + 2);
        if (close < 0) return -1;
        return text(close + 1) == ";" ? close + 1 : close;
    }
    if (t == "else") return statement_end(i + 1, depth + 1);

    // Expression or declaration statement: up to ';' at bracket depth 0.
    int nest = 0;
    for (long k = i; k < size; ++k) {
        const std::string& x = text(k);
        if (x == "(" || x == "[" || x == "{") ++nest;
        if (x == ")" || x == "]" || x == "}") {
            if (--nest < 0) return -1;  // ran out of the enclosing block
        }
        if (x == ";" && nest == 0) return k;
    }
    return -1;
}

bool LoopScanner::is_loop_keyword(std::size_t k) const {
    const std::string& t = tokens_[k].text;
    if (t != "for" && t != "while" && t != "do") return false;
    return !do_while_tail_[k];
}

long LoopScanner::find_loop_keyword(int line) const {
    const auto it = std::lower_bound(tokens_.begin(), tokens_.end(), line,
                                     [](const Token& t, int l) { return t.line < l; });
    for (auto k = it; k != tokens_.end() && k->line == line; ++k) {
        const auto idx = static_cast<std::size_t>(k - tokens_.begin());
        if (is_loop_keyword(idx)) return static_cast<long>(idx);
    }
    return -1;
}

std::optional<int> LoopScanner::enclosing_loop_line(int line) const {
    const auto it = std::lower_bound(tokens_.begin(), tokens_.end(), line,
                                     [](const Token& t, int l) { return t.line < l; });
    // Scanning upwards, the first loop that still contains `line` is the
    // innermost one: loops nested inside it start later.
    for (auto k = static_cast<std::size_t>(it - tokens_.begin()); k-- > 0;) {
        if (!is_loop_keyword(k)) continue;
        const long end = statement_end(static_cast<long>(k), 0);
        if (end >= 0 && tokens_[static_cast<std::size_t>(end)].line >= line) return tokens_[k].line;
    }
    return std::nullopt;
}

std::optional<int> LoopScanner::loop_end_line(int line) const {
    const long k = find_loop_keyword(line);
    if (k < 0) return std::nullopt;
    const long end = statement_end(k, 0);
    if (end < 0) return std::nullopt;
    return tokens_[static_cast<std::size_t>(end)].line;
}

}  // namespace simd_lens
