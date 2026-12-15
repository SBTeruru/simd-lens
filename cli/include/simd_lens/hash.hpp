// FNV-1a 32-bit source hash (docs/SPECIFICATION.md §5.5).
// The VS Code extension computes the same value to detect stale data.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace simd_lens {

std::uint32_t fnv1a32(std::string_view bytes);

// "fnv1a32:<8 lowercase hex digits>" of the content, after dropping a leading UTF-8 BOM.
std::string source_hash(std::string_view content);

// Reads a file and returns source_hash() of it, or nullopt if unreadable.
std::optional<std::string> hash_file(const std::filesystem::path& path);

}  // namespace simd_lens
