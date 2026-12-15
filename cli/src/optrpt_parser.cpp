#include "simd_lens/optrpt_parser.hpp"

#include <charconv>
#include <format>
#include <optional>
#include <string>

namespace simd_lens {

namespace {

constexpr std::string_view kWhitespace = " \t\r";

std::string_view trim(std::string_view s) {
    const auto b = s.find_first_not_of(kWhitespace);
    if (b == std::string_view::npos) return {};
    const auto e = s.find_last_not_of(kWhitespace);
    return s.substr(b, e - b + 1);
}

bool istarts_with(std::string_view s, std::string_view prefix) {
    if (s.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        if (lower(s[i]) != lower(prefix[i])) return false;
    }
    return true;
}

std::optional<int> to_int(std::string_view s) {
    s = trim(s);
    int v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || p != s.data() + s.size()) return std::nullopt;
    return v;
}

struct Location {
    std::string file;
    int line = 0;
    int column = 0;
};

// "<file> (<line>, <column>)". The file may contain parentheses
// ("Program Files (x86)"), so the location is taken from the last " (".
std::optional<Location> parse_location(std::string_view s) {
    s = trim(s);
    const auto open = s.rfind(" (");
    if (open == std::string_view::npos || !s.ends_with(')')) return std::nullopt;
    const auto inner = s.substr(open + 2, s.size() - open - 3);
    const auto comma = inner.find(',');
    if (comma == std::string_view::npos) return std::nullopt;
    const auto line = to_int(inner.substr(0, comma));
    const auto column = to_int(inner.substr(comma + 1));
    if (!line || !column) return std::nullopt;
    return Location{std::string(trim(s.substr(0, open))), *line, *column};
}

std::string_view base_name(std::string_view p) {
    const auto slash = p.find_last_of("/\\");
    return slash == std::string_view::npos ? p : p.substr(slash + 1);
}

// "[ C:\src\a.cpp (19, 0) ]" -> "line 19" inside the loop's own file,
// "b.hpp:19" elsewhere. Anything unparsable is kept as written.
std::string shorten_references(std::string_view text, std::string_view loop_file) {
    std::string out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto open = text.find("[ ", pos);
        const auto close = open == std::string_view::npos ? open : text.find(" ]", open + 2);
        if (close == std::string_view::npos) break;
        const auto loc = parse_location(text.substr(open + 2, close - open - 2));
        out.append(text.substr(pos, open - pos));
        if (loc) {
            out += loc->file == loop_file ? std::format("line {}", loc->line)
                                          : std::format("{}:{}", base_name(loc->file), loc->line);
        } else {
            out.append(text.substr(open, close + 2 - open));
        }
        pos = close + 2;
    }
    out.append(text.substr(pos));
    return out;
}

struct Frame {
    Location loc;
    bool skip = false;        // remainder / peeled loop
    bool in_summary = false;  // inside "--- begin ... summary ---"
    std::optional<RemarkKind> verdict;
    std::string reason;
    std::optional<int> vector_width;
    std::vector<std::string> details;
};

constexpr std::string_view kLoopBegin = "LOOP BEGIN at ";
constexpr std::string_view kFunction = "Begin optimization report for: ";
constexpr std::string_view kRemark = "remark #";

}  // namespace

std::vector<RawRemark> parse_optrpt(std::string_view text) {
    std::vector<RawRemark> out;
    std::vector<Frame> stack;
    std::string function;

    const auto emit = [&](Frame& f) {
        if (f.skip || !f.verdict) return;
        RawRemark r;
        r.kind = *f.verdict;
        r.pass = "loop-vectorize";
        r.file = f.loc.file;
        r.line = f.loc.line;
        r.column = f.loc.column;
        r.function = function;
        if (r.kind == RemarkKind::Passed) {
            r.name = "Vectorized";
            r.vector_width = f.vector_width;
            r.message = f.vector_width ? std::format("vectorized loop (vector length: {})", *f.vector_width)
                                       : std::string("vectorized loop");
            out.push_back(std::move(r));
            return;
        }
        r.name = "MissedDetails";
        r.message = std::move(f.reason);
        out.push_back(r);
        for (auto& d : f.details) {
            RawRemark a = r;
            a.kind = RemarkKind::Analysis;
            a.name = "Details";
            a.message = std::move(d);
            out.push_back(std::move(a));
        }
    };

    std::size_t pos = 0;
    while (pos < text.size()) {
        auto eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        const auto line = trim(text.substr(pos, eol - pos));
        pos = eol + 1;

        if (line.starts_with(kFunction)) {
            function = std::string(trim(line.substr(kFunction.size())));
            stack.clear();
            continue;
        }
        if (line.starts_with(kLoopBegin)) {
            Frame f;
            const auto loc = parse_location(line.substr(kLoopBegin.size()));
            if (loc && loc->line > 0) {
                f.loc = *loc;
            } else {
                f.skip = true;  // no usable location: "(0, 0)"
            }
            stack.push_back(std::move(f));
            continue;
        }
        if (stack.empty()) continue;
        Frame& f = stack.back();
        if (line == "LOOP END") {
            emit(f);
            stack.pop_back();
            continue;
        }
        if (line.starts_with('<')) {
            // <Remainder loop for vectorization>, <Peeled loop for vectorization>, ...
            if (line.find("Remainder") != std::string_view::npos ||
                line.find("Peeled") != std::string_view::npos) {
                f.skip = true;
            }
            continue;
        }
        if (!line.starts_with(kRemark)) continue;

        const auto colon = line.find(':');
        if (colon == std::string_view::npos) continue;
        const auto code = line.substr(kRemark.size(), colon - kRemark.size());
        const auto body = trim(line.substr(colon + 1));
        if (body.starts_with("--- begin")) {
            f.in_summary = true;
            continue;
        }
        if (body.starts_with("--- end")) {
            f.in_summary = false;
            continue;
        }
        if (f.in_summary) continue;

        if (body.find("LOOP WAS VECTORIZED") != std::string_view::npos) {
            f.verdict = RemarkKind::Passed;
        } else if (istarts_with(body, "loop was not vectorized")) {
            if (body.find("outer loop is not an auto-vectorization candidate") != std::string_view::npos) {
                continue;  // the inner loops carry their own verdicts
            }
            if (body.find("fall-back loop for multiversioning") != std::string_view::npos) {
                continue;  // <Multiversioned v2>: runs only when the runtime check fails
            }
            if (!f.verdict) {
                f.verdict = RemarkKind::Missed;
                f.reason = shorten_references(body, f.loc.file);
            }
        } else if (code == "15305") {
            // "vectorization support: vector length 16"
            const auto sp = body.rfind(' ');
            if (!f.vector_width && sp != std::string_view::npos) f.vector_width = to_int(body.substr(sp + 1));
        } else if (code.starts_with("15") || body.starts_with("Advice:")) {
            // Vectorizer diagnostics (dependences, advice). Loop transformation
            // notes such as "#25439: Loop unrolled ..." are left out.
            f.details.push_back(shorten_references(body, f.loc.file));
        }
    }
    return out;
}

}  // namespace simd_lens
