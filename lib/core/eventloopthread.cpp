#include "eventloopthread.h"

EventLoopThread::EventLoopThread(std::function<void(EventLoop*)> initCallback)
    : initCallback(std::move(initCallback)) {}

EventLoopThread::~EventLoopThread()
{
    stop();
}

EventLoop* EventLoopThread::startLoop()
{
    std::unique_lock<std::mutex> lock(stateMutex);
    if (loop)
    {
        return loop.get(); // 如果事件循环已启动，直接返回
    }

    thread = std::thread([this]() {
        std::unique_ptr<EventLoop> localLoop = std::make_unique<EventLoop>();

        // 执行用户回调，进行线程特定的初始化
        if (initCallback)
        {
            initCallback(localLoop.get());
        }

        // 通知主线程：subLoop 已就绪
        {
            std::lock_guard<std::mutex> guard(stateMutex);
            loop = std::move(localLoop);
            loopReadyCond.notify_one();
        }

        // 启动事件循环
        loop->loop();
    });

    loopReadyCond.wait(lock, [this]() { return loop != nullptr; });

    return loop.get();
}

EventLoop* EventLoopThread::getLoop() const
{
    std::lock_guard<std::mutex> lock(stateMutex);
    return loop.get();
}

void EventLoopThread::stop()
{
    // 只允许一个调用者执行 quit + join，并发调用者在这里等待
    std::lock_guard<std::mutex> stopLock(stopMutex);

    {
        std::lock_guard<std::mutex> lock(stateMutex);
        if (!thread.joinable())
        {
            return; // 线程未启动或已停止
        }
    }

    // 等待 startLoop() 完成，确保 loop 已就绪
    {
        std::unique_lock<std::mutex> lock(stateMutex);
        loopReadyCond.wait(lock, [this]() { return loop != nullptr; });
    }

    loop->quit(); // 停止事件循环

    if (thread.joinable())
    {
        thread.join(); // 等待线程退出
    }
}