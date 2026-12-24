/**
 * @file main.cpp
 * @brief embedded-telemetry-daemon entry point: CLI parsing, wiring and graceful shutdown.
 */
#include "collector.hpp"
#include "config_file.hpp"
#include "options.hpp"
#include "rolling_logger.hpp"
#include "telemetry_data.hpp"
#include "udp_sender.hpp"

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <unistd.h>
#include <csignal>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

/// Process exit codes (values follow BSD sysexits.h conventions).
enum class ExitCode : std::uint8_t {
    Ok = 0,         ///< Normal termination, including SIGINT/SIGTERM shutdown.
    Usage = 64,     ///< Invalid command line or configuration file (EX_USAGE).
    Software = 70,  ///< Unexpected internal error (EX_SOFTWARE).
    OsError = 71,   ///< Socket/pipe/thread creation failed (EX_OSERR).
};

[[nodiscard]] int to_int(ExitCode c) noexcept {
    return static_cast<int>(c);
}

// ---- Signal handling (async-signal-safe: lock-free atomic + write(2) only) ----

static_assert(std::atomic<bool>::is_always_lock_free, "signal flag must be lock-free");
std::atomic<bool> g_stop{false};
std::atomic<int> g_wake_fd{-1};
static_assert(std::atomic<int>::is_always_lock_free, "wake fd must be lock-free");

extern "C" void on_signal(int /*signo*/) {
    const int saved_errno = errno;
    g_stop.store(true);
    const int fd = g_wake_fd.load();
    if (fd >= 0) {
        const char byte = 1;
        // Non-blocking; if the pipe is full the reader is already being woken.
        const ssize_t rc = ::write(fd, &byte, 1);
        static_cast<void>(rc);
    }
    errno = saved_errno;
}

/// RAII owner of a file descriptor.
class UniqueFd {
public:
    UniqueFd() noexcept = default;
    explicit UniqueFd(int fd) noexcept : fd_(fd) {}
    ~UniqueFd() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }
    UniqueFd(UniqueFd&& o) noexcept : fd_(o.fd_) { o.fd_ = -1; }
    UniqueFd& operator=(UniqueFd&& o) noexcept {
        if (this != &o) {
            UniqueFd tmp(std::move(o));
            std::swap(fd_, tmp.fd_);
        }
        return *this;
    }
    UniqueFd(const UniqueFd&) = delete;
    UniqueFd& operator=(const UniqueFd&) = delete;
    [[nodiscard]] int get() const noexcept { return fd_; }

private:
    int fd_{-1};
};

// ---- CLI ----------------------------------------------------------------------

void print_usage(std::FILE* out) {
    std::fprintf(out,
                 "Usage: embedded-telemetry-daemon [options]\n"
                 "\n"
                 "Samples CPU, memory, load and network statistics, records them as JSON lines\n"
                 "and streams them over UDP to a ground station.\n"
                 "\n"
                 "Options:\n"
                 "  --config <path>      read 'key = value' settings from a file; other options override it\n"
                 "  --rate-hz <hz>       sampling rate, 0.000001..1000          (default 1)\n"
                 "  --dest <ipv4>        UDP destination address                (default 127.0.0.1)\n"
                 "  --port <port>        UDP destination port, 1..65535         (default 5000)\n"
                 "  --broadcast          enable SO_BROADCAST (e.g. --dest 192.168.1.255)\n"
                 "  --format <fmt>       UDP payload: binary | json             (default binary)\n"
                 "  --log-file <path>    JSON-lines log file                    (default telemetry.jsonl)\n"
                 "  --log-max-kb <kb>    rotate log above this size, >= 1       (default 1024)\n"
                 "  --log-backups <n>    rotated files to keep, 0..100          (default 3)\n"
                 "  --no-log             disable file logging\n"
                 "  --no-udp             disable the UDP downlink\n"
                 "  --duration <s>       stop after s seconds (max 1e9), 0 = run forever (default 0)\n"
                 "  --verbose            print one status line per second to stderr\n"
                 "  --help               show this help and exit\n"
                 "  --version            show version and exit\n"
                 "\n"
                 "Switches also accept =true or =false, e.g. --no-log=false to override the file.\n"
                 "\n"
                 "Exit codes: 0 ok, 64 usage or configuration error, 70 internal error, 71 OS resource error.\n");
}

/// Result of parsing: options, or an exit code for --help/--version/errors.
struct ParseOutcome {
    std::optional<etd::Options> opts;
    ExitCode exit{ExitCode::Ok};
};

[[nodiscard]] ParseOutcome usage_error(const std::string& msg) {
    std::fprintf(stderr, "error: %s\nTry 'embedded-telemetry-daemon --help'.\n", msg.c_str());
    return {std::nullopt, ExitCode::Usage};
}

