/**
 * @file options.hpp
 * @brief Daemon options and the validation shared by every option source.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace etd {

/// UDP payload encoding.
enum class WireFormat : std::uint8_t { Json, Binary };

/// Daemon settings. Defaults apply to everything that is not set explicitly.
struct Options {
    double rate_hz{1.0};                      ///< Sampling rate.
    std::string dest{"127.0.0.1"};            ///< UDP destination address.
    bool dest_given{false};                   ///< True once `dest` was set explicitly.
    std::uint16_t port{5000};                 ///< UDP destination port.
    bool broadcast{false};                    ///< Enable SO_BROADCAST.
    WireFormat format{WireFormat::Binary};    ///< UDP payload encoding.
    std::string log_file{"telemetry.jsonl"};  ///< JSON-lines log path.
    std::size_t log_max_kb{1024};             ///< Rotation threshold in KiB.
    unsigned log_backups{3};                  ///< Rotated files to keep.
    bool no_log{false};                       ///< Disable file logging.
    bool no_udp{false};                       ///< Disable the UDP downlink.
    double duration_s{0.0};                   ///< Run time in seconds, 0 = forever.
    bool verbose{false};                      ///< Print periodic status lines.
};

/// How an option is written.
enum class OptionKind : std::uint8_t {
    Unknown,  ///< No such option.
    Flag,     ///< Boolean switch.
    Value,    ///< Requires a value.
};

/// Classify an option name, given without leading dashes (e.g. "rate-hz").
[[nodiscard]] OptionKind option_kind(std::string_view name) noexcept;

/**
 * Validate @p value and store it in @p opts.
 * @param opts  options to update
 * @param name  option name without leading dashes
 * @param value textual value to parse
 * @param label how the option is called in error messages (e.g. "--port")
 * @return an error message, or std::nullopt on success. @p opts is unspecified after an error.
 */
[[nodiscard]] std::optional<std::string> set_option(Options& opts, std::string_view name, const std::string& value,
                                                    const std::string& label);

/// Apply dependent defaults and check option combinations. Returns an error message, or std::nullopt on success.
[[nodiscard]] std::optional<std::string> finalize_options(Options& opts);

}  // namespace etd
