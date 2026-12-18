#pragma once

#include "core/eventloop.h"
#include "core/eventloopthread.h"
#include <vector>
#include <memory>

class EventLoopThreadPool {
private:
    EventLoop* baseLoop;
    size_t numThreads;
    std::vector<std::unique_ptr<EventLoopThread>> threads;
    std::vector<EventLoop*> loops;
    size_t next; // 轮询索引

public:
    EventLoopThreadPool(EventLoop* baseLoop, size_t numThreads);
    ~EventLoopThreadPool() = default;

    EventLoopThreadPool(const EventLoopThreadPool&) = delete;
    EventLoopThreadPool& operator=(const EventLoopThreadPool&) = delete;

    // 任一线程初始化失败时返回 false，并回收已经启动的线程
    bool start();
    void stop(); // 停止线程池中的所有线程和事件循环
    
    EventLoop* getNextLoop();
    std::vector<EventLoop*> getAllLoops();
};