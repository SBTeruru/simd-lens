// simd-lens-cli: merges LLVM optimization records (and, from M2, VTune
// hotspots) into simd-lens.json. See docs/SPECIFICATION.md §7.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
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

namespace fs = std::filesystem;
using namespace simd_lens;

namespace {

constexpr int kExitOk = 0;
constexpr int kExitInputError = 1;
constexpr int kExitOutputError = 2;

constexpr std::string_view kUsage =
    R"(Usage: simd-lens-cli --workspace <dir> --build-dir <dir> [options]

Options:
  --workspace <dir>      Workspace root; output keys are relative to it.
  --build-dir <dir>      Directory searched recursively for *.opt.yaml and
                         *.optrpt (icx/icpx -qopt-report).
  --vtune-csv <file>     VTune hotspots CSV (source-line grouping).
  --vtune-loops <file>   VTune top-down CSV with loops as frames
                         (-loop-mode=loop-and-function -show-as=values):
                         loop time including the functions the loop calls.
  --perf-report <file>   `perf report --stdio --no-children --sort srcline
                         -F overhead,sample,srcline` output.
  --perf-script <file>   `perf script -F ip,sym,srcline` of a recording made
                         with --call-graph dwarf: line time as --perf-report,
                         plus loop time including called functions.
                         The perf options cannot be combined with each other
                         or with the VTune options.
  --output <file>        Output JSON (default: <build-dir>/simd-lens.json).
  --include-external     Also emit files outside the workspace.
  --clean-yaml           Skip and delete stale *.opt.yaml / *.optrpt files.
  --help                 Show this help.
  --version              Show the version.
)";

template <class... Args>
void log(std::format_string<Args...> fmt, Args&&... args) {
    const std::string s = std::format(fmt, std::forward<Args>(args)...) + "\n";
    std::fwrite(s.data(), 1, s.size(), stderr);
}

struct Options {
    std::string workspace;
    std::string build_dir;
    std::optional<std::string> vtune_csv;
    std::optional<std::string> vtune_loops;
    std::optional<std::string> perf_report;
    std::optional<std::string> perf_script;
    std::optional<std::string> output;
    bool include_external = false;
    bool clean_yaml = false;
};

// Returns nullopt and sets exit_code when the program should stop.
std::optional<Options> parse_args(std::span<char*> args, int& exit_code) {
    Options o;
    for (std::size_t i = 1; i < args.size(); ++i) {
        std::string_view a = args[i];
        std::optional<std::string_view> inline_value;
        if (const auto eq = a.find('='); a.starts_with("--") && eq != std::string_view::npos) {
            inline_value = a.substr(eq + 1);
            a = a.substr(0, eq);
        }
        const auto value = [&]() -> std::optional<std::string> {
            if (inline_value) return std::string(*inline_value);
            if (i + 1 < args.size()) return std::string(args[++i]);
            log("error: {} requires a value", a);
            return std::nullopt;
        };
        if (a == "--help" || a == "-h") {
            std::fwrite(kUsage.data(), 1, kUsage.size(), stdout);
            exit_code = kExitOk;
            return std::nullopt;
        }
        if (a == "--version") {
            std::puts(std::string(kGeneratorName).c_str());
            exit_code = kExitOk;
            return std::nullopt;
        }
        if (a == "--include-external") {
            o.include_external = true;
        } else if (a == "--clean-yaml") {
            o.clean_yaml = true;
        } else if (a == "--workspace" || a == "--build-dir" || a == "--vtune-csv" ||
                   a == "--vtune-loops" || a == "--perf-report" || a == "--perf-script" ||
                   a == "--output") {
            auto v = value();
            if (!v) {
                exit_code = kExitInputError;
                return std::nullopt;
            }
            if (a == "--workspace") o.workspace = std::move(*v);
            if (a == "--build-dir") o.build_dir = std::move(*v);
            if (a == "--vtune-csv") o.vtune_csv = std::move(*v);
            if (a == "--vtune-loops") o.vtune_loops = std::move(*v);
            if (a == "--perf-report") o.perf_report = std::move(*v);
            if (a == "--perf-script") o.perf_script = std::move(*v);
            if (a == "--output") o.output = std::move(*v);
        } else {
            log("error: unknown option '{}'\n\n{}", a, kUsage);
            exit_code = kExitInputError;
            return std::nullopt;
        }
    }
    if (int(o.vtune_csv || o.vtune_loops) + int(o.perf_report.has_value()) + int(o.perf_script.has_value()) > 1) {
        log("error: use one profile: VTune (--vtune-csv and/or --vtune-loops), --perf-report or --perf-script");
        exit_code = kExitInputError;
        return std::nullopt;
    }
    if (o.workspace.empty() || o.build_dir.empty()) {
        log("error: --workspace and --build-dir are required\n\n{}", kUsage);
        exit_code = kExitInputError;
        return std::nullopt;
    }
    return o;
}