[[nodiscard]] ParseOutcome parse_args(int argc, char** argv) {
    etd::Options o;
    std::optional<std::string> config_path;
    std::vector<std::pair<std::string, std::string>> given;  // command-line options, re-applied on top of the file
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        std::optional<std::string> inline_value;
        if (const auto eq = arg.find('='); arg.rfind("--", 0) == 0 && eq != std::string::npos) {
            inline_value = arg.substr(eq + 1);
            arg.resize(eq);
        }
        auto value = [&]() -> std::optional<std::string> {
            if (inline_value) {
                return inline_value;
            }
            if (i + 1 < argc) {
                return std::string(argv[++i]);
            }
            return std::nullopt;
        };

        if (arg == "--help" || arg == "-h") {
            print_usage(stdout);
            return {std::nullopt, ExitCode::Ok};
        }
        if (arg == "--version") {
            std::printf("embedded-telemetry-daemon %s (wire format v%u)\n", ETD_VERSION,
                        static_cast<unsigned>(etd::wire::kVersion));
            return {std::nullopt, ExitCode::Ok};
        }
        if (arg == "--config") {
            config_path = value();
            if (!config_path) {
                return usage_error(arg + " requires a value");
            }
            continue;
        }
        const std::string name = arg.rfind("--", 0) == 0 ? arg.substr(2) : std::string();
        const etd::OptionKind kind = etd::option_kind(name);
        if (kind == etd::OptionKind::Unknown) {
            return usage_error("unknown option '" + arg + "'");
        }
        const auto v = kind == etd::OptionKind::Flag ? std::optional(inline_value.value_or("true")) : value();
        if (!v) {
            return usage_error(arg + " requires a value");
        }
        if (const auto err = etd::set_option(o, name, *v, arg)) {
            return usage_error(*err);
        }
        given.emplace_back(name, *v);
    }

    if (config_path) {
        o = etd::Options{};
        if (const auto err = etd::load_config_file(*config_path, o)) {
            return usage_error(*err);
        }
        for (const auto& [name, v] : given) {
            if (const auto err = etd::set_option(o, name, v, "--" + name)) {
                return usage_error(*err);
            }
        }
    }
    if (const auto err = etd::finalize_options(o)) {
        return usage_error(config_path ? *err + " (settings from '" + *config_path + "' and the command line)" : *err);
    }
    return {o, ExitCode::Ok};
}

/// Block or unblock SIGINT/SIGTERM for the calling thread.
void set_shutdown_signals_blocked(bool blocked) {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    if (const int rc = pthread_sigmask(blocked ? SIG_BLOCK : SIG_UNBLOCK, &set, nullptr); rc != 0) {
        throw std::system_error(rc, std::generic_category(), "pthread_sigmask");
    }
}

[[nodiscard]] UniqueFd install_signal_handlers() {
    int fds[2] = {-1, -1};
    if (::pipe2(fds, O_NONBLOCK | O_CLOEXEC) != 0) {
        throw std::system_error(errno, std::generic_category(), "pipe2");
    }
    UniqueFd read_end(fds[0]);
    g_wake_fd.store(fds[1]);  // write end intentionally lives until process exit

    struct sigaction sa {};
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    for (const int sig : {SIGINT, SIGTERM}) {
        if (::sigaction(sig, &sa, nullptr) != 0) {
            throw std::system_error(errno, std::generic_category(), "sigaction");
        }
    }
    return read_end;
}

/// Runtime status shared between the collector thread and the main thread.
struct Status {
    std::atomic<std::uint64_t> samples{0};
    std::atomic<std::uint64_t> last_seq{0};
    std::atomic<double> last_cpu{0.0};
    std::atomic<bool> udp_error_reported{false};
};

void print_status(const char* prefix, const Status& st, const etd::UdpSender* udp, const etd::RollingLogger* log,
                  const etd::Collector& col) {
    std::fprintf(stderr, "%s samples=%" PRIu64 " seq=%" PRIu64 " cpu=%.1f%% read_fail=%" PRIu64, prefix,
                 st.samples.load(), st.last_seq.load(), st.last_cpu.load(), col.read_failures());
    if (udp != nullptr) {
        std::fprintf(stderr, " | udp sent=%" PRIu64 " dropped=%" PRIu64 " err=%" PRIu64, udp->sent(), udp->dropped(),
                     udp->errors());
    }
    if (log != nullptr) {
        std::fprintf(stderr, " | log lines=%" PRIu64 " rot=%" PRIu64 " err=%" PRIu64 " overflow=%" PRIu64,
                     log->file().lines_written(), log->file().rotations(), log->file().errors(),
                     log->queue_overflows());
    }
    std::fputc('\n', stderr);
}

