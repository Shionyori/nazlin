#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

struct Options {
    std::string host = "127.0.0.1";
    int port = 8080;
    int conns = 1;
    int durationMs = 3000;
    int warmupMs = 500;
    int pipeline = 1;
    std::string path = "/hello";
};

Options parseArgs(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&]() -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", arg.c_str());
                std::exit(2);
            }
            return argv[++i];
        };
        if (arg == "--host") {
            opt.host = next();
        } else if (arg == "--port") {
            opt.port = std::atoi(next());
        } else if (arg == "--conns") {
            opt.conns = std::atoi(next());
        } else if (arg == "--duration-ms") {
            opt.durationMs = std::atoi(next());
        } else if (arg == "--warmup-ms") {
            opt.warmupMs = std::atoi(next());
        } else if (arg == "--pipeline") {
            opt.pipeline = std::max(1, std::atoi(next()));
        } else if (arg == "--path") {
            opt.path = next();
        } else if (arg == "--help") {
            std::printf("Usage: %s [--host H] [--port N] [--conns N] [--duration-ms N]\n"
                        "          [--warmup-ms N] [--pipeline N] [--path /hello]\n",
                        argv[0]);
            std::exit(0);
        } else {
            std::fprintf(stderr, "unknown argument: %s\n", arg.c_str());
            std::exit(2);
        }
    }
    return opt;
}

int connectTo(const std::string& host, int port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }

    int one = 1;
    ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        ::close(fd);
        return -1;
    }
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }

    timeval tv{};
    tv.tv_sec = 5;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

