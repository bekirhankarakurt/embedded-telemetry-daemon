#include "config_file.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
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
        const std::string where = file + ":" + std::to_string(line_no) + ": ";

        // Also keeps binary data out of paths and error messages.
        if (std::any_of(line.begin(), line.end(), is_control)) {
            return where + "control characters are not allowed";
        }
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const auto eq = line.find('=');
        if (eq == std::string_view::npos) {
            return where + "expected 'key = value'";
        }
        const std::string key(trim(line.substr(0, eq)));
        const std::string value(trim(line.substr(eq + 1)));
        if (option_kind(key) == OptionKind::Unknown) {
            return where + "unknown key '" + key + "'";
        }
        if (const auto [it, inserted] = first_seen.emplace(key, line_no); !inserted) {
            return where + "duplicate key '" + key + "' (first set on line " + std::to_string(it->second) + ")";
        }
        if (const auto err = set_option(parsed, key, value, key)) {
            return where + *err;
        }
    }
    opts = parsed;
    return std::nullopt;
}

std::optional<std::string> load_config_file(const std::string& path, Options& opts) {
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