int run(const etd::Options& o) {
    UniqueFd wake = install_signal_handlers();

    std::unique_ptr<etd::UdpSender> udp;
    if (!o.no_udp) {
        udp = std::make_unique<etd::UdpSender>(etd::UdpConfig{o.dest, o.port, o.broadcast});
    }
    std::unique_ptr<etd::RollingLogger> logger;
    if (!o.no_log) {
        etd::LoggerConfig lcfg;
        lcfg.path = o.log_file;
        lcfg.max_bytes = o.log_max_kb * 1024U;
        lcfg.backups = o.log_backups;
        logger = std::make_unique<etd::RollingLogger>(lcfg);
    }

    Status status;
    const etd::WireFormat fmt = o.format;
    etd::UdpSender* const udp_ptr = udp.get();
    etd::RollingLogger* const log_ptr = logger.get();

    // Runs on the collector thread: non-blocking UDP send + O(1) enqueue for the logger.
    auto sink = [&status, fmt, udp_ptr, log_ptr](const etd::TelemetrySample& s) {
        status.samples.fetch_add(1);
        status.last_seq.store(s.seq);
        status.last_cpu.store(s.cpu_percent);
        if (udp_ptr != nullptr) {
            etd::SendResult r{};
            if (fmt == etd::WireFormat::Binary) {
                const etd::Packet pkt = etd::encode_binary(s);
                r = udp_ptr->send(pkt.data(), pkt.size());
            } else {
                const std::string line = etd::to_json_line(s);
                r = udp_ptr->send(line.data(), line.size());
            }
            if (r == etd::SendResult::Error && !status.udp_error_reported.exchange(true)) {
                std::fprintf(stderr, "udp: send failed: %s (further errors counted silently)\n",
                             std::strerror(udp_ptr->last_errno()));
            }
        }
        if (log_ptr != nullptr) {
            log_ptr->submit(s);
        }
    };

    etd::Collector collector(etd::CollectorConfig{o.rate_hz, "/proc"}, sink);

    // Worker threads inherit a mask with SIGINT/SIGTERM blocked, so signals are
    // always delivered to the main thread, which owns the shutdown sequence.
    set_shutdown_signals_blocked(true);
    if (logger) {
        logger->start();
    }
    collector.start();
    set_shutdown_signals_blocked(false);

    const char* const fmt_name = fmt == etd::WireFormat::Binary ? " (binary)" : " (json)";
    std::fprintf(stderr, "embedded-telemetry-daemon %s: %.3g Hz, udp=%s, log=%s\n", ETD_VERSION, o.rate_hz,
                 udp ? (o.dest + ":" + std::to_string(o.port) + fmt_name).c_str() : "off",
                 logger ? o.log_file.c_str() : "off");

    using clock = std::chrono::steady_clock;
    const auto started = clock::now();
    const bool bounded = o.duration_s > 0.0;
    const auto deadline =
        started + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(o.duration_s));

    auto next_status = started + std::chrono::seconds(1);

    while (!g_stop.load()) {
        const auto now = clock::now();
        if (bounded && now >= deadline) {
            break;
        }
        if (o.verbose && now >= next_status) {
            print_status("status:", status, udp_ptr, log_ptr, collector);
            next_status += std::chrono::seconds(1);
        }
        auto wake_at = o.verbose ? next_status : now + std::chrono::seconds(1);
        if (bounded) {
            wake_at = std::min(wake_at, deadline);
        }
        const auto timeout = std::chrono::ceil<std::chrono::milliseconds>(wake_at - now);
        pollfd pfd{wake.get(), POLLIN, 0};
        if (::poll(&pfd, 1, static_cast<int>(timeout.count())) < 0 && errno != EINTR) {
            throw std::system_error(errno, std::generic_category(), "poll");
        }
    }

    // Ordered shutdown: stop producing, then drain the log queue.
    collector.stop();
    if (logger) {
        logger->stop();
    }
    print_status(g_stop.load() ? "shutdown (signal):" : "shutdown (duration):", status, udp_ptr, log_ptr, collector);
    return to_int(ExitCode::Ok);
}

}  // namespace

int main(int argc, char** argv) {
    const ParseOutcome parsed = parse_args(argc, argv);
    if (!parsed.opts) {
        return to_int(parsed.exit);
    }
    try {
        return run(*parsed.opts);
    } catch (const std::system_error& e) {
        std::fprintf(stderr, "fatal: %s\n", e.what());
        return to_int(ExitCode::OsError);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "fatal: %s\n", e.what());
        return to_int(ExitCode::Software);
    }
}
