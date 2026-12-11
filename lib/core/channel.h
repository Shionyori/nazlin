#pragma once

#include <functional>
#include <sys/epoll.h>
#include "socket.h"

using namespace nl;

class Channel {
private:
    int fd;

    uint32_t events;
    uint32_t revents;

    Socket* socket;

    std::function<void()> readCallback;
    std::function<void()> writeCallback;
    std::function<void()> errorCallback;

public:
    Channel(int fd, Socket* sock = nullptr) : fd(fd), events(0), revents(0), socket(sock) {}
    ~Channel() = default;

    // 禁止拷贝与移动
    // Channel 对象的生命周期由 EventLoop 管理，EventLoop 里存的是 Channel*，回调也常捕获自身
    // 一旦允许移动，原地址上的对象就会变成悬空/语义不一致的壳子
    Channel(const Channel&) = delete;
    Channel& operator=(const Channel&) = delete;
    Channel(Channel&&) = delete;
    Channel& operator=(Channel&&) = delete;

    int getFd() const { return fd; }
    Socket* getSocket() const { return socket; }

    uint32_t getEvents() const { return events; }
    uint32_t getRevents() const { return revents; }
    
    void setEvents(uint32_t ev) { events = ev; }
    void setRevents(uint32_t rev) { revents = rev; }

    void setReadCallback(const std::function<void()>& cb) { readCallback = cb; }
    void setWriteCallback(const std::function<void()>& cb) { writeCallback = cb; }
    void setErrorCallback(const std::function<void()>& cb) { errorCallback = cb; }
    
    void handleEvent();
};