std::optional<std::string> read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream ss;
    ss << in.rdbuf();
    return std::move(ss).str();
}

// Record suffixes: LLVM's YAML record and the icx/icpx text report (§4.1.1).
constexpr std::string_view kYamlSuffix = ".opt.yaml";
constexpr std::string_view kOptrptSuffix = ".optrpt";

std::optional<std::string_view> record_suffix(const std::string& name) {
    for (const auto suffix : {kYamlSuffix, kOptrptSuffix}) {
        if (name.ends_with(suffix)) return suffix;
    }
    return std::nullopt;
}

enum class RecordAge { Fresh, Stale, Unknown };

// §5.6: the record's object is "foo.cpp.o" / "foo.cpp.obj" next to
// "foo.cpp.opt.yaml", or the stem itself ("foo.cpp.obj.optrpt", the naming of
// cmake/simd-lens-records.cmake). Stale when that object is more than one
// second newer than the record. Without an object the age is unknown: icx on
// Windows writes records to the working directory, away from the objects.
RecordAge record_age(const fs::path& record) {
    const std::string name = path::from_fs(record.filename());
    const std::string stem = name.substr(0, name.size() - record_suffix(name).value_or("").size());
    std::error_code ec;
    const auto record_time = fs::last_write_time(record, ec);
    if (ec) return RecordAge::Unknown;
    std::vector<std::string> objects = {stem + ".o", stem + ".obj"};
    if (stem.ends_with(".o") || stem.ends_with(".obj")) objects.insert(objects.begin(), stem);
    for (const auto& o : objects) {
        const auto obj_time = fs::last_write_time(record.parent_path() / path::to_fs(o), ec);
        if (ec) continue;
        return obj_time - record_time > std::chrono::seconds(1) ? RecordAge::Stale : RecordAge::Fresh;
    }
    return RecordAge::Unknown;
}

std::string now_iso8601() {
    const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    return std::format("{:%FT%TZ}", now);
}

