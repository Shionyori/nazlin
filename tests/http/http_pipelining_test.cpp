#include "http/httpserver.h"
#include "test_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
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

    timeval tv{};
    tv.tv_sec = 3;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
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
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        return false;
    }
    return true;
}

bool readResponse(int fd, std::string& buffer, std::string& response)
{
    char tmp[4096];

    while (true)
    {
        const size_t headerEnd = buffer.find("\r\n\r\n");
        if (headerEnd != std::string::npos)
        {
            size_t bodyLen = 0;
            const std::string marker = "Content-Length: ";
            const size_t pos = buffer.find(marker);
            if (pos != std::string::npos && pos < headerEnd)
            {
                bodyLen = static_cast<size_t>(
                    std::stoul(buffer.substr(pos + marker.size())));
            }

            const size_t total = headerEnd + 4 + bodyLen;
            if (buffer.size() >= total)
            {
                response = buffer.substr(0, total);
                buffer.erase(0, total);
                return true;
            }
        }

        const ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
        if (n > 0)
        {
            buffer.append(tmp, static_cast<size_t>(n));
        }
        else if (n < 0 && errno == EINTR)
        {
            continue;
        }
        else
        {
            return false;
        }
    }
}

void testPipelinedRequests()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(2);
    server.setStopTimeout(std::chrono::milliseconds(500));
    server.setKeepAliveTimeout(std::chrono::milliseconds(0));
    server.setRequestTimeout(std::chrono::milliseconds(0));
    server.setHttpCallback([](const HttpRequest& request, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setContentType("text/plain; charset=utf-8");
        response.setBody(request.path());
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);

    REQUIRE(sendAll(fd,
                    "GET /one HTTP/1.1\r\nHost: test\r\n\r\n"
                    "GET /two HTTP/1.1\r\nHost: test\r\n\r\n"));

    std::string buffer;
    std::string first;
    std::string second;
    REQUIRE(readResponse(fd, buffer, first));
    REQUIRE(readResponse(fd, buffer, second));

    CHECK(contains(first, "HTTP/1.1 200 OK"));
    CHECK(contains(first, "\r\n\r\n/one"));
    CHECK(contains(second, "HTTP/1.1 200 OK"));
    CHECK(contains(second, "\r\n\r\n/two"));

    ::close(fd);
    server.stop();
    runThread.join();
}

void testPipelinedCloseStopsAfterFirst()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(1);
    server.setStopTimeout(std::chrono::milliseconds(500));
    server.setKeepAliveTimeout(std::chrono::milliseconds(0));
    server.setRequestTimeout(std::chrono::milliseconds(0));
    server.setHttpCallback([](const HttpRequest& request, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setBody(request.path());
        response.setCloseConnection(request.path() == "/close");
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    const int fd = connectTo(port);
    REQUIRE(fd >= 0);

    REQUIRE(sendAll(fd,
                    "GET /close HTTP/1.1\r\nHost: test\r\n\r\n"
                    "GET /second HTTP/1.1\r\nHost: test\r\n\r\n"));

    std::string buffer;
    std::string first;
    REQUIRE(readResponse(fd, buffer, first));
    CHECK(contains(first, "HTTP/1.1 200 OK"));
    CHECK(contains(first, "Connection: close"));
    CHECK(contains(first, "\r\n\r\n/close"));

    timeval tv{};
    tv.tv_sec = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    char c = 0;
    const ssize_t n = ::recv(fd, &c, 1, 0);
    const int err = errno;
    ::close(fd);
    server.stop();
    runThread.join();

    CHECK(n <= 0);
    CHECK(!(n < 0 && (err == EAGAIN || err == EWOULDBLOCK)));
}

} // namespace

int main()
{
    testPipelinedRequests();
    testPipelinedCloseStopsAfterFirst();

    return testFailureCount() == 0 ? 0 : 1;
}
