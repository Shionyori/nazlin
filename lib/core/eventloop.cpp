#include "core/eventloop.h"
#include "base/logger.h"

#include <sys/eventfd.h>
#include <unistd.h>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <cassert>
#include <exception>
#include <iostream>

namespace
{
class PendingFunctorsGuard
{
public:
    explicit PendingFunctorsGuard(std::atomic<bool>& flag) : flag_(flag) { flag_.store(true); }
    ~PendingFunctorsGuard() { flag_.store(false); }

    PendingFunctorsGuard(const PendingFunctorsGuard&) = delete;
    PendingFunctorsGuard& operator=(const PendingFunctorsGuard&) = delete;

private:
    std::atomic<bool>& flag_;
};
} // namespace

EventLoop::EventLoop(int maxEvents)
    : epoll(maxEvents),
      looping(false),
      isQuit(false),
      callingPendingFunctors(false),
      threadId(),
      wakeupFd(-1)
{
    wakeupFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wakeupFd >= 0)
    {
        wakeupChannel = std::make_unique<Channel>(wakeupFd);
        wakeupChannel->setEvents(EPOLLIN);
        wakeupChannel->setReadCallback([this]()
                                       { handleWakeupRead(); });
        epoll.add(wakeupChannel.get());
    }

    timerQueue_ = std::make_unique<TimerQueue>();
    timerChannel_ = std::make_unique<Channel>(timerQueue_->fd());
    timerChannel_->setEvents(EPOLLIN);
    timerChannel_->setReadCallback([this]() {
        timerQueue_->handleRead();
    });
    epoll.add(timerChannel_.get());
}

EventLoop::~EventLoop()
{
    if (timerChannel_)
    {
        epoll.del(timerChannel_.get());
    }

    if (wakeupChannel)
    {
        epoll.del(wakeupChannel.get());
    }

    if (wakeupFd >= 0)
    {
        close(wakeupFd);
    }
}

void EventLoop::loop()
{
    threadId.store(std::this_thread::get_id());
    looping = true;

    while (!isQuit)
    {
        int n = epoll.wait(-1); // 阻塞等待事件发生
        if (n < 0)
        {
            // 出现非 EINTR 错误，退出循环
            isQuit = true;
            break;
        }
        activeChannels.clear(); // 清空上一次的就绪事件列表

        // 将就绪事件对应的 Channel 添加到 activeChannels 中
        for (int i = 0; i < n; i++)
        {
            Channel *channel = epoll.getChannel(i);
            if (channel)
            {
                channel->setRevents(epoll.getEvent(i).events);
                activeChannels.push_back(channel);
            }
        }
        // 处理所有就绪事件（分发事件到对应的 Channel）
        for (Channel *channel : activeChannels)
        {
            channel->handleEvent();
        }
        // 处理 pendingFunctors 中的任务
        doPendingFunctors();
    }
    looping = false;
}

bool EventLoop::addChannel(Channel *channel)
{
    // 契约：只能在 loop 线程注册；loop 启动前（TcpServer::start）例外
    assert((!looping.load() || isInLoopThread()) && "addChannel must be called in loop thread");

    if (!channel)
    {
        return false;
    }
    if (!epoll.add(channel))
    {
        LOG_ERROR("eventloop") << "epoll add channel failed (fd=" << channel->getFd()
                                << "): " << std::strerror(errno);
        return false;
    }
    return true;
}

bool EventLoop::updateChannel(Channel *channel)
{
    assert((!looping.load() || isInLoopThread()) && "updateChannel must be called in loop thread");

    if (!channel)
    {
        return false;
    }
    if (!epoll.mod(channel))
    {
        LOG_ERROR("eventloop") << "epoll mod channel failed (fd=" << channel->getFd()
                                << "): " << std::strerror(errno);
        return false;
    }
    return true;
}

bool EventLoop::removeChannel(Channel *channel)
{
    assert((!looping.load() || isInLoopThread()) && "removeChannel must be called in loop thread");

    if (!channel)
    {
        return false;
    }
    if (!epoll.del(channel))
    {
        LOG_ERROR("eventloop") << "epoll del channel failed (fd=" << channel->getFd()
                                << "): " << std::strerror(errno);
        return false;
    }
    return true;
}
void EventLoop::quit()
{
    isQuit = true;
    wakeup();
}

void EventLoop::runInLoop(const std::function<void()> &cb)
{
    if (!cb)
    {
        return;
    }
    if (isInLoopThread())
    {
        cb();
        return;
    }

    queueInLoop(cb);
}

void EventLoop::queueInLoop(const std::function<void()> &cb)
{
    if (!cb)
    {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(pendingMutex);
        pendingFunctors.push_back(cb);
    }

    if (!isInLoopThread() || callingPendingFunctors.load())
    {
        wakeup();
    }
}

bool EventLoop::isInLoopThread() const
{
    return threadId.load() == std::this_thread::get_id();
}

void EventLoop::wakeup()
{
    if (wakeupFd < 0)
    {
        return;
    }

    uint64_t one = 1;
    ssize_t n = write(wakeupFd, &one, sizeof(one));
    (void)n;
}

void EventLoop::handleWakeupRead()
{
    if (wakeupFd < 0)
    {
        return;
    }

    uint64_t value;
    while (true)
    {
        ssize_t n = read(wakeupFd, &value, sizeof(value));
        if (n == sizeof(value))
        {
            continue;
        }
        if (n < 0 && errno == EAGAIN)
        {
            break;
        }
        break;
    }
}

void EventLoop::doPendingFunctors()
{
    std::vector<std::function<void()>> functors;

    // 用 PendingFunctorsGuard 以 RAII 方式复位 callingPendingFunctors
    // 守卫在 swap 之前构造，保证 queueInLoop() 在窗口期内仍能看到 true 并唤醒 loop
    PendingFunctorsGuard guard(callingPendingFunctors);
    {
        std::lock_guard<std::mutex> lock(pendingMutex);
        functors.swap(pendingFunctors);
    }

    // 每个 functor 单独 try/catch，异常记录到 stderr 后继续执行下一个
    for (const auto &fn : functors)
    {
        if (!fn)
        {
            continue;
        }

        try
        {
            fn();
        }
        catch (const std::exception &e)
        {
            LOG_ERROR("eventloop") << "pending functor threw: " << e.what();
        }
        catch (...)
        {
            LOG_ERROR("eventloop") << "pending functor threw an unknown exception";
        }
    }
}

EventLoop::TimerId EventLoop::runAfter(std::chrono::milliseconds delay, std::function<void()> callback)
{
    return timerQueue_->runAfter(delay, std::move(callback));
}

EventLoop::TimerId EventLoop::runEvery(std::chrono::milliseconds interval, std::function<void()> callback)
{
    return timerQueue_->runEvery(interval, std::move(callback));
}

void EventLoop::cancelTimer(TimerId id)
{
    timerQueue_->cancel(id);
}