#include "tcp/tcpserver.h"
#include "test_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <thread>

namespace {

std::atomic<int> g_timerfdFailCountdown{0};
std::atomic<int> g_epollAddFailCountdown{0};

} // namespace

extern "C" {

int __real_timerfd_create(int clockid, int flags);

int __wrap_timerfd_create(int clockid, int flags)
{
    int remaining = g_timerfdFailCountdown.load();
    while (remaining > 0)
    {
        if (g_timerfdFailCountdown.compare_exchange_weak(remaining, remaining - 1))
        {
            errno = EMFILE;
            return -1;
        }
    }
    return __real_timerfd_create(clockid, flags);
}

int __real_epoll_ctl(int epfd, int op, int fd, struct epoll_event* event);

int __wrap_epoll_ctl(int epfd, int op, int fd, struct epoll_event* event)
{
    if (op == EPOLL_CTL_ADD)
    {
        int remaining = g_epollAddFailCountdown.load();
        while (remaining > 0)
        {
            if (g_epollAddFailCountdown.compare_exchange_weak(remaining, remaining - 1))
            {
                errno = EINVAL;
                return -1;
            }
        }
    }
    return __real_epoll_ctl(epfd, op, fd, event);
}

} // extern "C"

namespace {

int connectTo(int port)
{
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        return -1;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0)
    {
        const int err = errno;
        ::close(fd);
        errno = err;
        return -1;
    }
    return fd;
}

void testThreadPoolStartFailureRollback()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    TcpServer server(2);
    server.setStopTimeout(std::chrono::milliseconds(300));

    std::atomic<int> connected{0};
    server.setConnectionCallback([&](Connection* conn) {
        if (conn->connected())
        {
            ++connected;
        }
    });

    g_timerfdFailCountdown = 2;
    CHECK(!server.start("127.0.0.1", port));
    g_timerfdFailCountdown = 0;

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    CHECK(waitFor([&]() { return connected.load() > 0; }));
    ::close(fd);

    server.stop();
    runThread.join();
}

void testAddChannelFailureRollback()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    TcpServer server(0);
    server.setStopTimeout(std::chrono::milliseconds(300));

    std::atomic<int> connected{0};
    server.setConnectionCallback([&](Connection* conn) {
        if (conn->connected())
        {
            ++connected;
        }
    });

    g_epollAddFailCountdown = 1;
    CHECK(!server.start("127.0.0.1", port));
    g_epollAddFailCountdown = 0;

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    CHECK(waitFor([&]() { return connected.load() > 0; }));
    ::close(fd);

    server.stop();
    runThread.join();
}

} // namespace

int main()
{
    testThreadPoolStartFailureRollback();
    testAddChannelFailureRollback();

    return testFailureCount() == 0 ? 0 : 1;
}
