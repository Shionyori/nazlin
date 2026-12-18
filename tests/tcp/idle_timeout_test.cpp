#include "tcp/tcpserver.h"
#include "test_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

namespace {

using std::chrono::milliseconds;
using std::chrono::steady_clock;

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

bool sendAll(int fd, const std::string& data)
{
    size_t offset = 0;
    while (offset < data.size())
    {
        const ssize_t n = ::send(fd, data.data() + offset,
                                 data.size() - offset, MSG_NOSIGNAL);
        if (n > 0)
        {
            offset += static_cast<size_t>(n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        {
            continue;
        }
        return false;
    }
    return true;
}

void setRecvTimeout(int fd, int timeoutMs)
{
    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    (void)::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}

void testIdleTimeoutClosesConnection()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    std::atomic<int> closeCalls{0};

    TcpServer server(1);
    server.setStopTimeout(milliseconds(500));
    server.setConnectionCallback([](Connection* conn) {
        if (conn->connected())
        {
            conn->setIdleTimeout(milliseconds(150));
        }
    });
    server.setCloseCallback([&](Connection*) { ++closeCalls; });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    setRecvTimeout(fd, 1000);

    const auto begin = steady_clock::now();
    char c = 0;
    const ssize_t n = ::recv(fd, &c, 1, 0);
    const int err = errno;
    const auto elapsed = std::chrono::duration_cast<milliseconds>(
        steady_clock::now() - begin).count();

    ::close(fd);
    server.stop();
    runThread.join();

    CHECK(n <= 0);
    CHECK(!(n < 0 && (err == EAGAIN || err == EWOULDBLOCK)));
    CHECK(elapsed >= 100);
    CHECK(closeCalls.load() > 0);
}

void testActivityRefreshesIdleTimeout()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    std::atomic<int> closeCalls{0};

    TcpServer server(1);
    server.setStopTimeout(milliseconds(500));
    server.setConnectionCallback([](Connection* conn) {
        if (conn->connected())
        {
            conn->setIdleTimeout(milliseconds(150));
        }
    });
    server.setMessageCallback([](Connection* conn, Buffer* buffer) {
        buffer->retrieveAll();
        conn->send("pong");
    });
    server.setCloseCallback([&](Connection*) { ++closeCalls; });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);

    bool activityOk = true;
    for (int i = 0; i < 8; ++i)
    {
        std::this_thread::sleep_for(milliseconds(50));
        if (!sendAll(fd, "ping"))
        {
            activityOk = false;
            break;
        }
    }

    setRecvTimeout(fd, 1000);

    const auto begin = steady_clock::now();
    char buf[256];
    ssize_t n = 0;
    while (true)
    {
        n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0)
        {
            break;
        }
    }
    const int err = errno;
    const auto elapsed = std::chrono::duration_cast<milliseconds>(
        steady_clock::now() - begin).count();

    ::close(fd);
    server.stop();
    runThread.join();

    CHECK(activityOk);
    CHECK(n <= 0);
    CHECK(!(n < 0 && (err == EAGAIN || err == EWOULDBLOCK)));
    CHECK(elapsed >= 100);
    CHECK(closeCalls.load() > 0);
}

} // namespace

int main()
{
    testIdleTimeoutClosesConnection();
    testActivityRefreshesIdleTimeout();

    return testFailureCount() == 0 ? 0 : 1;
}
