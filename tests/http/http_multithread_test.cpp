#include "http/httpserver.h"
#include "test_common.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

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

void testConcurrentKeepAlive()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    HttpServer server(4);
    server.setStopTimeout(std::chrono::milliseconds(500));
    server.setHttpCallback([](const HttpRequest& request, HttpResponse& response) {
        response.setStatusCode(HttpResponse::HttpStatusCode::OK);
        response.setContentType("text/plain; charset=utf-8");
        response.setBody(request.path());
    });

    REQUIRE(server.start("127.0.0.1", port));
    std::thread runThread([&]() { server.run(); });

    constexpr int kConnections = 8;
    constexpr int kRequestsPerConnection = 20;

    std::atomic<int> failures{0};
    std::vector<std::thread> clients;
    clients.reserve(kConnections);

    for (int id = 0; id < kConnections; ++id)
    {
        clients.emplace_back([&, id]() {
            const int fd = connectTo(port);
            if (fd < 0)
            {
                ++failures;
                return;
            }

            std::string buffer;
            for (int i = 0; i < kRequestsPerConnection; ++i)
            {
                const std::string path = "/c" + std::to_string(id) +
                                         "/" + std::to_string(i);
                const std::string request =
                    "GET " + path + " HTTP/1.1\r\nHost: localhost\r\n\r\n";

                std::string response;
                if (!sendAll(fd, request) ||
                    !readResponse(fd, buffer, response) ||
                    !contains(response, "HTTP/1.1 200 OK") ||
                    !contains(response, "\r\n\r\n" + path))
                {
                    ++failures;
                    break;
                }
            }

            ::close(fd);
        });
    }

    for (auto& client : clients)
    {
        client.join();
    }

    server.stop();
    runThread.join();

    CHECK(failures.load() == 0);
}

} // namespace

int main()
{
    testConcurrentKeepAlive();
    return testFailureCount() == 0 ? 0 : 1;
}
