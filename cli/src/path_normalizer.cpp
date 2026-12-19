#include "simd_lens/path_normalizer.hpp"

#include <cctype>
#include <system_error>
#include <vector>

namespace simd_lens {

namespace path {

namespace {

bool is_drive_letter(char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; }

bool has_drive_prefix(std::string_view p) {
    return p.size() >= 2 && is_drive_letter(p[0]) && p[1] == ':' &&
           (p.size() == 2 || p[2] == '/');
}

char upper(char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); }
char lower(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

}  // namespace

std::string to_host_form(std::string_view p, bool windows_host) {
    std::string s(p);
    for (char& c : s) {
        if (c == '\\') c = '/';
    }
    if (windows_host) {
        // /mnt/c or /mnt/c/... -> C:/...
        if (s.starts_with("/mnt/") && s.size() >= 6 && is_drive_letter(s[5]) &&
            (s.size() == 6 || s[6] == '/')) {
            std::string rest = s.size() > 6 ? s.substr(6) : std::string("/");
            s = std::string{upper(s[5]), ':'} + rest;
        }
        if (has_drive_prefix(s)) s[0] = upper(s[0]);
    } else if (has_drive_prefix(s)) {
        // C:/... -> /mnt/c/...
        s = std::string("/mnt/") + lower(s[0]) + (s.size() > 2 ? s.substr(2) : std::string());
    }
    return s;
}

bool is_absolute(std::string_view p) { return p.starts_with('/') || has_drive_prefix(p); }

std::string lexically_normal(std::string_view p) {
    std::string root;
    if (has_drive_prefix(p)) {
        root = std::string{upper(p[0]), ':', '/'};
        p.remove_prefix(p.size() > 2 ? 3 : 2);
    } else if (p.starts_with('/')) {
        root = "/";
        p.remove_prefix(1);
    }

    std::vector<std::string_view> parts;
    std::size_t pos = 0;
    while (pos <= p.size()) {
        auto slash = p.find('/', pos);
        if (slash == std::string_view::npos) slash = p.size();
        const auto seg = p.substr(pos, slash - pos);
        pos = slash + 1;
        if (seg.empty() || seg == ".") continue;
        if (seg == "..") {
            if (!parts.empty() && parts.back() != "..") {
                parts.pop_back();
            } else if (root.empty()) {
                parts.push_back(seg);  // keep leading ".." of a relative path
            }
            continue;
        }
        parts.push_back(seg);
    }

    std::string out = root;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out += '/';
        out += parts[i];
    }
    if (out.empty()) out = ".";
    return out;
}

std::string join(std::string_view base, std::string_view rel) {
    std::string s(base);
    s += '/';
    s += rel;
    return lexically_normal(s);
}

std::optional<std::string> relative_to(std::string_view p, std::string_view root,
                                       bool case_insensitive) {
    while (root.size() > 1 && root.ends_with('/')) root.remove_suffix(1);
    if (p.size() <= root.size()) return std::nullopt;
    for (std::size_t i = 0; i < root.size(); ++i) {
        const char a = case_insensitive ? lower(p[i]) : p[i];
        const char b = case_insensitive ? lower(root[i]) : root[i];
        if (a != b) return std::nullopt;
    }
    if (root.ends_with('/')) return std::string(p.substr(root.size()));
    if (p[root.size()] != '/') return std::nullopt;
    return std::string(p.substr(root.size() + 1));
}

std::filesystem::path to_fs(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string from_fs(const std::filesystem::path& p) {
    const auto u8 = p.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

}  // namespace path

PathResolver::PathResolver(std::string_view workspace, std::string_view build_dir,
                           bool windows_host)
    : windows_host_(windows_host) {
    workspace_ = normalize_input(workspace);
    build_dir_ = normalize_input(build_dir);
}

std::string PathResolver::normalize_input(std::string_view p) const {
    std::string s = path::to_host_form(p, windows_host_);
    if (!path::is_absolute(s)) {
        std::error_code ec;
        const auto cwd = std::filesystem::current_path(ec);
        s = path::join(path::to_host_form(path::from_fs(cwd), windows_host_), s);
    }
    return finish(std::move(s));
}

std::string PathResolver::finish(std::string p) const {
    p = path::lexically_normal(p);
    std::error_code ec;
    const auto fsp = path::to_fs(p);
    if (std::filesystem::exists(fsp, ec)) {
        const auto canon = std::filesystem::weakly_canonical(fsp, ec);
        if (!ec) p = path::lexically_normal(path::to_host_form(path::from_fs(canon), windows_host_));
    }
    return p;
}

const std::string& PathResolver::resolve(std::string_view file, std::string_view yaml_dir) {
    std::string cache_key(yaml_dir);
    cache_key += '\n';
    cache_key += file;
    if (const auto it = cache_.find(cache_key); it != cache_.end()) return it->second;

    std::string p = path::to_host_form(file, windows_host_);
    if (!path::is_absolute(p)) {
        std::vector<std::string> bases = {build_dir_, workspace_, std::string(yaml_dir)};
        // Clang 23 writes the file relative to the nearest common ancestor of
        // the compile directory and the source: "src/x.cpp" for a build in
        // <dir>/build and a source in <dir>/src. The compile directory is the
        // build directory or below it, so that ancestor is one of the build
        // directory's ancestors. The root is left out: there Clang writes the
        // absolute path.
        for (std::string dir = build_dir_;;) {
            std::string up = path::join(dir, "..");
            if (up == dir || up == "/" || (up.size() == 3 && up[1] == ':')) break;
            bases.push_back(up);
            dir = std::move(up);
        }
        std::string chosen;
        for (const std::string& base : bases) {
            std::string candidate = path::join(base, p);
            std::error_code ec;
            if (std::filesystem::exists(path::to_fs(candidate), ec)) {
                chosen = std::move(candidate);
                break;
            }
        }
        p = chosen.empty() ? path::join(build_dir_, p) : std::move(chosen);
    }
    return cache_.emplace(std::move(cache_key), finish(std::move(p))).first->second;
}

std::optional<std::string> PathResolver::workspace_key(std::string_view abs) const {
    return path::relative_to(abs, workspace_, windows_host_);
}

}  // namespace simd_lens
