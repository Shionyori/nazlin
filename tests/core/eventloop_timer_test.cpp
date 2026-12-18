#include "core/eventloop.h"
#include "test_common.h"

#include <atomic>
#include <chrono>
#include <thread>

namespace {

using std::chrono::milliseconds;

} // namespace

int main()
{
    EventLoop loop;

    std::atomic<int> afterCalls{0};
    std::atomic<int> everyCalls{0};
    std::atomic<bool> canceledFired{false};

    std::thread runner([&]() { loop.loop(); });

    // runAfter/runEvery 只能在 loop 线程调用，所以用 runInLoop 投递
    loop.runInLoop([&]() {
        loop.runAfter(milliseconds(30), [&]() { ++afterCalls; });

        const EventLoop::TimerId canceled =
            loop.runAfter(milliseconds(100), [&]() { canceledFired = true; });
        loop.cancelTimer(canceled);

        loop.runEvery(milliseconds(20), [&]() { ++everyCalls; });
    });

    CHECK(waitFor([&]() {
        return afterCalls.load() == 1 && everyCalls.load() >= 2;
    }, 1000));

    loop.quit();
    runner.join();

    CHECK(afterCalls.load() == 1);
    CHECK(everyCalls.load() >= 2);
    CHECK(!canceledFired.load());

    return testFailureCount() == 0 ? 0 : 1;
}