#include "config_file.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ios>
#include <map>

namespace etd {

namespace {

[[nodiscard]] std::string_view trim(std::string_view s) noexcept {
    constexpr std::string_view kBlank = " \t\r";
    const auto first = s.find_first_not_of(kBlank);
    if (first == std::string_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(kBlank) - first + 1);
}

[[nodiscard]] bool is_control(char c) noexcept {
    return (c >= '\0' && c < ' ' && c != '\t') || c == '\x7f';
}

/// Apply one trimmed line. @p first_seen maps each key to the line that set it. Returns an error message, if any.
[[nodiscard]] std::optional<std::string> parse_line(std::string_view line, std::size_t line_no,
                                                    std::map<std::string, std::size_t>& first_seen, Options& opts) {
    // Also keeps binary data out of paths and error messages.
    if (std::any_of(line.begin(), line.end(), is_control)) {
        return "control characters are not allowed";
    }
    if (line.empty() || line.front() == '#') {
        return std::nullopt;
    }
    const auto eq = line.find('=');
    if (eq == std::string_view::npos) {
        return "expected 'key = value'";
    }
    const std::string key(trim(line.substr(0, eq)));
    const std::string value(trim(line.substr(eq + 1)));
    if (option_kind(key) == OptionKind::Unknown) {
        return "unknown key '" + key + "'";
    }
    if (const auto [it, inserted] = first_seen.emplace(key, line_no); !inserted) {
        return "duplicate key '" + key + "' (first set on line " + std::to_string(it->second) + ")";
    }
    return set_option(opts, key, value, key);
}

[[nodiscard]] std::string at_line(const std::string& file, std::size_t line_no, const std::string& msg) {
    return file + ":" + std::to_string(line_no) + ": " + msg;
}

}  // namespace

std::optional<std::string> parse_config(std::string_view text, const std::string& file, Options& opts) {
    Options parsed = opts;
    std::map<std::string, std::size_t> first_seen;
    std::size_t line_no = 0;
    while (!text.empty()) {
        const auto eol = text.find('\n');
        const std::string_view line = trim(text.substr(0, eol));
        text.remove_prefix(eol == std::string_view::npos ? text.size() : eol + 1);
        ++line_no;
        if (const auto err = parse_line(line, line_no, first_seen, parsed)) {
            return at_line(file, line_no, *err);
        }
    }
    opts = parsed;
    return std::nullopt;
}

std::optional<std::string> load_config_file(const std::string& path, Options& opts) {
    // The path comes from the operator's own command line, so any file the process can read is allowed,
    // but only a regular file: a FIFO, device or directory would block or make no sense as a config.
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (!ec && std::filesystem::exists(status) && !std::filesystem::is_regular_file(status)) {
        return "config file '" + path + "' is not a regular file";
    }
    errno = 0;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        const int e = errno;
        return "cannot open config file '" + path + "': " + (e != 0 ? std::strerror(e) : "unknown error");
    }
    // One byte more than allowed, so that an oversized or endless file is detected without reading it all.
    std::string text(kMaxConfigBytes + 1, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (in.bad()) {
        return "cannot read config file '" + path + "'";
    }
    text.resize(static_cast<std::size_t>(in.gcount()));
    if (text.size() > kMaxConfigBytes) {
        return "config file '" + path + "' is larger than " + std::to_string(kMaxConfigBytes) + " bytes";
    }
    return parse_config(text, path, opts);
}

}  // namespace etd
