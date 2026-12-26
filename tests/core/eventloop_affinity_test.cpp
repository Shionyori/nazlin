#include "core/channel.h"
#include "core/eventloop.h"
#include "test_common.h"

#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <functional>
#include <thread>

namespace {

using std::chrono::milliseconds;

void expectAssertDeath(const std::function<void(EventLoop&, Channel&)>& action)
{
    EventLoop loop;
    std::atomic<bool> ready{false};
    std::thread runner([&]() { loop.loop(); });

    loop.runInLoop([&]() { ready = true; });
    REQUIRE(waitFor([&]() { return ready.load(); }));

    const pid_t pid = ::fork();
    REQUIRE(pid >= 0);

    if (pid == 0)
    {
        int fds[2];
        if (::pipe(fds) != 0)
        {
            ::_exit(2);
        }
        Channel channel(fds[0]);
        action(loop, channel);
        ::_exit(0);
    }

    int status = 0;
    REQUIRE(::waitpid(pid, &status, 0) == pid);
    CHECK(WIFSIGNALED(status));
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);

    loop.quit();
    runner.join();
}

} // namespace

int main()
{
#ifdef NDEBUG
    (void)&expectAssertDeath;
    return 0;
#else
    expectAssertDeath([](EventLoop& loop, Channel& channel) {
        loop.addChannel(&channel);
    });
    expectAssertDeath([](EventLoop& loop, Channel& channel) {
        loop.updateChannel(&channel);
    });
    expectAssertDeath([](EventLoop& loop, Channel& channel) {
        loop.removeChannel(&channel);
    });

    return testFailureCount() == 0 ? 0 : 1;
#endif
}
