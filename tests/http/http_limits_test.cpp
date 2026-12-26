#include "http/httpcontext.h"
#include "http/httpserver.h"
#include "test_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <string>
#include <thread>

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

void expectStatus(int port, const std::string& request, const std::string& status)
{
    const int fd = connectTo(port);
    REQUIRE(fd >= 0);

    sendAll(fd, request);
    const std::string response = readHttpResponse(fd);
    ::close(fd);

    std::printf("expected %s, got: %s\n", status.c_str(), response.c_str());
    CHECK(contains(response, status));
}

} // namespace

int main()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(1);
    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    expectStatus(port,
                 "GET /" + std::string(HttpContext::kMaxRequestLineSize, 'a') +
                     " HTTP/1.1\r\n\r\n",
                 "HTTP/1.1 414 URI Too Long");

    std::string largeHeaders = "GET / HTTP/1.1\r\n";
    while (largeHeaders.size() <= HttpContext::kMaxHeaderSize + 4096)
    {
        largeHeaders += "X-Test: a\r\n";
    }
    largeHeaders += "\r\n";
    expectStatus(port, largeHeaders, "HTTP/1.1 431 Request Header Fields Too Large");

    expectStatus(port,
                 "POST /x HTTP/1.1\r\nHost: test\r\nContent-Length: 70000000\r\n\r\n",
                 "HTTP/1.1 413 Payload Too Large");

    expectStatus(port,
                 "GET / HTTP/1.1\r\n\r\n",
                 "HTTP/1.1 400 Bad Request");

    expectStatus(port,
                 "POST /x HTTP/1.1\r\nHost: test\r\n"
                 "Content-Length: 1\r\nContent-Length: 2\r\n\r\nA",
                 "HTTP/1.1 400 Bad Request");

    expectStatus(port,
                 "POST /x HTTP/1.1\r\nHost: test\r\n"
                 "Content-Length: abc\r\n\r\n",
                 "HTTP/1.1 400 Bad Request");

    // 暂不支持 chunked：明确拒绝，避免把 chunk 字节当成下一个请求
    expectStatus(port,
                 "POST /x HTTP/1.1\r\nHost: test\r\n"
                 "Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
                 "HTTP/1.1 501 Not Implemented");

    server.stop();
    runThread.join();

    return testFailureCount() == 0 ? 0 : 1;
}