bool sendAll(int fd, const char* data, size_t len) {
    size_t offset = 0;
    while (offset < len) {
        const ssize_t n = ::send(fd, data + offset, len - offset, MSG_NOSIGNAL);
        if (n > 0) {
            offset += static_cast<size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

bool readResponses(int fd, std::string& buffer, size_t& offset, int need,
                   size_t& bytesOut, size_t& consumedOut) {
    int parsed = 0;
    char tmp[16384];
    bytesOut = 0;
    consumedOut = 0;

    while (parsed < need) {
        while (offset < buffer.size()) {
            const size_t responseStart = offset;
            const size_t headerEnd = buffer.find("\r\n\r\n", offset);
            if (headerEnd == std::string::npos) {
                break;
            }

            const size_t marker = buffer.find("Content-Length: ", offset);
            if (marker == std::string::npos || marker > headerEnd) {
                return false;
            }

            size_t bodyLen = 0;
            const size_t valueBegin = marker + std::strlen("Content-Length: ");
            for (size_t i = valueBegin; i < headerEnd && buffer[i] >= '0' && buffer[i] <= '9'; ++i) {
                bodyLen = bodyLen * 10 + static_cast<size_t>(buffer[i] - '0');
            }

            const size_t responseEnd = headerEnd + 4 + bodyLen;
            if (buffer.size() < responseEnd) {
                break;
            }

            offset = responseEnd;
            ++parsed;
            bytesOut += responseEnd - responseStart;
            consumedOut += responseEnd - responseStart;
            if (parsed == need) {
                break;
            }
        }

        if (parsed == need) {
            break;
        }

        if (offset > 65536) {
            buffer.erase(0, offset);
            offset = 0;
        }

        const ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            buffer.append(tmp, static_cast<size_t>(n));
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

struct ThreadStats {
    uint64_t requests = 0;
    uint64_t errors = 0;
    uint64_t bytes = 0;
    uint64_t latencySamples = 0;
    std::vector<uint64_t> latencyUs;
};

constexpr size_t kLatencyBuckets = 50001;
constexpr size_t kMaxLatencyUs = 50000;

uint64_t readProcCpuTicks() {
    FILE* f = std::fopen("/proc/self/stat", "r");
    if (!f) {
        return 0;
    }
    char line[4096];
    if (!std::fgets(line, sizeof(line), f)) {
        std::fclose(f);
        return 0;
    }
    std::fclose(f);

    // comm 字段可能包含空格，跳过右括号之后再按字段解析
    char* p = std::strrchr(line, ')');
    if (!p) {
        return 0;
    }
    ++p;
    // 当前 p 指向 state（字段 3），utime/stime 是字段 14/15
    unsigned long long utime = 0, stime = 0;
    int field = 3;
    char* tok = std::strtok(p, " ");
    while (tok) {
        if (field == 14) {
            utime = std::strtoull(tok, nullptr, 10);
        } else if (field == 15) {
            stime = std::strtoull(tok, nullptr, 10);
            break;
        }
        ++field;
        tok = std::strtok(nullptr, " ");
    }
    return utime + stime;
}

}

int main(int argc, char** argv) {
    const Options opt = parseArgs(argc, argv);

    if (opt.conns <= 0 || opt.durationMs <= 0) {
        std::fprintf(stderr, "invalid --conns or --duration-ms\n");
        return 2;
    }

    const std::string singleRequest =
        "GET " + opt.path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    std::string batchRequest;
    batchRequest.reserve(singleRequest.size() * static_cast<size_t>(opt.pipeline));
    for (int i = 0; i < opt.pipeline; ++i) {
        batchRequest += singleRequest;
    }

    std::vector<int> fds(static_cast<size_t>(opt.conns), -1);
    for (int i = 0; i < opt.conns; ++i) {
        fds[static_cast<size_t>(i)] = connectTo(opt.host, opt.port);
        if (fds[static_cast<size_t>(i)] < 0) {
            std::fprintf(stderr, "connect failed for connection %d\n", i);
            for (int fd : fds) {
                if (fd >= 0) {
                    ::close(fd);
                }
            }
            return 1;
        }
    }

    const uint64_t cpuStartTicks = readProcCpuTicks();
    const Clock::time_point t0 = Clock::now();
    const Clock::time_point warmupEnd = t0 + std::chrono::milliseconds(opt.warmupMs);
    const Clock::time_point measureEnd = warmupEnd + std::chrono::milliseconds(opt.durationMs);

    std::vector<ThreadStats> stats(static_cast<size_t>(opt.conns));
    std::vector<std::thread> workers;
    workers.reserve(static_cast<size_t>(opt.conns));

    for (int idx = 0; idx < opt.conns; ++idx) {
        workers.emplace_back([&, idx]() {
            const int fd = fds[static_cast<size_t>(idx)];
            ThreadStats& st = stats[static_cast<size_t>(idx)];
            std::string buffer;
            buffer.reserve(65536);
            size_t offset = 0;

            auto runBatch = [&](bool record) -> bool {
                const auto begin = Clock::now();
                if (!sendAll(fd, batchRequest.data(), batchRequest.size())) {
                    return false;
                }
                size_t bytes = 0, consumed = 0;
                if (!readResponses(fd, buffer, offset, opt.pipeline, bytes, consumed)) {
                    return false;
                }
                const auto end = Clock::now();
                if (record) {
                    st.requests += static_cast<uint64_t>(opt.pipeline);
                    st.bytes += bytes;
                    const auto us = static_cast<uint64_t>(
                        std::chrono::duration_cast<std::chrono::microseconds>(end - begin).count());
                    ++st.latencySamples;
                    if (us <= kMaxLatencyUs) {
                        ++st.latencyUs[us];
                    }
                }
                return true;
            };

            while (Clock::now() < warmupEnd) {
                if (!runBatch(false)) {
                    ++st.errors;
                    return;
                }
            }

            st.latencyUs.assign(kLatencyBuckets, 0);
            while (Clock::now() < measureEnd) {
                if (!runBatch(true)) {
                    ++st.errors;
                    return;
                }
            }
        });
    }

    for (auto& w : workers) {
        w.join();
    }

    const uint64_t cpuEndTicks = readProcCpuTicks();
    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        measureEnd - warmupEnd).count();

    for (int fd : fds) {
        ::close(fd);
    }

    uint64_t totalRequests = 0;
    uint64_t totalErrors = 0;
    uint64_t totalBytes = 0;
    uint64_t totalSamples = 0;
    std::vector<uint64_t> mergedLatency(kLatencyBuckets, 0);

    for (const ThreadStats& st : stats) {
        totalRequests += st.requests;
        totalErrors += st.errors;
        totalBytes += st.bytes;
        totalSamples += st.latencySamples;
        for (size_t i = 0; i < st.latencyUs.size(); ++i) {
            mergedLatency[i] += st.latencyUs[i];
        }
    }

    const double seconds = static_cast<double>(elapsed) / 1e6;
    const double rps = seconds > 0 ? static_cast<double>(totalRequests) / seconds : 0.0;
    const double mbps = seconds > 0
                            ? static_cast<double>(totalBytes) / seconds / (1024.0 * 1024.0)
                            : 0.0;

    auto percentile = [&](double p) -> uint64_t {
        if (totalSamples == 0) {
            return 0;
        }
        const uint64_t target = static_cast<uint64_t>(
            static_cast<double>(totalSamples) * p);
        uint64_t sum = 0;
        for (size_t i = 0; i < mergedLatency.size(); ++i) {
            sum += mergedLatency[i];
            if (sum >= target) {
                return i;
            }
        }
        return kMaxLatencyUs;
    };

    const long ticksPerSecond = ::sysconf(_SC_CLK_TCK);
    const double cpuSeconds = ticksPerSecond > 0
                                  ? static_cast<double>(cpuEndTicks - cpuStartTicks) /
                                        static_cast<double>(ticksPerSecond)
                                  : 0.0;
    const double totalWall = static_cast<double>(opt.warmupMs + opt.durationMs) / 1000.0;
    const double cpuPercent = totalWall > 0 ? cpuSeconds / totalWall * 100.0 : 0.0;

    std::printf(
        "conns=%d pipeline=%d reqs=%llu errors=%llu rps=%.0f MB/s=%.2f "
        "lat_us[p50=%llu p90=%llu p99=%llu max=%llu samples=%llu] "
        "client_cpu=%.2fs(%.0f%%)\n",
        opt.conns, opt.pipeline,
        static_cast<unsigned long long>(totalRequests),
        static_cast<unsigned long long>(totalErrors),
        rps, mbps,
        static_cast<unsigned long long>(percentile(0.50)),
        static_cast<unsigned long long>(percentile(0.90)),
        static_cast<unsigned long long>(percentile(0.99)),
        static_cast<unsigned long long>(percentile(1.0)),
        static_cast<unsigned long long>(totalSamples),
        cpuSeconds, cpuPercent);
    std::fflush(stdout);

    return totalErrors == 0 ? 0 : 2;
}
