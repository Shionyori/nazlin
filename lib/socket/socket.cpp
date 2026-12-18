#include "socket/socket.h"
#include "socket/util.h"
#include "base/logger.h"

#include <cerrno>
#include <cstring>
#include <iostream>
#include <poll.h>

namespace nl {

Socket::Socket() : sockfd(-1) {}

Socket::Socket(int fd) : sockfd(fd) {}

Socket::~Socket() { close(); }

Socket::Socket(Socket&& other) : sockfd(other.sockfd) {
    other.sockfd = -1;
}

Socket& Socket::operator=(Socket&& other) {
    if (this != &other) {
        close();
        sockfd = other.sockfd;
        other.sockfd = -1;
    }
    return *this;
}

bool Socket::create(int domain, int type, int protocol) 
{
    sockfd = ::socket(domain, type, protocol);
    if (sockfd < 0)
    {
        LOG_ERROR("socket") << "socket() failed: " << std::strerror(errno);
        return false;
    }

    // 允许绑定处于 TIME_WAIT 的地址，避免服务器重启时 bind 失败
    int opt = 1;
    if (::setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0)
    {
        LOG_WARN("socket") << "setsockopt(SO_REUSEADDR) failed: " << std::strerror(errno);
        // 设置失败不致命，继续使用该套接字
    }
    return true;
}

bool Socket::bind(const std::string& ip, int port)
{
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    if (!parse_ipv4_address(ip, addr.sin_addr))
    {
        LOG_ERROR("socket") << "bind() invalid address: " << ip;
        errno = EINVAL;
        return false;
    }
    addr.sin_port = htons(port);
    return ::bind(sockfd, (struct sockaddr*)&addr, sizeof(addr)) == 0;
}

bool Socket::listen(int backlog)
{
    return ::listen(sockfd, backlog) == 0;
}

Socket Socket::accept()
{
    struct sockaddr_in client_addr{};
    socklen_t client_len = sizeof(client_addr);

    int client_fd;
    do
    {
        client_fd = ::accept(sockfd, (struct sockaddr*)&client_addr, &client_len);
    } while (client_fd < 0 && errno == EINTR);

    return Socket(client_fd);
}

bool Socket::connect(const std::string& ip, int port)
{
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    if (!parse_ipv4_address(ip, addr.sin_addr))
    {
        LOG_ERROR("socket") << "connect() invalid address: " << ip;
        errno = EINVAL;
        return false;
    }
    addr.sin_port = htons(port);

    if (::connect(sockfd, (struct sockaddr*)&addr, sizeof(addr)) == 0)
    {
        return true;
    }

    const int connectErr = errno;

    // 已经连接成功，重复 connect 会返回 EISCONN，视为成功
    if (connectErr == EISCONN)
    {
        return true;
    }

    // EINTR:       阻塞 connect 被信号打断，连接仍在异步建立
    // EINPROGRESS: 非阻塞 connect 已发起，尚未完成
    // EALREADY:    同一个 socket 的 connect 仍在进行
    if (connectErr != EINTR &&
        connectErr != EINPROGRESS &&
        connectErr != EALREADY)
    {
        return false; // 其他错误，连接失败
    }

    // 使用 poll 等待这次连接尝试结束（fd 可写表示结束，是否成功看 SO_ERROR）
    // 这里会阻塞调用线程，即使 socket 是非阻塞的
    struct pollfd pfd{};
    pfd.fd = sockfd;
    pfd.events = POLLOUT;

    int rc;
    do
    {
        rc = ::poll(&pfd, 1, -1);
    } while (rc < 0 && errno == EINTR);

    // poll 失败或超时，无法确认结果（默认失败）
    if (rc <= 0)
    {
        return false;
    }

    int err = 0;
    socklen_t len = sizeof(err);
    if (::getsockopt(sockfd, SOL_SOCKET, SO_ERROR, &err, &len) < 0) // 获取套接字错误状态
    {
        return false; // 获取错误状态失败，无法确认结果（默认失败）
    }

    // err 为连接的错误码（0 表示无错误，连接成功）
    if (err != 0)
    {
        errno = err;
        return false;
    }
    return true;
}

ssize_t Socket::send(const void* data, size_t len, int flags)
{
    ssize_t n;
    do
    {
        n = ::send(sockfd, data, len, flags);
    } while (n < 0 && errno == EINTR);

    return n;
}

ssize_t Socket::send(const std::string& data, int flags)
{
    return send(data.c_str(), data.size(), flags);
}

ssize_t Socket::recv(void* buf, size_t len, int flags)
{
    ssize_t n;
    do
    {
        n = ::recv(sockfd, buf, len, flags);
    } while (n < 0 && errno == EINTR);

    return n;
}

std::string Socket::recv(size_t max_len, int flags)
{
    std::string buf(max_len, '\0');
    ssize_t n = recv(&buf[0], max_len, flags);
    if (n > 0) {
        buf.resize(n);
    } else {
        buf.clear();
    }
    return buf;
}

ssize_t Socket::sendTo(const void* data, size_t len, const std::string &ip, int port, int flags)
{
    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    if (!parse_ipv4_address(ip, addr.sin_addr))
    {
        LOG_ERROR("socket") << "sendTo() invalid address: " << ip;
        errno = EINVAL;
        return -1;
    }
    addr.sin_port = htons(port);

    ssize_t n;
    do
    {
        n = ::sendto(sockfd, data, len, flags, (struct sockaddr*)&addr, sizeof(addr));
    } while (n < 0 && errno == EINTR);

    return n;
}

ssize_t Socket::sendTo(const std::string& data, const std::string &ip, int port, int flags)
{
    return sendTo(data.c_str(), data.size(), ip, port, flags);
}

ssize_t Socket::recvFrom(void* buf, size_t len, std::string &ip, int &port, int flags)
{
    struct sockaddr_in addr{};
    socklen_t addr_len = sizeof(addr);

    ssize_t n;
    do
    {
        n = ::recvfrom(sockfd, buf, len, flags, (struct sockaddr*)&addr, &addr_len);
    } while (n < 0 && errno == EINTR);

    if (n >= 0) {
        ip = format_ipv4_address(addr.sin_addr);
        port = ntohs(addr.sin_port);
    }
    return n;
}

std::string Socket::recvFrom(size_t max_len, std::string &ip, int &port, int flags)
{
    std::string buf(max_len, '\0');
    ssize_t n = recvFrom(&buf[0], max_len, ip, port, flags);
    if (n > 0) {
        buf.resize(n);
    } else {
        buf.clear();
    }
    return buf;
}

} // namespace nl