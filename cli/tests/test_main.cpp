// Dependency-free unit tests for simd_lens_core. Run via CTest.
#include <cstdio>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "simd_lens/aggregator.hpp"
#include "simd_lens/hash.hpp"
#include "simd_lens/path_normalizer.hpp"
#include "simd_lens/schema.hpp"
#include "simd_lens/yaml_parser.hpp"

using namespace simd_lens;

namespace {

int g_failures = 0;

void check(bool ok, std::string_view expr, const char* file, int line) {
    if (ok) return;
    ++g_failures;
    std::fputs(std::format("{}:{}: CHECK failed: {}\n", file, line, expr).c_str(), stderr);
}

#define CHECK(expr) check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define CHECK_EQ(a, b)                                                                     \
    do {                                                                                   \
        const auto& va_ = (a);                                                             \
        const auto& vb_ = (b);                                                             \
        if (!(va_ == vb_))                                                                 \
            check(false, std::format("{} == {}  ({} vs {})", #a, #b, va_, vb_), __FILE__, \
                  __LINE__);                                                               \
    } while (0)

std::vector<std::pair<const char*, std::function<void()>>>& registry() {
    static std::vector<std::pair<const char*, std::function<void()>>> r;
    return r;
}

struct Register {
    Register(const char* name, std::function<void()> fn) { registry().emplace_back(name, std::move(fn)); }
};

#define TEST(name)                                     \
    void name();                                       \
    const Register name##_registration(#name, name); \
    void name()

// Excerpt of a real Clang 23 record, plus quoting edge cases.
constexpr std::string_view kYaml = R"(--- !Missed
Pass:            gvn
Name:            LoadClobbered
DebugLoc:        { File: t.cpp, Line: 9, Column: 0 }
Function:        '?alias@@YAXPEAMPEBMPEBH_K@Z'
Args:
  - String:          'load of type '
  - ClobberedBy:     store
    DebugLoc:        { File: t.cpp, Line: 8, Column: 0 }
...
--- !Passed
Pass:            loop-vectorize
Name:            Vectorized
DebugLoc:        { File: 't.cpp', Line: 3, Column: 5 }
Function:        '?saxpy@@YAXPEIAMPEIBMM_K@Z'
Args:
  - String:          'vectorized '
  - String:          ''
  - String:          'loop (vectorization width: '
  - VectorizationFactor: '8'
  - String:          ', interleaved count: '
  - InterleaveCount: '4'
  - String:          ')'
...
--- !Analysis
Pass:            loop-vectorize
Name:            UnsupportedUncountableLoop
DebugLoc:        { File: t.cpp, Line: 7, Column: 0 }
Function:        '?alias@@YAXPEAMPEBMPEBH_K@Z'
Args:
  - String:          'loop not vectorized: '
  - String:          Cannot vectorize uncountable loop
...
--- !Analysis
Pass:            loop-vectorize
Name:            CantIdentifyArrayBounds
DebugLoc:        { File: t.cpp, Line: 8, Column: 0 }
Function:        '?alias@@YAXPEAMPEBMPEBH_K@Z'
Args:
  - String:          'loop not vectorized: '
  - String:          cannot identify array bounds
...
--- !Missed
Pass:            loop-vectorize
Name:            MissedDetails
DebugLoc:        { File: t.cpp, Line: 7, Column: 0 }
Function:        '?alias@@YAXPEAMPEBMPEBH_K@Z'
Args:
  - String:          loop not vectorized
...
--- !Missed
Pass:            slp-vectorizer
Name:            NotPossible
DebugLoc:        { File: 'C:\src\it''s, here.cpp', Line: 14, Column: 0 }
Function:        f
Args:
  - String:          "tab\there \u00e9"
  - String:          'multi
      line'
...
--- !Missed
Pass:            loop-vectorize
Name:            MissedDetails
DebugLoc:        { File: 'C:/code/simd-lens/samples/a, very long name/vector_bench.cpp',
                   Line: 53, Column: 0 }
Function:        '??$accumulate@UOpaque@@@@YAXPEIAUOpaque@@PEIBU0@_K@Z'
Args:
  - String:          loop not vectorized
...
--- !Passed
Pass:            loop-vectorize
Name:            NoLocation
Function:        g
Args:
  - String:          dropped
...
)";

TEST(yaml_parses_target_passes_only) {
    const auto r = parse_opt_yaml(kYaml);
    CHECK_EQ(r.size(), std::size_t{6});
    if (r.size() != 6) return;

    CHECK(r[0].kind == RemarkKind::Passed);
    CHECK_EQ(r[0].pass, std::string("loop-vectorize"));
    CHECK_EQ(r[0].file, std::string("t.cpp"));
    CHECK_EQ(r[0].line, 3);
    CHECK_EQ(r[0].column, 5);
    CHECK_EQ(r[0].message, std::string("vectorized loop (vectorization width: 8, interleaved count: 4)"));
    CHECK_EQ(r[0].vector_width.value_or(-1), 8);
    CHECK_EQ(r[0].interleave_count.value_or(-1), 4);

    CHECK(r[1].kind == RemarkKind::Analysis);
    CHECK_EQ(r[1].message, std::string("loop not vectorized: Cannot vectorize uncountable loop"));
    CHECK(r[3].kind == RemarkKind::Missed);
    CHECK_EQ(r[3].function, std::string("?alias@@YAXPEAMPEBMPEBH_K@Z"));

    CHECK_EQ(r[4].file, std::string("C:\\src\\it's, here.cpp"));
    CHECK_EQ(r[4].message, std::string("tab\there \xC3\xA9multi line"));

    // Wrapped flow map (LLVM folds long DebugLoc lines).
    CHECK_EQ(r[5].file, std::string("C:/code/simd-lens/samples/a, very long name/vector_bench.cpp"));
    CHECK_EQ(r[5].line, 53);
    CHECK_EQ(r[5].function, std::string("??$accumulate@UOpaque@@@@YAXPEIAUOpaque@@PEIBU0@_K@Z"));
}

TEST(yaml_handles_crlf) {
    std::string crlf;
    for (const char c : kYaml) {
        if (c == '\n') crlf += '\r';
        crlf += c;
    }
    CHECK_EQ(parse_opt_yaml(crlf).size(), std::size_t{6});
}

RawRemark make(RemarkKind kind, std::string pass, int line, std::string msg,
               std::string function = "f", std::string file = "a.cpp") {
    RawRemark r;
    r.kind = kind;
    r.pass = std::move(pass);
    r.line = line;
    r.message = std::move(msg);
    r.function = std::move(function);
    r.file = std::move(file);
    return r;
}

TEST(aggregate_attaches_analysis) {
    const auto LV = "loop-vectorize";
    std::vector<RawRemark> in = {
        make(RemarkKind::Analysis, LV, 7, "same line"),
        make(RemarkKind::Analysis, LV, 9, "inside loop body"),
        make(RemarkKind::Analysis, LV, 2, "before loop, nearest"),
        make(RemarkKind::Analysis, LV, 9, "other function", "g"),
        make(RemarkKind::Analysis, "slp-vectorizer", 7, "other pass"),
        make(RemarkKind::Missed, LV, 7, "loop not vectorized"),
        make(RemarkKind::Missed, LV, 20, "far loop"),
    };
    const auto out = aggregate(in);
    CHECK_EQ(out.size(), std::size_t{1});
    const auto& list = out.at("a.cpp");
    CHECK_EQ(list.size(), std::size_t{2});
    const std::vector<std::string> expected = {"loop not vectorized", "same line", "inside loop body",
                                               "before loop, nearest"};
    CHECK(list[0].messages == expected);
    CHECK(list[0].status == Status::Missed);
    CHECK(!list[0].vector_width.has_value());
    CHECK(list[1].messages == std::vector<std::string>{"far loop"});
}

TEST(aggregate_partial_and_pass_separation) {
    auto v8 = make(RemarkKind::Passed, "loop-vectorize", 5, "vectorized loop");
    v8.vector_width = 8;
    v8.interleave_count = 2;
    auto v4 = v8;
    v4.vector_width = 4;
    v4.interleave_count = 4;
    std::vector<RawRemark> in = {
        v8,
        v4,
        make(RemarkKind::Missed, "loop-vectorize", 5, "loop not vectorized"),
        make(RemarkKind::Missed, "loop-vectorize", 5, "loop not vectorized"),
        make(RemarkKind::Missed, "slp-vectorizer", 5, "Cannot SLP vectorize list"),
        make(RemarkKind::Passed, "slp-vectorizer", 9, "SLP vectorized"),
    };
    in.back().vector_width = 2;  // must be dropped for SLP
    const auto out = aggregate(in);
    const auto& list = out.at("a.cpp");
    CHECK_EQ(list.size(), std::size_t{3});
    if (list.size() != 3) return;
    CHECK_EQ(list[0].pass, std::string("loop-vectorize"));
    CHECK(list[0].status == Status::Partial);
    CHECK_EQ(list[0].vectorized_instances, 2);
    CHECK_EQ(list[0].missed_instances, 2);
    CHECK_EQ(list[0].vector_width.value_or(-1), 8);
    CHECK_EQ(list[0].interleave_count.value_or(-1), 4);
    CHECK_EQ(list[0].messages.size(), std::size_t{2});
    CHECK_EQ(list[1].pass, std::string("slp-vectorizer"));
    CHECK(list[1].status == Status::Missed);
    CHECK(list[2].status == Status::Vectorized);
    CHECK(!list[2].vector_width.has_value());
}

TEST(path_host_form) {
    CHECK_EQ(path::to_host_form("/mnt/c/code/x.cpp", true), std::string("C:/code/x.cpp"));
    CHECK_EQ(path::to_host_form("/mnt/d", true), std::string("D:/"));
    CHECK_EQ(path::to_host_form("c:\\code\\x.cpp", true), std::string("C:/code/x.cpp"));
    CHECK_EQ(path::to_host_form("/mnt/data/x", true), std::string("/mnt/data/x"));
    CHECK_EQ(path::to_host_form("C:\\code\\x.cpp", false), std::string("/mnt/c/code/x.cpp"));
    CHECK_EQ(path::to_host_form("/home/u/x.cpp", false), std::string("/home/u/x.cpp"));
}

TEST(path_lexically_normal) {
    CHECK_EQ(path::lexically_normal("/a/./b//../c"), std::string("/a/c"));
    CHECK_EQ(path::lexically_normal("c:/a/../../b"), std::string("C:/b"));
    CHECK_EQ(path::lexically_normal("../a/./b/.."), std::string("../a"));
    CHECK_EQ(path::lexically_normal("a/.."), std::string("."));
    CHECK_EQ(path::join("/w/build", "../src/x.cpp"), std::string("/w/src/x.cpp"));
}

TEST(path_relative_to) {
    CHECK_EQ(path::relative_to("C:/Code/Repo/src/x.cpp", "c:/code/repo", true).value_or("-"),
             std::string("src/x.cpp"));
    CHECK(!path::relative_to("C:/Code/Repo/src/x.cpp", "c:/code/repo", false));
    CHECK(!path::relative_to("/w/repo2/x.cpp", "/w/repo", false));
    CHECK_EQ(path::relative_to("/w/repo/x.cpp", "/w/repo/", false).value_or("-"), std::string("x.cpp"));
    CHECK_EQ(path::relative_to("/x.cpp", "/", false).value_or("-"), std::string("x.cpp"));
}

TEST(hash_fnv1a32) {
    CHECK_EQ(fnv1a32(""), 0x811C9DC5u);
    CHECK_EQ(fnv1a32("a"), 0xE40C292Cu);
    CHECK_EQ(fnv1a32("foobar"), 0xBF9CF968u);
    CHECK_EQ(source_hash("a"), std::string("fnv1a32:e40c292c"));
    CHECK_EQ(source_hash("\xEF\xBB\xBF" "a"), std::string("fnv1a32:e40c292c"));
}

TEST(json_output) {
    Report rep;
    rep.generated_at = "2026-12-15T00:00:00Z";
    rep.workspace_root = "C:/w";
    Remark r;
    r.line = 3;
    r.status = Status::Partial;
    r.pass = "loop-vectorize";
    r.vector_width = 8;
    r.messages = {"say \"hi\"\\"};
    rep.files["src/a.cpp"] = FileEntry{std::string("fnv1a32:00000000"), {r}};
    const std::string j = to_json(rep);
    CHECK(j.contains("\"version\": 1"));
    CHECK(j.contains("\"vtune_available\": false"));
    CHECK(j.contains("\"src/a.cpp\": {"));
    CHECK(j.contains("\"status\": \"partial\""));
    CHECK(j.contains("\"vector_width\": 8"));
    CHECK(j.contains("\"interleave_count\": null"));
    CHECK(j.contains("\"end_line\": null"));
    CHECK(j.contains("\"say \\\"hi\\\"\\\\\""));
    CHECK(j.contains("\"vtune\": null"));
    CHECK(!j.contains("severity"));

    Report empty;
    CHECK(to_json(empty).contains("\"files\": {}"));
}

}  // namespace

int main() {
    for (const auto& [name, fn] : registry()) {
        const int before = g_failures;
        fn();
        std::printf("[%s] %s\n", g_failures == before ? " OK " : "FAIL", name);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
