#pragma once
#include <fcntl.h>
#include <arpa/inet.h>
#include <string>

inline int set_non_blocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags == -1) {
        return -1;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

// 严格解析点分十进制 IPv4；失败返回 false
inline bool parse_ipv4_address(const std::string& ip, in_addr& out)
{
    return ::inet_pton(AF_INET, ip.c_str(), &out) == 1;
}

// 线程安全地格式化 IPv4；失败返回空串
inline std::string format_ipv4_address(const in_addr& addr)
{
    char buf[INET_ADDRSTRLEN] = {};
    if (::inet_ntop(AF_INET, &addr, buf, sizeof(buf)) == nullptr)
    {
        return {};
    }
    return buf;
}