bool write_atomically(const fs::path& out, std::string_view content) {
    std::error_code ec;
    if (out.has_parent_path()) fs::create_directories(out.parent_path(), ec);
    fs::path tmp = out;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!f) return false;
    }
    fs::rename(tmp, out, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

int run(const Options& opt) {
    PathResolver resolver(opt.workspace, opt.build_dir);
    const fs::path build_dir = path::to_fs(resolver.build_dir());
    std::error_code ec;
    if (!fs::is_directory(build_dir, ec)) {
        log("error: build directory not found: {}", resolver.build_dir());
        return kExitInputError;
    }
    if (!fs::is_directory(path::to_fs(resolver.workspace()), ec)) {
        log("error: workspace not found: {}", resolver.workspace());
        return kExitInputError;
    }
    std::optional<ProfileTable> profile;
    std::optional<PerfStacks> perf_stacks;
    if (opt.perf_script) {
        const std::string input = resolver.normalize_input(*opt.perf_script);
        const auto text = read_file(path::to_fs(input));
        if (!text) {
            log("error: cannot read profile: {}", input);
            return kExitInputError;
        }
        auto parsed = parse_perf_script(*text);
        if (!parsed.stacks) {
            log("error: {}: {}", input, parsed.error);
            return kExitInputError;
        }
        perf_stacks = std::move(parsed.stacks);
        profile = perf_stacks->self;
        if (perf_stacks->files.empty()) {
            log("warning: no frame of the {} perf sample(s) has a source line (build with -gline-tables-only; "
                "if perf printed none, run perf script with PERF_CONFIG pointing to a file that sets "
                "addr2line.style = addr2line)",
                perf_stacks->total_samples);
        } else if (perf_stacks->max_depth <= 1) {
            log("warning: {} has no call stacks (record with perf record --call-graph dwarf); loop times "
                "will not include called functions",
                input);
        }
    }
    if (opt.vtune_csv || opt.perf_report) {
        const std::string input = resolver.normalize_input(opt.vtune_csv ? *opt.vtune_csv : *opt.perf_report);
        const auto text = read_file(path::to_fs(input));
        if (!text) {
            log("error: cannot read profile: {}", input);
            return kExitInputError;
        }
        auto parsed = opt.vtune_csv ? parse_vtune_csv(*text) : parse_perf_report(*text);
        if (!parsed.table) {
            log("error: {}: {}", input, parsed.error);
            return kExitInputError;
        }
        profile = std::move(parsed.table);
        if (profile->rows.empty() && profile->unresolved_rows > 0) {
            log("warning: none of the {} profile row(s) has a source line{}", profile->unresolved_rows,
                profile->source == "perf"
                    ? " (perf printed symbol+offset: build with -gline-tables-only and add "
                      "--addr2line-style=addr2line to perf report)"
                    : "");
        }
    }
    std::optional<LoopTable> loop_profile;
    if (opt.vtune_loops) {
        const std::string input = resolver.normalize_input(*opt.vtune_loops);
        const auto text = read_file(path::to_fs(input));
        if (!text) {
            log("error: cannot read profile: {}", input);
            return kExitInputError;
        }
        auto parsed = parse_vtune_loops_csv(*text);
        if (!parsed.table) {
            log("error: {}: {}", input, parsed.error);
            return kExitInputError;
        }
        loop_profile = std::move(parsed.table);
        if (loop_profile->loops.empty()) {
            log("warning: {} has no \"[Loop at line N in ...]\" frames (was it reported with "
                "-loop-mode=loop-and-function?)",
                input);
        }
    }

    // Collect records.
    std::vector<fs::path> yamls;
    std::vector<fs::path> stale;
    std::size_t unknown_age = 0;
    for (auto it = fs::recursive_directory_iterator(
             build_dir, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        if (!record_suffix(path::from_fs(it->path().filename()))) continue;
        const auto age = opt.clean_yaml ? record_age(it->path()) : RecordAge::Fresh;
        if (age == RecordAge::Stale) {
            stale.push_back(it->path());
        } else {
            if (age == RecordAge::Unknown) ++unknown_age;
            yamls.push_back(it->path());
        }
    }
    if (unknown_age > 0) {
        log("warning: --clean-yaml kept {} record(s) with no object next to them; their age is unknown "
            "(icx on Windows writes records to the working directory: see cmake/simd-lens-records.cmake)",
            unknown_age);
    }
    if (ec) log("warning: error while scanning {}: {}", resolver.build_dir(), ec.message());

    // Parse and normalize.
    std::vector<RawRemark> remarks;
    std::map<std::string, std::string> key_to_abs;
    std::size_t dropped_external = 0;
    for (const auto& y : yamls) {
        const auto text = read_file(y);
        if (!text) {
            log("warning: cannot read {}", path::from_fs(y));
            continue;
        }
        const std::string yaml_dir =
            path::lexically_normal(path::to_host_form(path::from_fs(y.parent_path()), kWindowsHost));
        const bool is_optrpt = path::from_fs(y.filename()).ends_with(kOptrptSuffix);
        for (RawRemark& r : is_optrpt ? parse_optrpt(*text) : parse_opt_yaml(*text)) {
            const std::string& abs = resolver.resolve(r.file, yaml_dir);
            auto key = resolver.workspace_key(abs);
            if (!key) {
                if (!opt.include_external) {
                    ++dropped_external;
                    continue;
                }
                key = abs;
            }
            key_to_abs.try_emplace(*key, abs);
            r.file = std::move(*key);
            remarks.push_back(std::move(r));
        }
    }

    // Sources, read once: hash, loop ranges and loop relocation use them.
    struct Source {
        std::optional<std::string> text;
        std::unique_ptr<LoopScanner> scanner;  // built on first use
    };
    std::map<std::string, Source> sources;
    const auto source_of = [&](const std::string& key) -> Source& {
        auto [it, inserted] = sources.try_emplace(key);
        if (inserted) it->second.text = read_file(path::to_fs(key_to_abs.at(key)));
        return it->second;
    };
    const auto scanner_of = [&](const std::string& key) -> const LoopScanner* {
        Source& src = source_of(key);
        if (!src.text) return nullptr;
        if (!src.scanner) src.scanner = std::make_unique<LoopScanner>(*src.text);
        return src.scanner.get();
    };

    // §5.4: LLVM reports some loops ("while (true) {") at the first statement
    // of the body. Move them to the header of the innermost enclosing loop.
    // Mark the remarks that now sit on a loop header for §5.3.
    for (RawRemark& r : remarks) {
        if (r.pass != "loop-vectorize") continue;
        const LoopScanner* scanner = scanner_of(r.file);
        if (!scanner) continue;
        if (scanner->loop_end_line(r.line)) {
            r.at_loop_header = true;
        } else if (const auto head = scanner->enclosing_loop_line(r.line)) {
            r.line = *head;
            r.column = 0;
            r.at_loop_header = true;
        }
    }

    Report report;
    report.generated_at = now_iso8601();
    report.workspace_root = resolver.workspace();
    if (profile) report.profile_source = profile->source;
    if (loop_profile) report.profile_source = "vtune";
    std::size_t entries = 0;
    for (auto& [key, list] : aggregate(remarks)) {
        FileEntry& fe = report.files[key];
        if (const Source& src = source_of(key); src.text) {
            fe.hash = source_hash(*src.text);
            for (Remark& r : list) {
                if (r.pass == "loop-vectorize") r.end_line = scanner_of(key)->loop_end_line(r.line);
            }
        }
        entries += list.size();
        fe.remarks = std::move(list);
    }

    std::string profile_note;
    FileMatcher matcher(
        key_to_abs, [&](std::string_view p) { return resolver.resolve(p, resolver.build_dir()); },
        kWindowsHost);
    if (profile) {
        const auto js = attach_profile(*profile, report.files, matcher);
        profile_note = std::format(", {}: {} of {} row(s) matched", profile->source, js.matched_rows,
                                   profile->rows.size());
        if (js.ambiguous_rows > 0) {
            log("warning: {} {} row(s) skipped: their file name matches several source files",
                js.ambiguous_rows, profile->source);
        }
    }
    if (loop_profile) {
        const auto ls = attach_loop_totals(*loop_profile, report.files, matcher);
        profile_note += std::format(", vtune loops: {} of {} matched", ls.matched_loops,
                                    loop_profile->loops.size());
        if (ls.ambiguous_loops > 0) {
            log("warning: {} vtune loop(s) skipped: their file name matches several source files",
                ls.ambiguous_loops);
        }
    }
    if (perf_stacks) {
        const std::size_t n = attach_stack_totals(*perf_stacks, report.files, matcher);
        profile_note += std::format(", {} sample(s), {} loop(s) with call-stack time", perf_stacks->total_samples, n);
    }

    const fs::path out = opt.output ? path::to_fs(resolver.normalize_input(*opt.output))
                                    : build_dir / "simd-lens.json";
    if (!write_atomically(out, to_json(report))) {
        log("error: cannot write {}", path::from_fs(out));
        return kExitOutputError;
    }

    for (const auto& s : stale) {
        fs::remove(s, ec);
        if (ec) log("warning: cannot delete stale record {}: {}", path::from_fs(s), ec.message());
    }

    log("simd-lens: {} record file(s), {} remark(s) -> {} entr{} in {} file(s){}{}{} -> {}",
        yamls.size(), remarks.size(), entries, entries == 1 ? "y" : "ies", report.files.size(),
        dropped_external ? std::format(", {} external remark(s) skipped", dropped_external) : "",
        stale.empty() ? "" : std::format(", {} stale record(s) deleted", stale.size()), profile_note,
        path::from_fs(out));
    return kExitOk;
}

}  // namespace

int main(int argc, char** argv) {
    int exit_code = kExitOk;
    const auto opt = parse_args(std::span(argv, static_cast<std::size_t>(argc)), exit_code);
    if (!opt) return exit_code;
    return run(*opt);
}
