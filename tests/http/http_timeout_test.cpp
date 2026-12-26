#include "http/httpserver.h"
#include "test_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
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

void testKeepAliveIdleTimeoutClosesConnection()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(1);
    server.setStopTimeout(milliseconds(500));
    server.setKeepAliveTimeout(milliseconds(150));
    server.addRouteCallback("/", [](const HttpRequest&, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setContentType("text/plain; charset=utf-8");
        response.setBody("ok\n");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    setRecvTimeout(fd, 1500);

    const auto begin = steady_clock::now();
    REQUIRE(sendAll(fd, "GET / HTTP/1.1\r\nHost: test\r\n\r\n"));

    const std::string response = readHttpResponse(fd);
    CHECK(contains(response, "HTTP/1.1 200 OK"));
    CHECK(contains(response, "Connection: keep-alive"));

    // 响应读完以后不再发送数据，等待服务端按 keep-alive 超时关闭连接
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
}

void testKeepAliveTimeoutDisabled()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(1);
    server.setStopTimeout(milliseconds(500));
    server.setKeepAliveTimeout(milliseconds(0));
    server.addRouteCallback("/", [](const HttpRequest&, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setContentType("text/plain; charset=utf-8");
        response.setBody("ok\n");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);

    REQUIRE(sendAll(fd, "GET / HTTP/1.1\r\nHost: test\r\n\r\n"));
    const std::string response = readHttpResponse(fd);
    CHECK(contains(response, "HTTP/1.1 200 OK"));

    // 0 表示禁用：安静地等一小段时间，连接应保持打开（recv 超时，而不是 EOF）
    setRecvTimeout(fd, 300);
    char c = 0;
    const ssize_t n = ::recv(fd, &c, 1, 0);
    const int err = errno;

    ::close(fd);
    server.stop();
    runThread.join();

    CHECK(n < 0);
    CHECK(err == EAGAIN || err == EWOULDBLOCK);
}

void testSlowRequestDeadline()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(1);
    server.setStopTimeout(milliseconds(500));
    server.setKeepAliveTimeout(milliseconds(0)); // 隔离 T3 的空闲定时器
    server.setRequestTimeout(milliseconds(200));
    server.addRouteCallback("/", [](const HttpRequest&, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setContentType("text/plain; charset=utf-8");
        response.setBody("ok\n");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    setRecvTimeout(fd, 2500);

    // 只发请求行，头部永远不完整
    const auto begin = steady_clock::now();
    REQUIRE(sendAll(fd, "GET / HTTP/1.1\r\n"));

    // 每 50ms 发一个字节，持续 2s。正确实现应在 200ms 左右关闭，
    // 而不是被每个字节刷新到 2s 之后。
    std::atomic<bool> stopSender{false};
    std::thread sender([&]() {
        for (int i = 0; i < 40 && !stopSender.load(); ++i)
        {
            std::this_thread::sleep_for(milliseconds(50));
            if (stopSender.load() || !sendAll(fd, "X"))
            {
                break;
            }
        }
    });

    std::string response;
    char buf[256];
    while (true)
    {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0)
        {
            break;
        }
        response.append(buf, static_cast<size_t>(n));
        if (response.find("\r\n\r\n") != std::string::npos)
        {
            break;
        }
    }
    const auto elapsed = std::chrono::duration_cast<milliseconds>(
        steady_clock::now() - begin).count();

    stopSender = true;
    sender.join();
    ::close(fd);
    server.stop();
    runThread.join();

    CHECK(contains(response, "HTTP/1.1 408 Request Timeout"));
    CHECK(contains(response, "Connection: close"));
    CHECK(elapsed >= 150);
    CHECK(elapsed < 1200);
}

void testCompleteRequestDoesNotTripDeadline()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(1);
    server.setStopTimeout(milliseconds(500));
    server.setKeepAliveTimeout(milliseconds(0));
    server.setRequestTimeout(milliseconds(200));
    server.addRouteCallback("/", [](const HttpRequest&, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setContentType("text/plain; charset=utf-8");
        response.setBody("ok\n");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    setRecvTimeout(fd, 1000);

    CHECK(sendAll(fd, "GET / HTTP/1.1\r\nHost: test\r\n\r\n"));
    CHECK(contains(readHttpResponse(fd), "HTTP/1.1 200 OK"));

    // 超过 requestTimeout，但连接上没有半截请求：
    // 不应该启动 deadline，也不应该关闭 keep-alive 连接。
    std::this_thread::sleep_for(milliseconds(300));

    CHECK(sendAll(fd, "GET / HTTP/1.1\r\nHost: test\r\n\r\n"));
    CHECK(contains(readHttpResponse(fd), "HTTP/1.1 200 OK"));

    ::close(fd);
    server.stop();
    runThread.join();
}

void testRequestTimeoutDisabled()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(1);
    server.setStopTimeout(milliseconds(500));
    server.setKeepAliveTimeout(milliseconds(0));
    server.setRequestTimeout(milliseconds(0));
    server.addRouteCallback("/", [](const HttpRequest&, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setContentType("text/plain; charset=utf-8");
        response.setBody("ok\n");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);

    // 半截请求，但 requestTimeout = 0：不应该因 deadline 关闭连接
    REQUIRE(sendAll(fd, "GET / HTTP/1.1\r\n"));

    setRecvTimeout(fd, 300);
    char c = 0;
    const ssize_t n = ::recv(fd, &c, 1, 0);
    const int err = errno;

    ::close(fd);
    server.stop();
    runThread.join();

    CHECK(n < 0);
    CHECK(err == EAGAIN || err == EWOULDBLOCK);
}

void testDeadlineResetsPerRequest()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(1);
    server.setStopTimeout(milliseconds(500));
    server.setKeepAliveTimeout(milliseconds(0));
    server.setRequestTimeout(milliseconds(300));
    server.addRouteCallback("/", [](const HttpRequest&, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setContentType("text/plain; charset=utf-8");
        response.setBody("ok\n");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    setRecvTimeout(fd, 1500);

    // 让请求 A 先半截，deadline 从 t=0 开始计时
    REQUIRE(sendAll(fd, "GET / HTTP/1.1\r\n"));
    std::this_thread::sleep_for(milliseconds(150));

    // A 完成，B 半截：正确实现应取消 A 的 deadline，为 B 重新计时。
    // 如果沿用连接级 deadline，B 会在约 150ms 后就收到 408。
    const auto begin = steady_clock::now();
    REQUIRE(sendAll(fd, "Host: test\r\n\r\nGET /nex"));

    const std::string first = readHttpResponse(fd);
    CHECK(contains(first, "HTTP/1.1 200 OK"));

    std::string second;
    char buf[256];
    while (true)
    {
        const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0)
        {
            break;
        }
        second.append(buf, static_cast<size_t>(n));
        if (second.find("\r\n\r\n") != std::string::npos)
        {
            break;
        }
    }
    const auto elapsed = std::chrono::duration_cast<milliseconds>(
        steady_clock::now() - begin).count();

    ::close(fd);
    server.stop();
    runThread.join();

    CHECK(contains(second, "HTTP/1.1 408 Request Timeout"));
    CHECK(elapsed >= 250);
    CHECK(elapsed < 1000);
}

void testTimeoutClosesAfter408WhilePeerKeepsSending()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(1);
    server.setStopTimeout(milliseconds(500));
    server.setKeepAliveTimeout(milliseconds(0));
    server.setRequestTimeout(milliseconds(100));
    server.addRouteCallback("/", [](const HttpRequest&, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setBody("ok\n");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    setRecvTimeout(fd, 2000);

    REQUIRE(sendAll(fd, "GET / HTTP/1.1\r\n"));
    const std::string response = readHttpResponse(fd);
    CHECK(contains(response, "HTTP/1.1 408 Request Timeout"));
    CHECK(contains(response, "Connection: close"));

    std::atomic<bool> stopSender{false};
    std::thread sender([&]() {
        for (int i = 0; i < 200 && !stopSender.load(); ++i)
        {
            if (!sendAll(fd, "X"))
            {
                break;
            }
            std::this_thread::sleep_for(milliseconds(10));
        }
    });

    const auto begin = steady_clock::now();
    server.stop();
    const long elapsed =
        std::chrono::duration_cast<milliseconds>(steady_clock::now() - begin).count();

    stopSender = true;
    sender.join();
    ::close(fd);
    runThread.join();

    CHECK(elapsed < 300);
}

void testSlowHandlerNotKilledByIdleTimeout()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(1);
    server.setStopTimeout(milliseconds(500));
    server.setKeepAliveTimeout(milliseconds(300));
    server.setRequestTimeout(milliseconds(0));
    server.addRouteCallback("/", [](const HttpRequest&, HttpResponse& response) {
        // 同步阻塞 ioLoop，让空闲定时器在 handler 执行期间过期
        std::this_thread::sleep_for(milliseconds(500));
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setContentType("text/plain; charset=utf-8");
        response.setBody("ok\n");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    setRecvTimeout(fd, 2000);

    const auto begin = steady_clock::now();
    REQUIRE(sendAll(fd, "GET / HTTP/1.1\r\nHost: test\r\n\r\n"));
    const std::string response = readHttpResponse(fd);
    const auto handlerElapsed = std::chrono::duration_cast<milliseconds>(
        steady_clock::now() - begin).count();

    CHECK(contains(response, "HTTP/1.1 200 OK"));
    CHECK(handlerElapsed >= 450);

    // handleRead 在 messageCallback 返回后才刷新空闲定时器；
    // 如果刷新发生在 handler 之前，连接会在响应后立刻关闭。
    const auto idleBegin = steady_clock::now();
    setRecvTimeout(fd, 1500);
    char c = 0;
    const ssize_t n = ::recv(fd, &c, 1, 0);
    const int err = errno;
    const auto idleElapsed = std::chrono::duration_cast<milliseconds>(
        steady_clock::now() - idleBegin).count();

    ::close(fd);
    server.stop();
    runThread.join();

    CHECK(n <= 0);
    CHECK(!(n < 0 && (err == EAGAIN || err == EWOULDBLOCK)));
    CHECK(idleElapsed >= 100);
}

} // namespace

int main()
{
    testKeepAliveIdleTimeoutClosesConnection();
    testKeepAliveTimeoutDisabled();
    testSlowRequestDeadline();
    testCompleteRequestDoesNotTripDeadline();
    testRequestTimeoutDisabled();
    testDeadlineResetsPerRequest();
    testTimeoutClosesAfter408WhilePeerKeepsSending();
    testSlowHandlerNotKilledByIdleTimeout();

    return testFailureCount() == 0 ? 0 : 1;
}
