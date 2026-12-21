#include "test_common.h"
#include "core/timerqueue.h"

#include <poll.h>

#include <cerrno>
#include <chrono>
#include <vector>

namespace {

using std::chrono::milliseconds;
using std::chrono::steady_clock;

bool waitReadable(int fd, int timeoutMs)
{
    struct pollfd pfd{};
    pfd.fd = fd;
    pfd.events = POLLIN;

    int rc;
    do
    {
        rc = ::poll(&pfd, 1, timeoutMs);
    } while (rc < 0 && errno == EINTR);

    return rc > 0 && (pfd.revents & POLLIN) != 0;
}

void testRunAfter()
{
    TimerQueue timers;
    int calls = 0;
    const auto start = steady_clock::now();

    timers.runAfter(milliseconds(30), [&]() { ++calls; });

    REQUIRE(waitReadable(timers.fd(), 500));
    timers.handleRead();

    const auto elapsed = std::chrono::duration_cast<milliseconds>(
        steady_clock::now() - start).count();

    CHECK(calls == 1);
    CHECK(elapsed >= 20);
}

void testCancel()
{
    TimerQueue timers;
    int calls = 0;

    const TimerQueue::TimerId id =
        timers.runAfter(milliseconds(30), [&]() { ++calls; });
    timers.cancel(id);

    CHECK(!waitReadable(timers.fd(), 80));
    CHECK(calls == 0);
}

void testCancelOneOfTwo()
{
    TimerQueue timers;
    int firstCalls = 0;
    int secondCalls = 0;

    timers.runAfter(milliseconds(20), [&]() { ++firstCalls; });
    const TimerQueue::TimerId second =
        timers.runAfter(milliseconds(40), [&]() { ++secondCalls; });
    timers.cancel(second);

    REQUIRE(waitReadable(timers.fd(), 500));
    timers.handleRead();

    CHECK(firstCalls == 1);
    CHECK(secondCalls == 0);
}

void testRunEveryAndSelfCancel()
{
    TimerQueue timers;
    TimerQueue::TimerId id = 0;
    int calls = 0;

    id = timers.runEvery(milliseconds(20), [&]() {
        ++calls;
        if (calls == 3)
        {
            timers.cancel(id);
        }
    });

    const auto deadline = steady_clock::now() + milliseconds(1000);
    while (calls < 3 && steady_clock::now() < deadline)
    {
        if (waitReadable(timers.fd(), 100))
        {
            timers.handleRead();
        }
    }

    CHECK(calls == 3);
    CHECK(!waitReadable(timers.fd(), 100));
}

void testCallbackCancelsAnother()
{
    TimerQueue timers;
    TimerQueue::TimerId secondId = 0;
    int firstCalls = 0;
    int secondCalls = 0;

    timers.runAfter(milliseconds(10), [&]() {
        ++firstCalls;
        timers.cancel(secondId);
    });
    secondId = timers.runAfter(milliseconds(30), [&]() { ++secondCalls; });

    REQUIRE(waitReadable(timers.fd(), 500));
    timers.handleRead();

    CHECK(firstCalls == 1);
    CHECK(secondCalls == 0);
}

void testManyTimers()
{
    TimerQueue timers;
    int calls = 0;

    for (int i = 0; i < 100; ++i)
    {
        timers.runAfter(milliseconds(0), [&]() { ++calls; });
    }

    REQUIRE(waitReadable(timers.fd(), 500));
    timers.handleRead();

    CHECK(calls == 100);
}

void testAddEarlierRearms()
{
    TimerQueue timers;
    std::vector<int> order;

    timers.runAfter(milliseconds(80), [&]() { order.push_back(2); });
    timers.runAfter(milliseconds(10), [&]() { order.push_back(1); });

    REQUIRE(waitReadable(timers.fd(), 500));
    timers.handleRead();
    CHECK(order.size() == 1);
    CHECK(!order.empty() && order[0] == 1);

    REQUIRE(waitReadable(timers.fd(), 500));
    timers.handleRead();
    CHECK(order.size() == 2);
    CHECK(order.size() == 2 && order[1] == 2);
}

void testCancelEarliestRearms()
{
    TimerQueue timers;
    int firstCalls = 0;
    int secondCalls = 0;

    const TimerQueue::TimerId first =
        timers.runAfter(milliseconds(20), [&]() { ++firstCalls; });
    timers.runAfter(milliseconds(60), [&]() { ++secondCalls; });

    timers.cancel(first);
    const auto start = steady_clock::now();

    REQUIRE(waitReadable(timers.fd(), 500));
    timers.handleRead();
    const auto elapsed = std::chrono::duration_cast<milliseconds>(
        steady_clock::now() - start).count();

    CHECK(firstCalls == 0);
    CHECK(secondCalls == 1);
    CHECK(elapsed >= 35);
}

void testCallbackAddsTimer()
{
    TimerQueue timers;
    std::vector<int> order;

    timers.runAfter(milliseconds(10), [&]() {
        order.push_back(1);
        timers.runAfter(milliseconds(10), [&]() { order.push_back(2); });
    });

    REQUIRE(waitReadable(timers.fd(), 500));
    timers.handleRead();
    CHECK(order.size() == 1);
    CHECK(!order.empty() && order[0] == 1);

    REQUIRE(waitReadable(timers.fd(), 500));
    timers.handleRead();
    CHECK(order.size() == 2);
    CHECK(order.size() == 2 && order[1] == 2);
}

} // namespace

int main()
{
    testRunAfter();
    testCancel();
    testCancelOneOfTwo();
    testRunEveryAndSelfCancel();
    testCallbackCancelsAnother();
    testManyTimers();
    testAddEarlierRearms();
    testCancelEarliestRearms();
    testCallbackAddsTimer();

    return testFailureCount() == 0 ? 0 : 1;
}