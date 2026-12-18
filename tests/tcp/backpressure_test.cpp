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

int connectTo(int port)
{
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        return -1;
    }

    // 缩小接收缓冲，避免内核把服务端数据全部收下，测不到输出缓冲增长
    int recvBuffer = 4096;
    (void)::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &recvBuffer, sizeof(recvBuffer));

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

void sendAll(int fd, const std::string& data)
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
        return;
    }
}

void setSmallSendBuffer(int fd)
{
    int size = 4096;
    (void)::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
}

bool recvUntilClosed(int fd)
{
    char buf[4096];
    while (true)
    {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n > 0)
        {
            continue;
        }
        return n == 0 || errno != EAGAIN;
    }
}

void testHardLimitClosesConnection()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    std::atomic<int> highWaterCalls{0};
    std::atomic<int> closeCalls{0};

    TcpServer server(1);
    server.setStopTimeout(milliseconds(500));

    server.setConnectionCallback([&](Connection* conn) {
        if (!conn->connected())
        {
            return;
        }

        setSmallSendBuffer(conn->fd());
        conn->setHighWaterMark(32 * 1024);
        conn->setLowWaterMark(16 * 1024);
        conn->setOutputBufferLimit(128 * 1024);
        conn->setHighWaterCallback([&](Connection*, size_t) {
            ++highWaterCalls;
        });
    });

    server.setMessageCallback([](Connection* conn, Buffer* buffer) {
        buffer->retrieveAll();
        const std::string chunk(16 * 1024, 'x');
        for (int i = 0; i < 64; ++i)
        {
            conn->send(chunk);
        }
    });

    server.setCloseCallback([&](Connection*) { ++closeCalls; });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    sendAll(fd, "go");

    // 不读取，让服务端输出缓冲增长到硬上限
    std::this_thread::sleep_for(milliseconds(300));

    CHECK(recvUntilClosed(fd));

    server.stop();
    runThread.join();
    ::close(fd);

    CHECK(highWaterCalls.load() > 0);
    CHECK(closeCalls.load() > 0);
}

void testLowWaterMarkRecovers()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    std::atomic<int> highWaterCalls{0};
    std::atomic<int> lowWaterCalls{0};

    TcpServer server(1);
    server.setStopTimeout(milliseconds(500));

    server.setConnectionCallback([&](Connection* conn) {
        if (!conn->connected())
        {
            return;
        }

        setSmallSendBuffer(conn->fd());
        conn->setHighWaterMark(32 * 1024);
        conn->setLowWaterMark(16 * 1024);
        conn->setOutputBufferLimit(256 * 1024);
        conn->setHighWaterCallback([&](Connection*, size_t) {
            ++highWaterCalls;
        });
        conn->setLowWaterCallback([&](Connection*, size_t) {
            ++lowWaterCalls;
        });
    });

    server.setMessageCallback([](Connection* conn, Buffer* buffer) {
        buffer->retrieveAll();
        conn->send(std::string(64 * 1024, 'y'));
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    sendAll(fd, "go");

    // 先不读，让输出缓冲超过高水位
    std::this_thread::sleep_for(milliseconds(150));

    char buf[4096];
    size_t total = 0;
    while (total < 64 * 1024)
    {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0)
        {
            break;
        }
        total += static_cast<size_t>(n);
    }

    // 客户端持续读取，服务端应把缓冲排空到低水位以下
    CHECK(waitFor([&]() { return lowWaterCalls.load() > 0; }));

    ::close(fd);
    server.stop();
    runThread.join();

    CHECK(highWaterCalls.load() > 0);
    CHECK(lowWaterCalls.load() > 0);
}

} // namespace

int main()
{
    testHardLimitClosesConnection();
    testLowWaterMarkRecovers();

    return testFailureCount() == 0 ? 0 : 1;
}
