// Dependency-free unit tests for simd_lens_core. Run via CTest.
#include <cstdio>
#include <format>
#include <fstream>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "simd_lens/aggregator.hpp"
#include "simd_lens/hash.hpp"
#include "simd_lens/loop_scanner.hpp"
#include "simd_lens/optrpt_parser.hpp"
#include "simd_lens/path_normalizer.hpp"
#include "simd_lens/perf_parser.hpp"
#include "simd_lens/profile_join.hpp"
#include "simd_lens/schema.hpp"
#include "simd_lens/vtune_parser.hpp"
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
// Computed doubles: compilers may contract or reorder (icx defaults to fast FP).
#define CHECK_NEAR(a, b)                                                                     \
    do {                                                                                     \
        const double va_ = (a);                                                              \
        const double vb_ = (b);                                                              \
        if (!(va_ - vb_ < 1e-9 && vb_ - va_ < 1e-9))                                         \
            check(false, std::format("{} ~= {}  ({} vs {})", #a, #b, va_, vb_), __FILE__,   \
                  __LINE__);                                                                 \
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

TEST(yaml_canonicalizes_intel_slp) {
    constexpr std::string_view y = R"(--- !Passed
Pass:            intel-slp-vectorizer
Name:            StoresVectorized
DebugLoc:        { File: 'samples\vector_bench.cpp', Line: 61, Column: 0 }
Function:        '?scale4@@YAXPEIANPEIBN1@Z'
Args:
  - String:          'Stores SLP vectorized with cost '
  - Cost:            '-12'
...
)";
    const auto r = parse_opt_yaml(y);
    CHECK_EQ(r.size(), std::size_t{1});
    if (r.size() != 1) return;
    CHECK_EQ(r[0].pass, std::string("slp-vectorizer"));
    CHECK_EQ(r[0].message, std::string("Stores SLP vectorized with cost -12"));
}

// Excerpt of a real icx 2026.2 -qopt-report=3 report (trailing spaces kept).
constexpr std::string_view kOptrpt = R"(Begin optimization report for: void __cdecl saxpy(float *__restrict, float const *__restrict, float, unsigned __int64)

LOOP BEGIN at C:\code\x (y)\v.cpp (11, 0)
    remark #15300: LOOP WAS VECTORIZED
    remark #15305: vectorization support: vector length 16
    remark #15389: vectorization support: unmasked unaligned unit stride load: [ C:\code\x (y)\v.cpp (12, 0) ] 
    remark #15475: --- begin vector loop cost summary ---
    remark #15476: scalar cost: 7.000000 
    remark #15488: --- end vector loop cost summary ---
LOOP END

LOOP BEGIN at C:\code\x (y)\v.cpp (11, 0)
<Remainder loop for vectorization>
    remark #15439: remainder loop was vectorized (unmasked)
LOOP END
=================================================================

Begin optimization report for: main

LOOP BEGIN at C:\code\x (y)\v.cpp (77, 0)
    remark #15541: loop was not vectorized: outer loop is not an auto-vectorization candidate.

    LOOP BEGIN at C:\code\x (y)\v.cpp (18, 0)
        remark #25238: Advice: Runtime dependence checking cannot be applied.
        remark #15344: Loop was not vectorized: vector dependence prevents vectorization
        remark #15346: vector dependence: assumed FLOW dependence between [ C:\code\x (y)\v.cpp (19, 0) ] and [ C:\inc\h.hpp (5, 2) ] 
        remark #25439: Loop unrolled with remainder by 4
    LOOP END

    LOOP BEGIN at C:\code\x (y)\v.cpp (26, 0)
    <Peeled loop for vectorization>
        remark #15344: Loop was not vectorized: peeled
    LOOP END
LOOP END

LOOP BEGIN at C:\code\x (y)\v.cpp (35, 0)
LOOP END

LOOP BEGIN at C:\code\x (y)\v.cpp (40, 0)
<Multiversioned v1>
    remark #15300: LOOP WAS VECTORIZED
LOOP END

LOOP BEGIN at C:\code\x (y)\v.cpp (40, 0)
<Multiversioned v2>
    remark #15615: Loop was not vectorized: not vectorizable due to data dependence, fall-back loop for multiversioning
LOOP END

LOOP BEGIN at C:\code\x (y)\v.cpp (0, 0)
    remark #15300: LOOP WAS VECTORIZED
LOOP END
=================================================================
)";

