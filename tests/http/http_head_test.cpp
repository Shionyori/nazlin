#include "http/httpserver.h"
#include "test_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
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

std::string readHeaders(int fd)
{
    std::string data;
    char buf[1024];

    while (data.find("\r\n\r\n") == std::string::npos)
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

std::string readHttpResponse(int fd)
{
    std::string data = readHeaders(fd);
    const size_t headerEnd = data.find("\r\n\r\n");
    if (headerEnd == std::string::npos)
    {
        return data;
    }

    const size_t bodyBegin = headerEnd + 4;
    size_t bodyLen = 0;

    const std::string marker = "Content-Length: ";
    const size_t pos = data.find(marker);
    if (pos != std::string::npos && pos < headerEnd)
    {
        bodyLen = static_cast<size_t>(
            std::stoul(data.substr(pos + marker.size())));
    }

    char buf[4096];
    while (data.size() < bodyBegin + bodyLen)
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

void testHeadOmitsBody()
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
        response.setBody("hello");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);
    setRecvTimeout(fd, 1000);

    REQUIRE(sendAll(fd, "HEAD / HTTP/1.1\r\nHost: test\r\n\r\n"));
    const std::string headers = readHeaders(fd);
    const size_t headerEnd = headers.find("\r\n\r\n");
    REQUIRE(headerEnd != std::string::npos);

    CHECK(headers.rfind("HTTP/1.1 200 OK", 0) == 0);
    CHECK(contains(headers, "Content-Length: 5\r\n"));
    CHECK(headers.size() == headerEnd + 4); // 同一段数据里没有 body

    // HEAD 之后不应该再有 body 数据
    setRecvTimeout(fd, 200);
    char c = 0;
    const ssize_t n = ::recv(fd, &c, 1, 0);
    const int err = errno;
    CHECK(n < 0);
    CHECK(err == EAGAIN || err == EWOULDBLOCK);

    // 同一个 keep-alive 连接再发 GET，body 正常返回
    setRecvTimeout(fd, 1000);
    REQUIRE(sendAll(fd, "GET / HTTP/1.1\r\nHost: test\r\n\r\n"));
    const std::string getResponse = readHttpResponse(fd);
    CHECK(contains(getResponse, "HTTP/1.1 200 OK"));
    CHECK(contains(getResponse, "Content-Length: 5\r\n"));
    CHECK(getResponse.size() >= 5 &&
          getResponse.substr(getResponse.size() - 5) == "hello");

    ::close(fd);
    server.stop();
    runThread.join();
}

} // namespace

int main()
{
    testHeadOmitsBody();

    return testFailureCount() == 0 ? 0 : 1;
}
