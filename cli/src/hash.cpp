#include "simd_lens/hash.hpp"

#include <format>
#include <fstream>
#include <sstream>

namespace simd_lens {

std::uint32_t fnv1a32(std::string_view bytes) {
    std::uint32_t h = 0x811C9DC5u;
    for (const char c : bytes) {
        h ^= static_cast<unsigned char>(c);
        h *= 0x01000193u;
    }
    return h;
}

std::string source_hash(std::string_view content) {
    if (content.starts_with("\xEF\xBB\xBF")) content.remove_prefix(3);
    return std::format("fnv1a32:{:08x}", fnv1a32(content));
}

std::optional<std::string> hash_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream ss;
    ss << in.rdbuf();
    if (in.bad()) return std::nullopt;
    return source_hash(ss.view());
}

}  // namespace simd_lens
