#include "options.hpp"
#include "test_common.hpp"

#include <string>

namespace {

/// Error message of setting one option on default options, or "" on success.
std::string error_of(const std::string& name, const std::string& value) {
    etd::Options o;
    return etd::set_option(o, name, value, "--" + name).value_or("");
}

void test_kinds() {
    CHECK(etd::option_kind("verbose") == etd::OptionKind::Flag);
    CHECK(etd::option_kind("port") == etd::OptionKind::Value);
    CHECK(etd::option_kind("--port") == etd::OptionKind::Unknown);
    CHECK(etd::option_kind("Port") == etd::OptionKind::Unknown);
    CHECK(etd::option_kind("") == etd::OptionKind::Unknown);
    CHECK(error_of("bogus", "1") == "unknown option '--bogus'");
}

void test_valid_values() {
    etd::Options o;
    CHECK(!etd::set_option(o, "rate-hz", "1000", "--rate-hz"));
    CHECK(!etd::set_option(o, "dest", "192.168.1.255", "--dest"));
    CHECK(!etd::set_option(o, "port", "65535", "--port"));
    CHECK(!etd::set_option(o, "format", "json", "--format"));
    CHECK(!etd::set_option(o, "log-file", "a b.jsonl", "--log-file"));
    CHECK(!etd::set_option(o, "log-max-kb", "4194304", "--log-max-kb"));
    CHECK(!etd::set_option(o, "log-backups", "0", "--log-backups"));
    CHECK(!etd::set_option(o, "duration", "2.5", "--duration"));
    CHECK(!etd::set_option(o, "verbose", "true", "--verbose"));
    CHECK_NEAR(o.rate_hz, 1000.0, 1e-12);
    CHECK(o.dest == "192.168.1.255" && o.dest_given && o.port == 65535);
    CHECK(o.format == etd::WireFormat::Json && o.log_file == "a b.jsonl");
    CHECK(o.log_max_kb == 4194304 && o.log_backups == 0 && o.verbose);
    CHECK_NEAR(o.duration_s, 2.5, 1e-12);
    CHECK(!etd::set_option(o, "verbose", "false", "--verbose"));
    CHECK(!o.verbose);
}

void test_invalid_values() {
    for (const char* v : {"", "0", "-1", "0.0000009", "1e-300", "1000.1", "nan", "inf", "1e999", "5x"}) {
        CHECK(error_of("rate-hz", v) == "--rate-hz must be a number in 0.000001..1000");
    }
    for (const char* v : {"", "0", "-1", "+1", "65536", "99999999999999999999999", "80.5", " 80"}) {
        CHECK(error_of("port", v) == "--port must be an integer in 1..65535");
    }
    for (const char* v : {"", "0", "-1", "4194305", "99999999999999999999999"}) {
        CHECK(error_of("log-max-kb", v) == "--log-max-kb must be an integer in 1..4194304");
    }
    for (const char* v : {"", "-1", "101", "4294967296"}) {
        CHECK(error_of("log-backups", v) == "--log-backups must be an integer in 0..100");
    }
    for (const char* v : {"", "-0.1", "1000000001", "1e300", "nan", "inf", "1s"}) {
        CHECK(error_of("duration", v) == "--duration must be a number of seconds in 0..1000000000");
    }
    for (const char* v : {"", "localhost", "1.2.3", "0.0.0.0", "::1"}) {
        CHECK(error_of("dest", v).rfind("--dest: ", 0) == 0);
    }
    for (const char* v : {"", "1", "yes", "TRUE"}) {
        CHECK(error_of("no-log", v) == "--no-log must be 'true' or 'false'");
    }
    CHECK(error_of("format", "xml") == "--format must be 'json' or 'binary'");
    CHECK(error_of("log-file", "") == "--log-file must not be empty");
}

void test_combinations() {
    etd::Options defaults;
    CHECK(!etd::finalize_options(defaults));
    CHECK(defaults.dest == "127.0.0.1");

    etd::Options idle;
    idle.no_log = true;
    idle.no_udp = true;
    CHECK(etd::finalize_options(idle).has_value());

    etd::Options broadcast;
    broadcast.broadcast = true;
    CHECK(!etd::finalize_options(broadcast));
    CHECK(broadcast.dest == "255.255.255.255");

    etd::Options subnet;
    subnet.broadcast = true;
    CHECK(!etd::set_option(subnet, "dest", "192.168.1.255", "--dest"));
    CHECK(!etd::finalize_options(subnet));
    CHECK(subnet.dest == "192.168.1.255");

    etd::Options no_flag;
    CHECK(!etd::set_option(no_flag, "dest", "255.255.255.255", "--dest"));
    CHECK(etd::finalize_options(no_flag) == "255.255.255.255 requires --broadcast");
}

}  // namespace

int main() {
    test_kinds();
    test_valid_values();
    test_invalid_values();
    test_combinations();
    return etd_test::finish("options");
}
