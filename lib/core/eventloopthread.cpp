#include "core/eventloopthread.h"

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

    // 上一次初始化失败的线程已经退出，先回收；否则给 thread 赋值会触发 terminate
    if (thread.joinable())
    {
        lock.unlock();
        thread.join();
        lock.lock();
        if (loop)
        {
            return loop.get();
        }
    }

    initException = nullptr;
    initDone = false;

    thread = std::thread([this]() {
        std::unique_ptr<EventLoop> localLoop;

        // 初始化失败不能静默：既要把主线程从 wait 里叫醒，也要把异常带回去
        try
        {
            localLoop = std::make_unique<EventLoop>();

            // 执行用户回调，进行线程特定的初始化
            if (initCallback)
            {
                initCallback(localLoop.get());
            }
        }
        catch (...)
        {
            // localLoop 在栈展开时析构，已经创建的 fd 随之关闭
            std::lock_guard<std::mutex> guard(stateMutex);
            initException = std::current_exception();
            initDone = true;
            loopReadyCond.notify_one();
            return; // 异常不能穿出线程函数，否则 std::terminate
        }

        // 通知主线程：subLoop 已就绪
        {
            std::lock_guard<std::mutex> guard(stateMutex);
            loop = std::move(localLoop);
            initDone = true;
            loopReadyCond.notify_one();
        }

        // 启动事件循环
        loop->loop();
    });

    loopReadyCond.wait(lock, [this]() { return initDone; });

    if (initException)
    {
        std::exception_ptr exception = initException;
        initException = nullptr;
        std::rethrow_exception(exception);
    }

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

    // 等待初始化结束：失败时线程已经返回，下面直接 join 即可
    bool loopReady = false;
    {
        std::unique_lock<std::mutex> lock(stateMutex);
        loopReadyCond.wait(lock, [this]() { return initDone; });
        loopReady = (loop != nullptr);
    }

    if (loopReady)
    {
        loop->quit(); // 停止事件循环
    }

    if (thread.joinable())
    {
        thread.join(); // 等待线程退出
    }
}