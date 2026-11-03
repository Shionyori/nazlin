#pragma once

#include "eventloop.h"
#include <thread>
#include <functional>
#include <memory>
#include <mutex>
#include <condition_variable>

class EventLoopThread {
private:
    std::unique_ptr<EventLoop> loop;
    std::thread thread;
    mutable std::mutex stateMutex; // 保护 loop 的访问，确保线程安全
    std::mutex stopMutex; // 保护 stop() 的调用，确保同时只有一个线程执行 quit + join
    std::condition_variable loopReadyCond;
    std::function<void(EventLoop*)> initCallback;

public:
    EventLoopThread(std::function<void(EventLoop*)> initCallback = nullptr);
    ~EventLoopThread();

    EventLoopThread(const EventLoopThread&) = delete;
    EventLoopThread& operator=(const EventLoopThread&) = delete;

    EventLoop* startLoop();
    EventLoop* getLoop() const;
    void stop(); // 不能在 loop 线程调用
};