TEST(optrpt_parsing) {
    const auto r = parse_optrpt(kOptrpt);
    CHECK_EQ(r.size(), std::size_t{5});
    if (r.size() != 5) return;

    CHECK(r[0].kind == RemarkKind::Passed);
    CHECK_EQ(r[0].pass, std::string("loop-vectorize"));
    CHECK_EQ(r[0].file, std::string("C:\\code\\x (y)\\v.cpp"));
    CHECK_EQ(r[0].line, 11);
    CHECK_EQ(r[0].vector_width.value_or(-1), 16);
    CHECK_EQ(r[0].message, std::string("vectorized loop (vector length: 16)"));
    CHECK(r[0].function.starts_with("void __cdecl saxpy("));

    // Nested loop inside main; the outer loop's 15541 verdict is ignored.
    CHECK(r[1].kind == RemarkKind::Missed);
    CHECK_EQ(r[1].line, 18);
    CHECK_EQ(r[1].function, std::string("main"));
    CHECK_EQ(r[1].message, std::string("Loop was not vectorized: vector dependence prevents vectorization"));
    CHECK(r[2].kind == RemarkKind::Analysis);
    CHECK_EQ(r[2].message, std::string("Advice: Runtime dependence checking cannot be applied."));
    CHECK(r[3].kind == RemarkKind::Analysis);
    CHECK_EQ(r[3].message,
             std::string("vector dependence: assumed FLOW dependence between line 19 and h.hpp:5"));

    // Multiversioning: only v1's verdict counts; the line-0 loop is dropped.
    CHECK(r[4].kind == RemarkKind::Passed);
    CHECK_EQ(r[4].line, 40);
    CHECK_EQ(r[4].message, std::string("vectorized loop"));

    // Through the aggregator: details attach to the missed loop.
    auto remarks = r;
    const auto files = aggregate(remarks);
    const auto& list = files.begin()->second;
    CHECK_EQ(list.size(), std::size_t{3});
    if (list.size() != 3) return;
    CHECK(list[2].status == Status::Vectorized);
    CHECK(list[1].status == Status::Missed);
    CHECK_EQ(list[1].messages.size(), std::size_t{3});
    CHECK(list[0].status == Status::Vectorized);
    CHECK_EQ(list[0].vector_width.value_or(-1), 16);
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

// Clang 22 reports an early-exit loop with an !Analysis on its header and no
// !Missed. It must not explain another loop above it in the same function.
TEST(aggregate_header_analysis_stays_on_its_loop) {
    const auto LV = "loop-vectorize";
    const auto header = [&](int line, std::string msg, std::string function = "f") {
        auto r = make(RemarkKind::Analysis, LV, line, std::move(msg), std::move(function));
        r.at_loop_header = true;
        return r;
    };
    auto missed18 = make(RemarkKind::Missed, LV, 18, "loop not vectorized", "main");
    missed18.at_loop_header = true;
    auto passed40 = make(RemarkKind::Passed, LV, 40, "vectorized loop");
    passed40.at_loop_header = true;
    std::vector<RawRemark> in = {
        missed18,
        header(18, "cannot identify array bounds", "main"),
        header(26, "potentially faulting load"),
        header(26, "potentially faulting load", "main"),
        header(26, "second reason", "main"),
        passed40,
        header(40, "interleaving not beneficial"),
    };
    const auto out = aggregate(in);
    const auto& list = out.at("a.cpp");
    CHECK_EQ(list.size(), std::size_t{3});
    CHECK(list[0].messages == (std::vector<std::string>{"loop not vectorized", "cannot identify array bounds"}));
    CHECK_EQ(list[1].line, 26);
    CHECK(list[1].status == Status::Missed);
    CHECK_EQ(list[1].missed_instances, 2);
    CHECK(list[1].messages == (std::vector<std::string>{"potentially faulting load", "second reason"}));
    CHECK(list[2].status == Status::Vectorized);
    CHECK(list[2].messages == std::vector<std::string>{"vectorized loop"});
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

// Clang 23 writes DebugLoc paths relative to the common ancestor of the
// compile directory and the source: "src/a.cpp" for <dir>/build and <dir>/src.
TEST(path_resolver_sibling_build_dir) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root = fs::temp_directory_path(ec) / "simd-lens-test-sibling";
    fs::remove_all(root, ec);
    fs::create_directories(root / "src" / "sub", ec);
    fs::create_directories(root / "build" / "CMakeFiles", ec);
    CHECK(std::ofstream(root / "src" / "sub" / "a.cpp").good());

    PathResolver resolver(path::from_fs(root / "src"), path::from_fs(root / "build"));
    const std::string yaml_dir = path::from_fs(root / "build" / "CMakeFiles");
    CHECK_EQ(resolver.workspace_key(resolver.resolve("src/sub/a.cpp", yaml_dir)).value_or("-"),
             std::string("sub/a.cpp"));
    // The in-source form (relative to the workspace) still resolves.
    CHECK_EQ(resolver.workspace_key(resolver.resolve("sub/a.cpp", yaml_dir)).value_or("-"),
             std::string("sub/a.cpp"));
    CHECK(!resolver.workspace_key(resolver.resolve("src/sub/missing.cpp", yaml_dir)));
    fs::remove_all(root, ec);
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
    CHECK(j.contains("\"version\": 2"));
    CHECK(j.contains("\"profile_source\": null"));
    CHECK(j.contains("\"src/a.cpp\": {"));
    CHECK(j.contains("\"status\": \"partial\""));
    CHECK(j.contains("\"vector_width\": 8"));
    CHECK(j.contains("\"interleave_count\": null"));
    CHECK(j.contains("\"end_line\": null"));
    CHECK(j.contains("\"say \\\"hi\\\"\\\\\""));
    CHECK(j.contains("\"profile\": null"));
    CHECK(!j.contains("vtune"));
    CHECK(!j.contains("severity"));

    Report empty;
    CHECK(to_json(empty).contains("\"files\": {}"));
}

// Lines are numbered in the comments on the right.
constexpr std::string_view kLoopSource = R"SRC(#include <x>
void f(int* a, int n) {                         // 2
    for (int i = 0; i < n; ++i) {               // 3
        a[i] = "}{" [0] + '}';                  // 4  literals ignored
        /* } */ // }                            // 5  comments ignored
    }                                           // 6
    for (int i = 0; i < n; ++i)                 // 7
        a[i] = [&] { return i; }();             // 8  single statement with braces
    while (n > 0)                               // 9
        if (a[n])                               // 10
            --n;                                // 11
        else                                    // 12
            for (;;) break;                     // 13
    do {                                        // 14
        --n;                                    // 15
    } while (n > 0);                            // 16
    for (auto x : R"x(
      )" } )x") {}                              // 18 raw string ignored
#define LOOP for (;;) {
    for (int i = 0; i < 1'000; ++i) a[i] = 0;   // 20 digit separator
    if (n) { --n; }                             // 21
    while (n > 0) { --n; }                      // 22 "} while" that is not a do-while
    do --n; while (n > 0);                      // 23 do-while without braces
    for (int i = 0; i < n; ++i                  // 24 unbalanced
}
)SRC";

TEST(loop_scanner_ranges) {
    const LoopScanner s(kLoopSource);
    CHECK_EQ(s.loop_end_line(3).value_or(-1), 6);
    CHECK_EQ(s.loop_end_line(7).value_or(-1), 8);
    CHECK_EQ(s.loop_end_line(9).value_or(-1), 13);
    CHECK_EQ(s.loop_end_line(13).value_or(-1), 13);
    CHECK_EQ(s.loop_end_line(14).value_or(-1), 16);
    CHECK(!s.loop_end_line(16).has_value());  // "} while" closes the do loop
    CHECK_EQ(s.loop_end_line(17).value_or(-1), 18);
    CHECK(!s.loop_end_line(19).has_value());  // inside #define
    CHECK_EQ(s.loop_end_line(20).value_or(-1), 20);
    CHECK_EQ(s.loop_end_line(22).value_or(-1), 22);
    CHECK_EQ(s.loop_end_line(23).value_or(-1), 23);
    CHECK(!s.loop_end_line(24).has_value());
    CHECK(!s.loop_end_line(2).has_value());  // no loop keyword

    // Lines inside a loop body map to the innermost enclosing loop.
    CHECK_EQ(s.enclosing_loop_line(4).value_or(-1), 3);
    CHECK_EQ(s.enclosing_loop_line(6).value_or(-1), 3);
    CHECK_EQ(s.enclosing_loop_line(8).value_or(-1), 7);
    CHECK_EQ(s.enclosing_loop_line(11).value_or(-1), 9);
    CHECK_EQ(s.enclosing_loop_line(15).value_or(-1), 14);
    CHECK_EQ(s.enclosing_loop_line(16).value_or(-1), 14);  // "} while" of the do loop
    CHECK(!s.enclosing_loop_line(2).has_value());
    CHECK(!s.enclosing_loop_line(3).has_value());  // a header is not inside itself
}

TEST(vtune_csv_parsing) {
    const std::string_view csv =
        "\xEF\xBB\xBF" "Source Line,Source File,CPU Time,CPU Time:Effective Time,CPI Rate,Module\r\n"
        "12,vector_bench.cpp,1.5,1.5,0.5,vector_bench.exe\r\n"
        "13,\"dir, with comma/vector_bench.cpp\",0.5,0.5,,vector_bench.exe\r\n"
        "[Unknown],[Unknown],2.0,2.0,1.0,ntdll.dll\r\n"
        "\r\n";
    const auto r = parse_vtune_csv(csv);
    CHECK(r.table.has_value());
    if (!r.table) return;
    CHECK_EQ(r.table->rows.size(), std::size_t{2});
    CHECK_EQ(r.table->total_weight, 4.0);
    CHECK_EQ(r.table->source, std::string("vtune"));
    CHECK_EQ(r.table->rows[0].source_line, 12);
    CHECK_EQ(r.table->rows[0].cpi_rate.value_or(-1), 0.5);
    CHECK_EQ(r.table->rows[1].source_file, std::string("dir, with comma/vector_bench.cpp"));
    CHECK(!r.table->rows[1].cpi_rate.has_value());

    const auto tabs = parse_vtune_csv("Source File\tSource Line\tCPU Time\na.cpp\t3\t0.25\n");
    CHECK(tabs.table && tabs.table->rows.size() == 1 && !tabs.table->rows[0].cpi_rate);

    const auto bad = parse_vtune_csv("Function,CPU Time\nf,1\n");
    CHECK(!bad.table);
    CHECK(bad.error.contains("Source File"));
}

// Hardware event-based sampling. The first header is the start of a real
// VTune 2025.8 report (Microarchitecture Exploration result shipped with
// VTune, hybrid CPU): "CPI Rate" is followed by per-core-type columns.
TEST(vtune_csv_hardware_sampling_cpi) {
    const auto ue = parse_vtune_csv(
        "Source File,Source Line,CPU Time,Clockticks,Clockticks:Performance-core (P-core),"
        "Clockticks:Efficient-core (E-core),Instructions Retired,Instructions Retired:Performance-core (P-core),"
        "Instructions Retired:Efficient-core (E-core),CPI Rate,CPI Rate:Performance-core (P-core),"
        "CPI Rate:Efficient-core (E-core),Average CPU Frequency\n"
        "multiply.c,50,204.465880,403692000000,151860000000,251832000000,258312000000,141756000000,"
        "116556000000,1.562808,1.071277,2.160609,1974373424.718311\n");
    CHECK(ue.table && ue.table->rows.size() == 1);
    if (ue.table) {
        CHECK_EQ(ue.table->rows[0].cpu_time_sec.value_or(-1), 204.46588);
        CHECK_EQ(ue.table->rows[0].cpi_rate.value_or(-1), 1.562808);
    }
    // Hotspots with -knob sampling-mode=hw (real VTune 2025.8 output for
    // samples/vector_bench.cpp): CPI is nested under Microarchitecture Usage,
    // and empty for a line without retired instructions.
    const auto hs = parse_vtune_csv(
        "Source File,Source Line,CPU Time,CPU Time:Effective Time,CPU Time:Spin Time,CPU Time:Overhead Time,"
        "Instructions Retired,Microarchitecture Usage(%),Microarchitecture Usage:Microarchitecture Usage(%),"
        "Microarchitecture Usage:CPI Rate\n"
        "vector_bench.cpp,19,0.260022,0.260022,0.0,0.0,876208000,10.4,10.4,1.491848\n"
        "vector,690,0.002000,0.002000,0.0,0.0,0,0.0,0.0,\n");
    CHECK(hs.table && hs.table->rows.size() == 2);
    if (hs.table) {
        CHECK_EQ(hs.table->rows[0].cpi_rate.value_or(-1), 1.491848);
        CHECK(!hs.table->rows[1].cpi_rate.has_value());
    }
}

TEST(profile_join_sums_loop_range) {
    std::map<std::string, FileEntry> files;
    Remark loop;
    loop.line = 10;
    loop.end_line = 12;
    loop.pass = "loop-vectorize";
    Remark slp;
    slp.line = 20;
    slp.pass = "slp-vectorizer";
    Remark cold;
    cold.line = 30;
    files["src/a.cpp"].remarks = {loop, slp, cold};
    files["lib/b.cpp"].remarks = {loop};
    files["other/b.cpp"].remarks = {loop};

    const auto row = [](std::string file, int line, double sec, std::optional<double> cpi) {
        return ProfileRow{std::move(file), line, sec, sec, std::nullopt, cpi};
    };
    ProfileTable t;
    t.source = "vtune";
    t.total_weight = 10.0;
    t.rows = {
        row("a.cpp", 10, 1.0, 1.0),  // header line
        row("a.cpp", 11, 3.0, 0.5),  // body
        row("a.cpp", 13, 9.0, 2.0),  // after the loop
        row("a.cpp", 20, 0.5, std::nullopt),
        row("b.cpp", 11, 1.0, 1.0),      // ambiguous: lib/b.cpp and other/b.cpp
        row("lib/b.cpp", 11, 2.0, 1.0),  // suffix disambiguates
        row("C:\\w\\src\\a.cpp", 12, 1.0, 1.0),  // absolute
        row("gone.cpp", 1, 1.0, 1.0),
    };
    const auto host = [](std::string_view p) { return path::to_host_form(p, kWindowsHost); };
    const std::map<std::string, std::string> key_to_abs = {{"src/a.cpp", host("C:/w/src/a.cpp")},
                                                           {"lib/b.cpp", host("C:/w/lib/b.cpp")},
                                                           {"other/b.cpp", host("C:/w/other/b.cpp")}};
    FileMatcher matcher(key_to_abs, [](std::string_view p) { return path::lexically_normal(p); }, true);
    const auto st = attach_profile(t, files, matcher);
    CHECK_EQ(st.matched_rows, std::size_t{6});
    CHECK_EQ(st.ambiguous_rows, std::size_t{1});
    CHECK_EQ(st.unmatched_rows, std::size_t{1});

    const auto& a = files["src/a.cpp"].remarks;
    CHECK(a[0].profile.has_value());
    if (a[0].profile) {
        CHECK_NEAR(a[0].profile->cpu_time_sec.value_or(-1), 5.0);       // lines 10-12: 1 + 3 + 1
        CHECK_NEAR(a[0].profile->cpu_time_percent, 50.0);  // of the 10 s total
        CHECK_NEAR(a[0].profile->cpi_rate.value_or(-1), 0.7);  // (1*1 + 0.5*3 + 1*1) / 5
    }
    CHECK(a[1].profile && a[1].profile->cpu_time_sec == 0.5 && !a[1].profile->samples && !a[1].profile->cpi_rate);
    CHECK(!a[2].profile.has_value());
    CHECK(files["lib/b.cpp"].remarks[0].profile && files["lib/b.cpp"].remarks[0].profile->cpu_time_sec == 2.0);
    CHECK(!files["other/b.cpp"].remarks[0].profile.has_value());
}

TEST(perf_report_parsing) {
    // Shape of `perf report --stdio --no-children --sort srcline -F overhead,sample,srcline`.
    const std::string_view text =
        "# To display the perf.data header info, please use --header/--header-only options.\n"
        "#\n"
        "# Samples: 10K of event 'cpu-clock:ppp'\n"
        "#\n"
        "# Overhead       Samples  Source:Line\n"
        "# ........  ............  ...........\n"
        "#\n"
        "    49.10%          4910  vector_bench.cpp:19\n"
        "    20.00%          2000  /home/u/simd lens/samples/vector_bench.cpp:12 (discriminator 2)\n"
        "    30.00%          3000  ??:0\n"
        "     0.90%            90  [unknown]\n"
        "\n";
    const auto r = parse_perf_report(text);
    CHECK(r.table.has_value());
    if (!r.table) return;
    CHECK_EQ(r.table->source, std::string("perf"));
    CHECK_EQ(r.table->total_weight, 10000.0);
    CHECK_EQ(r.table->rows.size(), std::size_t{2});
    if (r.table->rows.size() != 2) return;
    CHECK_EQ(r.table->rows[0].source_file, std::string("vector_bench.cpp"));
    CHECK_EQ(r.table->rows[0].source_line, 19);
    CHECK_EQ(r.table->rows[0].samples.value_or(-1), 4910LL);
    CHECK(!r.table->rows[0].cpu_time_sec.has_value());
    CHECK_EQ(r.table->rows[1].source_file, std::string("/home/u/simd lens/samples/vector_bench.cpp"));
    CHECK_EQ(r.table->rows[1].source_line, 12);

    // Without the samples column, rows are weighted by overhead.
    const auto o = parse_perf_report("  60.00%  a.cpp:3\n  40.00%  b.cpp:4\n");
    CHECK(o.table && o.table->total_weight == 100.0 && o.table->rows.size() == 2 &&
          !o.table->rows[0].samples);

    CHECK(!parse_perf_report("# only comments\n").table);
    CHECK_EQ(r.table->unresolved_rows, std::size_t{2});  // ??:0 and [unknown]

    // perf could not resolve source lines (symbol+offset): parsed, but no rows.
    const auto sym = parse_perf_report("     0.29%             1  main+1056\n     0.58%             2  main+1065\n");
    CHECK(sym.table && sym.table->rows.empty() && sym.table->unresolved_rows == 2);

    // Join: perf gives a share and samples, no seconds.
    std::map<std::string, FileEntry> files;
    Remark loop;
    loop.line = 18;
    loop.end_line = 20;
    files["samples/vector_bench.cpp"].remarks = {loop};
    FileMatcher matcher({{"samples/vector_bench.cpp", "/home/u/simd lens/samples/vector_bench.cpp"}},
                        [](std::string_view p) { return std::string(p); }, false);
    attach_profile(*r.table, files, matcher);
    const auto& p = files["samples/vector_bench.cpp"].remarks[0].profile;
    CHECK(p.has_value());
    if (!p) return;
    CHECK_EQ(p->cpu_time_percent, 49.1);
    CHECK_EQ(p->samples.value_or(-1), 4910LL);
    CHECK(!p->cpu_time_sec && !p->cpi_rate);
}

// Shape of `vtune -report top-down -loop-mode=loop-and-function -show-as=values
// -column="CPU Time:Total" -column="Source File" -format=csv` (VTune 2025.8),
// plus a recursive frame and a loop called from two places.
constexpr std::string_view kVtuneLoops =
    "Function Stack,CPU Time:Total,CPU Time:Self,Source File\r\n"
    "Total,1.0,0.0,[Unknown]\r\n"
    " RtlUserThreadStart,1.0,0.0,[Unknown]\r\n"
    "  main,1.0,0.0,vector_bench.cpp\r\n"
    "   [Loop at line 76 in main],0.9,0.0,vector_bench.cpp\r\n"
    "    accumulate,0.3,0.0,vector_bench.cpp\r\n"
    "     [Loop at line 52 in accumulate],0.3,0.0,vector_bench.cpp\r\n"
    "      operator+=,0.3,0.3,vector_bench.cpp\r\n"
    "       [Loop at line 53 in accumulate],0.1,0.1,vector_bench.cpp\r\n"  // recursion into the same entry
    "    \"walk<std::vector<int, std::allocator<int> > >\",0.4,0.0,tree.hpp\r\n"
    "     [Loop at line 7 in walk],0.4,0.2,tree.hpp\r\n"
    "      [Loop at line 9 in walk],0.2,0.2,tree.hpp\r\n"
    "   [Loop@0x140001e50 in main],0.05,0.05,vector_bench.cpp\r\n"
    "   accumulate,0.1,0.0,vector_bench.cpp\r\n"
    "    [Loop at line 52 in accumulate],0.1,0.1,vector_bench.cpp\r\n";  // second caller

TEST(vtune_loops_parsing) {
    const auto r = parse_vtune_loops_csv(kVtuneLoops);
    CHECK(r.table.has_value());
    if (!r.table) return;
    CHECK_EQ(r.table->total_sec, 1.0);
    const auto& l = r.table->loops;
    CHECK_EQ(l.size(), std::size_t{6});  // "[Loop@0x...]" has no line
    if (l.size() != 6) return;
    CHECK(l[0].line == 76 && l[0].parent == -1);
    CHECK(l[1].line == 52 && l[1].parent == 0 && l[1].total_sec == 0.3);
    CHECK(l[2].line == 53 && l[2].parent == 1);  // through the operator+= frame
    CHECK(l[3].source_file == "tree.hpp" && l[3].parent == 0);
    CHECK(l[4].line == 9 && l[4].parent == 3);
    CHECK(l[5].line == 52 && l[5].parent == -1);

    CHECK(!parse_vtune_loops_csv("Source File,Source Line,CPU Time\na.cpp,1,1\n").table);
}

TEST(vtune_loops_join) {
    const auto r = parse_vtune_loops_csv(kVtuneLoops);
    CHECK(r.table.has_value());
    if (!r.table) return;
    const auto make = [](int line, std::optional<int> end, std::string pass) {
        Remark x;
        x.line = line;
        x.end_line = end;
        x.pass = std::move(pass);
        return x;
    };
    std::map<std::string, FileEntry> files;
    files["samples/vector_bench.cpp"].remarks = {
        make(52, 54, "loop-vectorize"),  // gets lines 52 and 53
        make(53, std::nullopt, "slp-vectorizer"),
        make(72, 72, "loop-vectorize"),  // no frame
    };
    ProfileStats self;
    self.cpu_time_sec = 0.0;
    self.cpi_rate = 1.5;
    files["samples/vector_bench.cpp"].remarks[0].profile = self;
    files["samples/vector_bench.cpp"].remarks[2].profile = self;
    files["include/tree.hpp"].remarks = {make(7, 12, "loop-vectorize"), make(9, 10, "loop-vectorize")};
    FileMatcher matcher({{"samples/vector_bench.cpp", "C:/w/samples/vector_bench.cpp"},
                         {"include/tree.hpp", "C:/w/include/tree.hpp"}},
                        [](std::string_view p) { return std::string(p); }, true);
    const auto st = attach_loop_totals(*r.table, files, matcher);
    CHECK_EQ(st.matched_loops, std::size_t{5});
    CHECK_EQ(st.unmatched_loops, std::size_t{1});  // line 76

    const auto& vb = files["samples/vector_bench.cpp"].remarks;
    CHECK(vb[0].profile.has_value());
    if (vb[0].profile) {
        // 0.3 + 0.1 from the second caller; the recursive 0.1 is inside the 0.3.
        CHECK_NEAR(vb[0].profile->cpu_time_sec.value_or(-1), 0.4);
        CHECK_NEAR(vb[0].profile->cpu_time_percent, 40.0);
        CHECK(vb[0].profile->includes_callees);
        CHECK_EQ(vb[0].profile->cpi_rate.value_or(-1), 1.5);  // kept from the line profile
    }
    CHECK(!vb[1].profile.has_value());  // SLP entries keep the line profile
    CHECK(vb[2].profile && !vb[2].profile->includes_callees);
    const auto& tr = files["include/tree.hpp"].remarks;
    CHECK(tr[0].profile && tr[0].profile->cpu_time_percent == 40.0);  // outer includes inner
    CHECK(tr[1].profile && tr[1].profile->cpu_time_percent == 20.0);

    Report rep;
    rep.files = files;
    CHECK(to_json(rep).contains("\"includes_callees\": true"));
}

// Shape of `perf script -F ip,sym,srcline` with --call-graph dwarf (perf 7.3.9),
// plus a header line, a recursive stack and a leaf without a source line.
constexpr std::string_view kPerfScript =
    "\t    613b804314c0 operator+=(Opaque&, Opaque const&)\n"
    "  vector_bench.cpp:45\n"
    "\t    613b80431e8f main\n"
    "  vector_bench.cpp:53\n"
    "\t    613b80431e8f main\n"
    "  vector_bench.cpp:82\n"
    "\t    7d948aa27d4d [unknown]\n"
    "  libc.so.6[27d4d]\n"
    "\t    613b804310b4 _start\n"
    "  ??:0\n"
    "\n"
    "\t    62e5a80d1a8b scatter_add\n"
    "  vector_bench.cpp:19 (inlined)\n"
    "\t    62e5a80d1a8b main\n"
    "  vector_bench.cpp:79\n"
    "\n"
    "vector_bench 1234 cpu-clock:\n"
    "\t    62e5a80d1a74 scatter_add\n"
    "  vector_bench.cpp:19 (inlined)\n"
    "\t    62e5a80d1a74 scatter_add\n"
    "  vector_bench.cpp:19\n"  // same line twice: counted once
    "\t    62e5a80d1a74 main\n"
    "  vector_bench.cpp:79\n"
    "\n"
    "\t    7d948aa27d4d memcpy\n"
    "  libc.so.6[27d4d]\n"
    "\t    62e5a80d1b99 main\n"
    "  vector_bench.cpp:70\n"
    "\n";

TEST(perf_script_parsing) {
    const auto r = parse_perf_script(kPerfScript);
    CHECK(r.stacks.has_value());
    if (!r.stacks) return;
    const PerfStacks& s = *r.stacks;
    CHECK_EQ(s.total_samples, 4LL);
    CHECK_EQ(s.max_depth, std::size_t{5});
    CHECK_EQ(s.files.size(), std::size_t{1});
    CHECK_EQ(s.stacks.size(), std::size_t{3});  // the two scatter_add samples share one set
    // Self time: the innermost frame; the memcpy sample has no source line.
    CHECK_EQ(s.self.source, std::string("perf"));
    CHECK_EQ(s.self.total_weight, 4.0);
    CHECK_EQ(s.self.unresolved_rows, std::size_t{1});
    CHECK_EQ(s.self.rows.size(), std::size_t{2});  // lines 19 (2 samples) and 45
    if (s.self.rows.size() == 2) {
        CHECK(s.self.rows[0].source_line == 19 && s.self.rows[0].samples.value_or(0) == 2);
        CHECK(s.self.rows[1].source_line == 45 && s.self.rows[1].samples.value_or(0) == 1);
    }
    CHECK(!parse_perf_script("# nothing\n").stacks);
}

TEST(perf_script_join) {
    const auto r = parse_perf_script(kPerfScript);
    CHECK(r.stacks.has_value());
    if (!r.stacks) return;
    const auto make = [](int line, int end) {
        Remark x;
        x.line = line;
        x.end_line = end;
        x.pass = "loop-vectorize";
        return x;
    };
    std::map<std::string, FileEntry> files;
    files["samples/vector_bench.cpp"].remarks = {make(18, 20), make(52, 54), make(77, 84), make(11, 13)};
    FileMatcher matcher({{"samples/vector_bench.cpp", "/w/samples/vector_bench.cpp"}},
                        [](std::string_view p) { return std::string(p); }, false);
    attach_profile(r.stacks->self, files, matcher);
    const auto& rs = files["samples/vector_bench.cpp"].remarks;
    CHECK(!rs[1].profile.has_value());  // self time: nothing in lines 52-54
    CHECK_EQ(attach_stack_totals(*r.stacks, files, matcher), std::size_t{3});
    CHECK(rs[0].profile && rs[0].profile->samples == 2 && rs[0].profile->cpu_time_percent == 50.0);
    CHECK(rs[1].profile && rs[1].profile->samples == 1 && rs[1].profile->includes_callees);  // operator+= via line 53
    CHECK(rs[2].profile && rs[2].profile->samples == 3);  // the loop in main calls everything
    CHECK(!rs[3].profile.has_value());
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
