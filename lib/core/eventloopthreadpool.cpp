#include "core/eventloopthreadpool.h"
#include "base/logger.h"

#include <exception>
#include <iostream>

EventLoopThreadPool::EventLoopThreadPool(EventLoop* baseLoop, size_t numThreads)
    : baseLoop(baseLoop), numThreads(numThreads), next(0)
{
    // 预先分配线程和事件循环的空间，避免在 start() 中频繁扩容
    threads.reserve(numThreads);
    loops.reserve(numThreads);
}

bool EventLoopThreadPool::start()
{
    for (size_t i = 0; i < numThreads; ++i)
    {
        auto thread = std::make_unique<EventLoopThread>();

        EventLoop *loop = nullptr;
        try
        {
            loop = thread->startLoop();
        }
        catch (const std::exception &e)
        {
            // 允许抛异常后重试，所以这里不能留下半启动的线程
            LOG_ERROR("eventloop") << "EventLoopThreadPool: thread " << i
                                    << " init failed: " << e.what();
            stop();
            return false;
        }

        threads.push_back(std::move(thread));
        loops.push_back(loop);
    }
    return true;
}

void EventLoopThreadPool::stop()
{
    for (auto& thread : threads)
    {
        if (thread)
        {
            thread->stop();
        }
    }
    threads.clear();
    loops.clear();
    next = 0;
}

EventLoop* EventLoopThreadPool::getNextLoop()
{
    if (loops.empty())
    {
        return baseLoop;
    }
    EventLoop* loop = loops[next];
    next = (next + 1) % loops.size();
    return loop;
}

std::vector<EventLoop*> EventLoopThreadPool::getAllLoops()
{
    if (loops.empty())
    {
        return { baseLoop };
    }
    return loops;
}