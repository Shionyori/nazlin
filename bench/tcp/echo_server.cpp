#include "base/logger.h"
#include "tcp/tcpserver.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace {

struct Options {
    int port = 18080;
    size_t threads = 0;
    long long idleMs = 60000;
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
        } else if (arg == "--idle-ms") {
            opt.idleMs = std::atoll(next());
        } else if (arg == "--seconds") {
            opt.seconds = std::atoi(next());
        } else if (arg == "--help") {
            std::printf("Usage: %s [--port N] [--threads N] [--idle-ms N] [--seconds N]\n",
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

    Logger::setLevel(LogLevel::Warn);

    TcpServer server(opt.threads);
    server.setConnectionCallback([idleMs = opt.idleMs](Connection* conn) {
        if (conn->connected()) {
            conn->setIdleTimeout(std::chrono::milliseconds(idleMs));
        }
    });
    server.setMessageCallback([](Connection* conn, Buffer* buffer) {
        if (buffer->readableBytes() == 0) {
            return;
        }
        conn->send(std::string(buffer->peek(), buffer->readableBytes()));
        buffer->retrieveAll();
    });

    if (!server.start("127.0.0.1", opt.port)) {
        std::fprintf(stderr, "tcp server start failed on port %d\n", opt.port);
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
