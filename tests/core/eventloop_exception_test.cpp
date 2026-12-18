#include "core/eventloop.h"
#include "test_common.h"

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

using std::chrono::milliseconds;

int main()
{
    EventLoop loop;

    std::atomic<int> batchCalls{0};
    std::atomic<bool> afterBatchRan{false};
    std::atomic<bool> timerFired{false};
    std::atomic<bool> nestedRan{false};

    std::thread runner([&]() { loop.loop(); });

    // 同一批次：正常 -> 抛异常 -> 正常。异常不能中断同批次剩下的 functor
    loop.queueInLoop([&]() { ++batchCalls; });
    loop.queueInLoop([]() { throw std::runtime_error("pending functor boom"); });
    loop.queueInLoop([&]() { ++batchCalls; });

    CHECK(waitFor([&]() { return batchCalls.load() == 2; }, 1000));

    // loop 没有被异常终止，后续任务照常执行
    loop.queueInLoop([&]() { afterBatchRan = true; });
    CHECK(waitFor([&]() { return afterBatchRan.load(); }, 1000));

    // 事件分发仍然完整：定时器还能触发，且在 functor 里再入队也还能执行
    loop.runInLoop([&]() {
        loop.runAfter(milliseconds(20), [&]() {
            timerFired = true;
            loop.queueInLoop([&]() { nestedRan = true; });
        });
    });

    CHECK(waitFor([&]() { return timerFired.load(); }, 1000));
    CHECK(waitFor([&]() { return nestedRan.load(); }, 1000));

    loop.quit();
    runner.join();

    return testFailureCount() == 0 ? 0 : 1;
}
