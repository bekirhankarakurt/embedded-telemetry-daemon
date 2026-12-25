#include "config_file.hpp"
#include "temp_dir.hpp"
#include "test_common.hpp"

#include <fstream>
#include <string>
#include <string_view>

namespace {

/// Error message of parsing @p text on top of default options, or "" on success.
std::string error_of(std::string_view text) {
    etd::Options o;
    return etd::parse_config(text, "t.conf", o).value_or("");
}

void test_all_keys() {
    etd::Options o;
    const auto err = etd::parse_config(
        "# comment\n"
        "\n"
        "   # indented comment\n"
        "rate-hz = 2.5\n"
        "dest=192.168.1.255\n"
        "\tport\t=\t6000\t\n"
        "broadcast = true\n"
        "format = json\n"
        "log-file = /tmp/a b#c=d.jsonl  \n"
        "log-max-kb = 10\n"
        "log-backups = 7\n"
        "no-log = false\n"
        "no-udp = false\n"
        "duration = 3\n"
        "verbose = true",  // no newline at the end of the file
        "t.conf", o);
    CHECK(!err);
    CHECK_NEAR(o.rate_hz, 2.5, 1e-12);
    CHECK(o.dest == "192.168.1.255" && o.dest_given && o.port == 6000 && o.broadcast);
    CHECK(o.format == etd::WireFormat::Json && o.log_file == "/tmp/a b#c=d.jsonl");
    CHECK(o.log_max_kb == 10 && o.log_backups == 7 && !o.no_log && !o.no_udp && o.verbose);
    CHECK_NEAR(o.duration_s, 3.0, 1e-12);
}

void test_empty_and_crlf() {
    CHECK(error_of("").empty());
    CHECK(error_of("\n\r\n  \n#only a comment").empty());

    etd::Options o;
    CHECK(!etd::parse_config("port = 6000\r\nformat = json\r\n", "t.conf", o));
    CHECK(o.port == 6000 && o.format == etd::WireFormat::Json);
}

void test_errors_name_file_and_line() {
    CHECK(error_of("\n# x\nprot = 1\n") == "t.conf:3: unknown key 'prot'");
    CHECK(error_of("--port = 1") == "t.conf:1: unknown key '--port'");
    CHECK(error_of("Port = 1") == "t.conf:1: unknown key 'Port'");
    CHECK(error_of("config = other.conf") == "t.conf:1: unknown key 'config'");
    CHECK(error_of("= 1") == "t.conf:1: unknown key ''");
    CHECK(error_of("port = 1\nverbose\n") == "t.conf:2: expected 'key = value'");
    CHECK(error_of("[udp]\nport = 1\n") == "t.conf:1: expected 'key = value'");
    CHECK(error_of("port = 1\n\nport = 1\n") == "t.conf:3: duplicate key 'port' (first set on line 1)");
    CHECK(error_of("port = 65536") == "t.conf:1: port must be an integer in 1..65535");
    CHECK(error_of("port = 5000 # inline") == "t.conf:1: port must be an integer in 1..65535");
    CHECK(error_of("port =") == "t.conf:1: port must be an integer in 1..65535");
    CHECK(error_of("log-file =") == "t.conf:1: log-file must not be empty");
    CHECK(error_of("verbose = yes") == "t.conf:1: verbose must be 'true' or 'false'");
    CHECK(error_of("\r\ndest = localhost\r\n").rfind("t.conf:2: dest: invalid IPv4 address 'localhost'", 0) == 0);
    CHECK(error_of(std::string_view("port = 1\nlog-file = a\0b\n", 24)) ==
          "t.conf:2: control characters are not allowed");
    CHECK(error_of("log-file = a\x1b[2J") == "t.conf:1: control characters are not allowed");
}

void test_failure_keeps_options() {
    etd::Options o;
    CHECK(etd::parse_config("port = 6000\nrate-hz = 0\n", "t.conf", o).has_value());
    CHECK(o.port == 5000);
    CHECK_NEAR(o.rate_hz, 1.0, 1e-12);
}

void test_load() {
    const etd_test::TempDir dir;
    const std::string path = (dir.path() / "etd.conf").string();
    etd::Options o;

    CHECK(etd::load_config_file(path, o) == "cannot open config file '" + path + "': No such file or directory");
    CHECK(etd::load_config_file(dir.path().string(), o) ==
          "config file '" + dir.path().string() + "' is not a regular file");  // a directory

    std::ofstream(path) << "port = 6001\n";
    CHECK(!etd::load_config_file(path, o));
    CHECK(o.port == 6001);

    std::ofstream(path) << "\nport = x\n";
    CHECK(etd::load_config_file(path, o) == path + ":2: port must be an integer in 1..65535");

    std::ofstream(path) << std::string(etd::kMaxConfigBytes, '\n');
    CHECK(!etd::load_config_file(path, o));
    std::ofstream(path) << std::string(etd::kMaxConfigBytes + 1, '\n');
    CHECK(etd::load_config_file(path, o) == "config file '" + path + "' is larger than 65536 bytes");
    CHECK(etd::load_config_file("/dev/zero", o).has_value());  // endless input must not hang
}

void test_example_file() {
    etd::Options o;
    CHECK(etd::load_config_file(ETD_EXAMPLE_CONFIG, o).value_or("").empty());
    CHECK(!etd::finalize_options(o));
    CHECK(o.log_file == "/var/log/embedded-telemetry/telemetry.jsonl");
}

}  // namespace

int main() {
    test_all_keys();
    test_empty_and_crlf();
    test_errors_name_file_and_line();
    test_failure_keeps_options();
    test_load();
    test_example_file();
    return etd_test::finish("config_file");
}
