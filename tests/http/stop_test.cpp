#include "http/httpserver.h"
#include "tcp/tcpserver.h"
#include "test_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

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

// 读取一个完整 HTTP 响应；连接被关闭时返回已读到的部分
std::string readHttpResponse(int fd)
{
    std::string data;
    char buf[4096];

    while (data.find("\r\n\r\n") == std::string::npos)
    {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0)
        {
            return data;
        }
        data.append(buf, static_cast<size_t>(n));
    }

    const size_t headerEnd = data.find("\r\n\r\n") + 4;
    size_t bodyLen = 0;

    const std::string marker = "Content-Length: ";
    const size_t pos = data.find(marker);
    if (pos != std::string::npos && pos < headerEnd)
    {
        bodyLen = static_cast<size_t>(
            std::stoul(data.substr(pos + marker.size())));
    }

    while (data.size() < headerEnd + bodyLen)
    {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0)
        {
            break;
        }
        data.append(buf, static_cast<size_t>(n));
    }

    return data;
}

void drainUntilEof(int fd, std::atomic<bool>& eof)
{
    char buf[256];
    while (true)
    {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n > 0)
        {
            continue;
        }
        break;
    }
    eof = true;
    ::close(fd);
}

void drainUntilEofCount(int fd, std::atomic<int>& count)
{
    char buf[256];
    while (true)
    {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n > 0)
        {
            continue;
        }
        break;
    }
    ++count;
    ::close(fd);
}

long elapsedMs(const steady_clock::time_point& begin)
{
    return std::chrono::duration_cast<milliseconds>(
               steady_clock::now() - begin).count();
}

// ---------------------------------------------------------------------------
// TcpServer
// ---------------------------------------------------------------------------

