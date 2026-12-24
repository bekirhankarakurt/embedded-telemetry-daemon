#include "options.hpp"

#include "udp_sender.hpp"

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <system_error>

namespace etd {

namespace {

constexpr std::size_t kMaxLogKb = std::size_t{4} * 1024 * 1024;
constexpr unsigned kMaxLogBackups = 100;
// Keep periods and deadlines far inside the 64-bit nanosecond range of std::chrono.
constexpr double kMinRateHz = 1e-6;
constexpr double kMaxRateHz = 1000.0;
constexpr double kMaxDurationS = 1e9;

template <typename T>
[[nodiscard]] bool parse_int(std::string_view s, T& out) noexcept {
    if (s.empty()) {
        return false;
    }
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc{} && ptr == s.data() + s.size();
}

[[nodiscard]] bool parse_double(const std::string& s, double& out) noexcept {
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(s.c_str(), &end);
    if (errno != 0 || end != s.c_str() + s.size() || !std::isfinite(v)) {
        return false;
    }
    out = v;
    return true;
}

/// Storage of a boolean switch, or nullptr if @p name is not one.
[[nodiscard]] bool* flag_target(Options& o, std::string_view name) noexcept {
    if (name == "broadcast") {
        return &o.broadcast;
    }
    if (name == "no-log") {
        return &o.no_log;
    }
    if (name == "no-udp") {
        return &o.no_udp;
    }
    if (name == "verbose") {
        return &o.verbose;
    }
    return nullptr;
}

}  // namespace

OptionKind option_kind(std::string_view name) noexcept {
    if (name == "broadcast" || name == "no-log" || name == "no-udp" || name == "verbose") {
        return OptionKind::Flag;
    }
    if (name == "rate-hz" || name == "dest" || name == "port" || name == "format" || name == "log-file" ||
        name == "log-max-kb" || name == "log-backups" || name == "duration") {
        return OptionKind::Value;
    }
    return OptionKind::Unknown;
}

std::optional<std::string> set_option(Options& opts, std::string_view name, const std::string& value,
                                      const std::string& label) {
    if (bool* const flag = flag_target(opts, name); flag != nullptr) {
        if (value != "true" && value != "false") {
            return label + " must be 'true' or 'false'";
        }
        *flag = value == "true";
    } else if (name == "rate-hz") {
        if (!parse_double(value, opts.rate_hz) || opts.rate_hz < kMinRateHz || opts.rate_hz > kMaxRateHz) {
            return label + " must be a number in 0.000001..1000";
        }
    } else if (name == "dest") {
        // Broadcast is assumed here: whether it is enabled is only known once all options are read.
        if (const auto err = validate_udp_config(UdpConfig{value, opts.port, true})) {
            return label + ": " + *err;
        }
        opts.dest = value;
        opts.dest_given = true;
    } else if (name == "port") {
        unsigned long port = 0;
        if (!parse_int(value, port) || port == 0 || port > 65535) {
            return label + " must be an integer in 1..65535";
        }
        opts.port = static_cast<std::uint16_t>(port);
    } else if (name == "format") {
        if (value == "json") {
            opts.format = WireFormat::Json;
        } else if (value == "binary") {
            opts.format = WireFormat::Binary;
        } else {
            return label + " must be 'json' or 'binary'";
        }
    } else if (name == "log-file") {
        if (value.empty()) {
            return label + " must not be empty";
        }
        opts.log_file = value;
    } else if (name == "log-max-kb") {
        if (!parse_int(value, opts.log_max_kb) || opts.log_max_kb == 0 || opts.log_max_kb > kMaxLogKb) {
            return label + " must be an integer in 1..4194304";
        }
    } else if (name == "log-backups") {
        if (!parse_int(value, opts.log_backups) || opts.log_backups > kMaxLogBackups) {
            return label + " must be an integer in 0..100";
        }
    } else if (name == "duration") {
        if (!parse_double(value, opts.duration_s) || opts.duration_s < 0.0 ||
            opts.duration_s > kMaxDurationS) {
            return label + " must be a number of seconds in 0..1000000000";
        }
    } else {
        return "unknown option '" + label + "'";
    }
    return std::nullopt;
}

std::optional<std::string> finalize_options(Options& opts) {
    if (opts.no_log && opts.no_udp) {
        return "--no-log and --no-udp together leave nothing to do";
    }
    if (opts.broadcast && !opts.dest_given) {
        opts.dest = "255.255.255.255";
    }
    if (!opts.no_udp) {
        return validate_udp_config(UdpConfig{opts.dest, opts.port, opts.broadcast});
    }
    return std::nullopt;
}

}  // namespace etd
