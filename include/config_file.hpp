/**
 * @file config_file.hpp
 * @brief Strict `key = value` configuration file reader.
 *
 * Keys are the long command-line options without the leading dashes; switches
 * take `true` or `false`. Blank lines and lines starting with `#` are ignored.
 */
#pragma once

#include "options.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace etd {

/// Largest accepted configuration file in bytes.
inline constexpr std::size_t kMaxConfigBytes = std::size_t{64} * 1024;

/**
 * Apply configuration text to @p opts.
 * @param text file contents (LF or CRLF line endings)
 * @param file name used in error messages
 * @param opts updated only if the whole text is valid
 * @return an error message starting with `file:line:`, or std::nullopt on success
 */
[[nodiscard]] std::optional<std::string> parse_config(std::string_view text, const std::string& file, Options& opts);

/// Read the file at @p path and apply it like parse_config().
[[nodiscard]] std::optional<std::string> load_config_file(const std::string& path, Options& opts);

}  // namespace etd
