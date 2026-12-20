#include "base/logger.h"
#include "http/httpserver.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace {

struct Options {
    int port = 8080;
    size_t threads = 0;
    long long keepAliveMs = 60000;
    long long requestTimeoutMs = 10000;
    size_t bodySize = 14;
    int seconds = 0;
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
        if (arg == "--port") {
            opt.port = std::atoi(next());
        } else if (arg == "--threads") {
            opt.threads = static_cast<size_t>(std::strtoull(next(), nullptr, 10));
        } else if (arg == "--keepalive-ms") {
            opt.keepAliveMs = std::atoll(next());
        } else if (arg == "--request-timeout-ms") {
            opt.requestTimeoutMs = std::atoll(next());
        } else if (arg == "--body-size") {
            opt.bodySize = static_cast<size_t>(std::strtoull(next(), nullptr, 10));
        } else if (arg == "--seconds") {
            opt.seconds = std::atoi(next());
        } else if (arg == "--help") {
            std::printf("Usage: %s [--port N] [--threads N] [--keepalive-ms N]\n"
                        "          [--request-timeout-ms N] [--body-size N] [--seconds N]\n",
                        argv[0]);
            std::exit(0);
        } else {
            std::fprintf(stderr, "unknown argument: %s\n", arg.c_str());
            std::exit(2);
        }
    }
    return opt;
}

}

int main(int argc, char** argv) {
    const Options opt = parseArgs(argc, argv);

    // 压测时关闭 info 日志，避免日志锁和 I/O 干扰结果
    Logger::setLevel(LogLevel::Warn);

    HttpServer server(opt.threads);
    server.setKeepAliveTimeout(std::chrono::milliseconds(opt.keepAliveMs));
    server.setRequestTimeout(std::chrono::milliseconds(opt.requestTimeoutMs));

    const std::string body(opt.bodySize, 'x');
    server.addRouteCallback("/hello", [body](const HttpRequest&, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setContentType("text/plain; charset=utf-8");
        response.setBody(body);
    });

    if (!server.start("127.0.0.1", opt.port)) {
        std::fprintf(stderr, "server start failed on port %d\n", opt.port);
        return 1;
    }

    std::thread stopper;
    if (opt.seconds > 0) {
        stopper = std::thread([&server, seconds = opt.seconds]() {
            std::this_thread::sleep_for(std::chrono::seconds(seconds));
            server.stop();
        });
    }

    std::printf("READY %d\n", opt.port);
    std::fflush(stdout);

    server.run();

    if (stopper.joinable()) {
        stopper.join();
    }
    return 0;
}
