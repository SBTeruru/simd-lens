// WSL2 / Windows path normalization (docs/SPECIFICATION.md §5.1).
// Paths are handled as UTF-8 strings with '/' separators. Conversion is
// string-based first; the filesystem is consulted only for existing paths.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace simd_lens {

#ifdef _WIN32
inline constexpr bool kWindowsHost = true;
#else
inline constexpr bool kWindowsHost = false;
#endif

namespace path {

// Steps 1-2: '\' -> '/', then /mnt/<d>/ <-> <D>:/ toward the host's form.
std::string to_host_form(std::string_view p, bool windows_host);

// "/..." or "<D>:/..." (after to_host_form).
bool is_absolute(std::string_view p);

// Step 4: lexical resolution of ".", ".." and repeated '/'. No filesystem access.
std::string lexically_normal(std::string_view p);

// Joins base and rel with '/', then lexically_normal().
std::string join(std::string_view base, std::string_view rel);

// The part of `p` below `root`, or nullopt if `p` is not under `root`.
std::optional<std::string> relative_to(std::string_view p, std::string_view root,
                                       bool case_insensitive);

std::filesystem::path to_fs(std::string_view utf8);
std::string from_fs(const std::filesystem::path& p);

}  // namespace path

class PathResolver {
public:
    // workspace / build_dir may be relative (to the current directory) or in either OS form.
    PathResolver(std::string_view workspace, std::string_view build_dir,
                 bool windows_host = kWindowsHost);

    // Normalized absolute path for a DebugLoc File. `yaml_dir` is the
    // (normalized) directory of the .opt.yaml that referenced it. Cached.
    const std::string& resolve(std::string_view file, std::string_view yaml_dir);

    // Workspace-relative key, or nullopt when outside the workspace.
    std::optional<std::string> workspace_key(std::string_view abs) const;

    // Normalizes a user-supplied path (relative to the current directory).
    std::string normalize_input(std::string_view p) const;

    const std::string& workspace() const { return workspace_; }
    const std::string& build_dir() const { return build_dir_; }

private:
    std::string finish(std::string p) const;  // steps 4-5

    bool windows_host_;
    std::string workspace_;
    std::string build_dir_;
    std::unordered_map<std::string, std::string> cache_;
};

}  // namespace simd_lens