void testTcpIdleStop()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    TcpServer server(2);
    server.setStopTimeout(milliseconds(300));

    std::atomic<int> connected{0};
    server.setConnectionCallback([&](Connection* conn) {
        if (conn->connected())
        {
            conn->setDrainCallback([](Connection* c) { c->shutdownWrite(); });
            ++connected;
        }
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    REQUIRE(waitFor([&]() { return connected.load() > 0; }));

    std::atomic<bool> eof{false};
    std::thread reader([&]() { drainUntilEof(fd, eof); });

    std::this_thread::sleep_for(milliseconds(50));

    const auto begin = steady_clock::now();
    server.stop();
    const long elapsed = elapsedMs(begin);

    runThread.join();
    reader.join();

    CHECK(eof.load());
    CHECK(elapsed < 300);

    const int after = connectTo(port);
    CHECK(after < 0);
    if (after >= 0)
    {
        ::close(after);
    }
}

void testTcpStuckStop()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    TcpServer server(2);
    server.setStopTimeout(milliseconds(300));

    std::atomic<int> connected{0};
    server.setConnectionCallback([&](Connection* conn) {
        if (conn->connected())
        {
            conn->setDrainCallback([](Connection* c) { c->shutdownWrite(); });
            ++connected;
        }
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    REQUIRE(waitFor([&]() { return connected.load() > 0; }));

    // 客户端不读不关，服务端只能等超时后 forceClose
    std::this_thread::sleep_for(milliseconds(50));

    const auto begin = steady_clock::now();
    server.stop();
    const long elapsed = elapsedMs(begin);

    runThread.join();
    ::close(fd);

    CHECK(elapsed >= 250);
    CHECK(elapsed < 1500);
}

void testTcpConcurrentStop()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    TcpServer server(2);
    server.setStopTimeout(milliseconds(300));

    std::atomic<int> connected{0};
    server.setConnectionCallback([&](Connection* conn) {
        if (conn->connected())
        {
            conn->setDrainCallback([](Connection* c) { c->shutdownWrite(); });
            ++connected;
        }
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    REQUIRE(waitFor([&]() { return connected.load() > 0; }));

    std::atomic<bool> eof{false};
    std::thread reader([&]() { drainUntilEof(fd, eof); });
    std::this_thread::sleep_for(milliseconds(50));

    long elapsed1 = 0;
    long elapsed2 = 0;

    std::thread first([&]() {
        const auto begin = steady_clock::now();
        server.stop();
        elapsed1 = elapsedMs(begin);
    });
    std::thread second([&]() {
        const auto begin = steady_clock::now();
        server.stop();
        elapsed2 = elapsedMs(begin);
    });

    first.join();
    second.join();
    runThread.join();
    reader.join();

    CHECK(eof.load());
    CHECK(elapsed1 < 300);
    CHECK(elapsed2 < 300);
}

void testTcpMultiConnectionStop()
{
    constexpr int kConnections = 4;
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    TcpServer server(2);
    server.setStopTimeout(milliseconds(300));

    std::atomic<int> connected{0};
    server.setConnectionCallback([&](Connection* conn) {
        if (conn->connected())
        {
            conn->setDrainCallback([](Connection* c) { c->shutdownWrite(); });
            ++connected;
        }
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    std::vector<int> fds;
    for (int i = 0; i < kConnections; ++i)
    {
        const int fd = connectTo(port);
        REQUIRE(fd >= 0);
        fds.push_back(fd);
    }
    REQUIRE(waitFor([&]() { return connected.load() == kConnections; }));

    std::atomic<int> eofCount{0};
    std::vector<std::thread> readers;
    for (int fd : fds)
    {
        readers.emplace_back([&, fd]() { drainUntilEofCount(fd, eofCount); });
    }

    std::this_thread::sleep_for(milliseconds(50));

    const auto begin = steady_clock::now();
    server.stop();
    const long elapsed = elapsedMs(begin);

    runThread.join();
    for (auto& reader : readers)
    {
        reader.join();
    }

    CHECK(eofCount.load() == kConnections);
    CHECK(elapsed < 300);
}

// ---------------------------------------------------------------------------
// HttpServer
// ---------------------------------------------------------------------------

void testHttpIdleStop()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(2);
    server.setStopTimeout(milliseconds(300));
    server.addRouteCallback("/fast", [](const HttpRequest&, HttpResponse& resp) {
        resp.setContentType("text/plain");
        resp.setBody("fast");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);

    sendAll(fd, "GET /fast HTTP/1.1\r\nHost: localhost\r\n\r\n");
    const std::string response = readHttpResponse(fd);
    CHECK(contains(response, "HTTP/1.1 200 OK"));
    CHECK(contains(response, "fast"));

    std::atomic<bool> eof{false};
    std::thread reader([&]() { drainUntilEof(fd, eof); });
    std::this_thread::sleep_for(milliseconds(50));

    const auto begin = steady_clock::now();
    server.stop();
    const long elapsed = elapsedMs(begin);

    runThread.join();
    reader.join();

    CHECK(eof.load());
    CHECK(elapsed < 300);

    const int after = connectTo(port);
    CHECK(after < 0);
    if (after >= 0)
    {
        ::close(after);
    }
}

void testHttpInflightStop()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    std::atomic<bool> handlerStarted{false};
    HttpServer server(2);
    server.setStopTimeout(milliseconds(2000));
    server.addRouteCallback("/slow", [&](const HttpRequest&, HttpResponse& resp) {
        handlerStarted = true;
        std::this_thread::sleep_for(milliseconds(500));
        resp.setContentType("text/plain");
        resp.setBody("slow");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);

    std::string response;
    std::atomic<bool> eof{false};
    std::thread reader([&]() {
        response = readHttpResponse(fd);
        drainUntilEof(fd, eof);
    });

    sendAll(fd, "GET /slow HTTP/1.1\r\nHost: localhost\r\n\r\n");
    REQUIRE(waitFor([&]() { return handlerStarted.load(); }));

    const auto begin = steady_clock::now();
    server.stop();
    const long elapsed = elapsedMs(begin);

    runThread.join();
    reader.join();

    CHECK(eof.load());
    CHECK(contains(response, "HTTP/1.1 200 OK"));
    CHECK(contains(response, "slow"));
    CHECK(contains(response, "Connection: close"));
    CHECK(elapsed >= 250);
    CHECK(elapsed < 2000);
}

void testHttpPartialRequestStop()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(2);
    server.setStopTimeout(milliseconds(300));
    server.addRouteCallback("/fast", [](const HttpRequest&, HttpResponse& resp) {
        resp.setBody("fast");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);

    std::string response;
    std::atomic<bool> eof{false};
    std::thread reader([&]() {
        response = readHttpResponse(fd);
        drainUntilEof(fd, eof);
    });

    // 声明 10 字节 body，只发 3 字节
    sendAll(fd,
            "POST /fast HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Content-Length: 10\r\n\r\n"
            "abc");
    std::this_thread::sleep_for(milliseconds(50));

    const auto begin = steady_clock::now();
    server.stop();
    const long elapsed = elapsedMs(begin);

    runThread.join();
    reader.join();

    CHECK(eof.load());
    CHECK(response.empty());
    CHECK(elapsed >= 250);
    CHECK(elapsed < 1500);
}

void testHttpConcurrentStop()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(2);
    server.setStopTimeout(milliseconds(300));
    server.addRouteCallback("/fast", [](const HttpRequest&, HttpResponse& resp) {
        resp.setBody("fast");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);

    sendAll(fd, "GET /fast HTTP/1.1\r\nHost: localhost\r\n\r\n");
    CHECK(readHttpResponse(fd).find("200 OK") != std::string::npos);

    std::atomic<bool> eof{false};
    std::thread reader([&]() { drainUntilEof(fd, eof); });
    std::this_thread::sleep_for(milliseconds(50));

    long elapsed1 = 0;
    long elapsed2 = 0;

    std::thread first([&]() {
        const auto begin = steady_clock::now();
        server.stop();
        elapsed1 = elapsedMs(begin);
    });
    std::thread second([&]() {
        const auto begin = steady_clock::now();
        server.stop();
        elapsed2 = elapsedMs(begin);
    });

    first.join();
    second.join();
    runThread.join();
    reader.join();

    CHECK(eof.load());
    CHECK(elapsed1 < 300);
    CHECK(elapsed2 < 300);
}

} // namespace

int main()
{
    testTcpIdleStop();
    testTcpStuckStop();
    testTcpConcurrentStop();
    testTcpMultiConnectionStop();
    testHttpIdleStop();
    testHttpInflightStop();
    testHttpPartialRequestStop();
    testHttpConcurrentStop();

    return testFailureCount() == 0 ? 0 : 1;
}
