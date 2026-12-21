#include "core/buffer.h"
#include "core/eventloop.h"
#include "core/timerqueue.h"
#include "http/httpcontext.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

volatile uint64_t g_sink = 0;

template <typename T>
inline void doNotOptimize(const T& value) {
    asm volatile("" : : "r,m"(value) : "memory");
}

template <typename F>
void measure(const char* name, int durationMs, F&& fn) {
    // 预热，避免首次分配和分支预测影响结果
    const auto warmupEnd = Clock::now() + std::chrono::milliseconds(50);
    while (Clock::now() < warmupEnd) {
        for (int i = 0; i < 64; ++i) {
            fn();
        }
    }

    const auto begin = Clock::now();
    const auto deadline = begin + std::chrono::milliseconds(durationMs);
    uint64_t ops = 0;
    while (true) {
        for (int i = 0; i < 64; ++i) {
            fn();
            ++ops;
        }
        if (Clock::now() >= deadline) {
            break;
        }
    }
    const auto end = Clock::now();

    const double nsPerOp =
        static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count()) /
        static_cast<double>(ops);
    const double mops = nsPerOp > 0.0 ? 1000.0 / nsPerOp : 0.0;
    std::printf("%s\t%.2f\t%.2f\n", name, nsPerOp, mops);
    std::fflush(stdout);
}

int parseDuration(int argc, char** argv) {
    int durationMs = 300;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--duration-ms" && i + 1 < argc) {
            durationMs = std::atoi(argv[++i]);
        } else if (arg == "--help") {
            std::printf("Usage: %s [--duration-ms N]\n", argv[0]);
            std::exit(0);
        } else {
            std::fprintf(stderr, "unknown argument: %s\n", arg.c_str());
            std::exit(2);
        }
    }
    if (durationMs <= 0) {
        durationMs = 300;
    }
    return durationMs;
}

}

int main(int argc, char** argv) {
    const int durationMs = parseDuration(argc, argv);

    {
        Buffer buffer;
        const char data[] = "hello world, buffer!";
        measure("buffer_append_retrieve", durationMs, [&]() {
            buffer.append(data, sizeof(data) - 1);
            g_sink += buffer.readableBytes();
            buffer.retrieveAll();
        });
    }

    {
        Buffer buffer;
        std::string payload(4096, 'a');
        payload += "\r\n";
        buffer.append(payload);
        measure("buffer_find_crlf_4k", durationMs, [&]() {
            const char* crlf = buffer.findCRLF();
            doNotOptimize(crlf);
        });
    }

    {
        Buffer buffer;
        HttpContext context;
        const std::string request = "GET /hello HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
        measure("http_parse_get", durationMs, [&]() {
            context.reset();
            buffer.append(request);
            const auto result = context.parseRequest(&buffer);
            g_sink += static_cast<uint64_t>(context.getAll()) +
                      static_cast<uint64_t>(result == HttpContext::ParseResult::Ok);
        });
    }

    {
        Buffer buffer;
        HttpContext context;
        const std::string request =
            "POST /echo HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 1024\r\n\r\n" +
            std::string(1024, 'x');
        measure("http_parse_post_1k", durationMs, [&]() {
            context.reset();
            buffer.append(request);
            const auto result = context.parseRequest(&buffer);
            g_sink += static_cast<uint64_t>(context.getAll()) +
                      static_cast<uint64_t>(result == HttpContext::ParseResult::Ok);
        });
    }

    {
        TimerQueue timerQueue;
        measure("timerqueue_add_cancel", durationMs, [&]() {
            const auto id = timerQueue.runAfter(std::chrono::hours(1), []() {});
            timerQueue.cancel(id);
            g_sink += id;
        });
    }

    {
        TimerQueue timerQueue;
        timerQueue.runAfter(std::chrono::hours(1000), []() {});

        std::vector<TimerQueue::TimerId> ids;
        ids.reserve(32);
        for (int i = 0; i < 32; ++i) {
            ids.push_back(timerQueue.runAfter(std::chrono::hours(1001), []() {}));
        }

        size_t cursor = 0;
        measure("timerqueue_refresh_non_earliest", durationMs, [&]() {
            timerQueue.cancel(ids[cursor]);
            ids[cursor] = timerQueue.runAfter(std::chrono::hours(1001), []() {});
            g_sink += ids[cursor];
            cursor = (cursor + 1) % ids.size();
        });
    }

    {
        EventLoop loop;
        std::atomic<bool> done{false};
        std::thread runner([&]() { loop.loop(); });
        loop.runInLoop([&]() {
            measure("eventloop_run_in_loop", durationMs, [&]() {
                loop.runInLoop([]() { ++g_sink; });
            });
            done.store(true, std::memory_order_release);
        });
        while (!done.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loop.quit();
        runner.join();
    }

    {
        EventLoop loop;
        std::thread runner([&]() { loop.loop(); });

        std::atomic<uint64_t> executed{0};
        constexpr int kBatch = 256;
        const auto warmupEnd = Clock::now() + std::chrono::milliseconds(50);
        auto runBatch = [&]() {
            const uint64_t target = executed.load(std::memory_order_relaxed) + kBatch;
            for (int i = 0; i < kBatch; ++i) {
                loop.queueInLoop([&executed]() {
                    executed.fetch_add(1, std::memory_order_relaxed);
                });
            }
            while (executed.load(std::memory_order_acquire) < target) {
                std::this_thread::yield();
            }
        };

        while (Clock::now() < warmupEnd) {
            runBatch();
        }

        const auto begin = Clock::now();
        const auto deadline = begin + std::chrono::milliseconds(durationMs);
        uint64_t ops = 0;
        while (Clock::now() < deadline) {
            runBatch();
            ops += kBatch;
        }
        const auto end = Clock::now();

        loop.quit();
        runner.join();

        const double nsPerOp =
            static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count()) /
            static_cast<double>(ops);
        const double mops = nsPerOp > 0.0 ? 1000.0 / nsPerOp : 0.0;
        std::printf("eventloop_queue_in_loop_cross_thread\t%.2f\t%.2f\n", nsPerOp, mops);
        std::fflush(stdout);
    }

    doNotOptimize(g_sink);
    return 0;
}
