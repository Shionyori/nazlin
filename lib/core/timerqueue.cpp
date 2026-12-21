#include "core/timerqueue.h"
#include "base/logger.h"

#include <sys/timerfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <ctime>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

TimerQueue::TimerQueue()
{
    fd_ = ::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (fd_ < 0) {
        throw std::runtime_error(std::string("timerfd_create failed: ") + std::strerror(errno));
    }
}

TimerQueue::~TimerQueue()
{
    if (fd_ >= 0)
    {
        ::close(fd_);
    }
}

TimerQueue::TimerId TimerQueue::addTimer(Clock::time_point expiration, 
                                         std::chrono::milliseconds interval, 
                                         std::function<void()> callback, 
                                         bool is_periodc)
{
    const TimerId id = nextId_++;

    Entry entry{id, expiration, interval, callback, is_periodc};

    auto it = timers_.emplace(expiration, std::move(entry));
    index_[id] = it;

    armTimer();
    return id;
}

void TimerQueue::armTimer()
{
    if (inHandleRead_)
    {
        return;
    }

    if (timers_.empty())
    {
        if (!armed_)
        {
            return;
        }

        struct itimerspec spec{};
        if (::timerfd_settime(fd_, 0, &spec, nullptr) < 0)
        {
            LOG_ERROR("timer") << "timerfd_settime failed: " << std::strerror(errno);
        }
        armed_ = false;
        return;
    }

    const Clock::time_point expiration = timers_.begin()->first;
    if (armed_ && armedUntil_ == expiration)
    {
        return;
    }

    const Clock::time_point now = Clock::now();
    const auto delay = expiration > now ? expiration - now : Clock::duration::zero();

    // 确保最小延迟为 1ns，避免 timerfd_settime 返回 EINVAL
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(delay);
    if (ns.count() <= 0)
    {
        ns = std::chrono::nanoseconds(1);
    }

    struct itimerspec spec{};
    spec.it_value.tv_sec = static_cast<time_t>(ns.count() / 1000000000LL);
    spec.it_value.tv_nsec = static_cast<long>(ns.count() % 1000000000LL);

    if (::timerfd_settime(fd_, 0, &spec, nullptr) < 0)
    {
        LOG_ERROR("timer") << "timerfd_settime failed: " << std::strerror(errno);
        armed_ = false;
        return;
    }

    armed_ = true;
    armedUntil_ = expiration;
}

TimerQueue::TimerId TimerQueue::runAfter(std::chrono::milliseconds delay, std::function<void()> callback)
{
    if (delay.count() < 0) 
    {
        delay = std::chrono::milliseconds(0);
    }

    return addTimer(Clock::now() + delay, std::chrono::milliseconds(0), std::move(callback), false);
}

TimerQueue::TimerId TimerQueue::runEvery(std::chrono::milliseconds interval, std::function<void()> callback)
{
    if (interval.count() <= 0)
    {
        throw std::invalid_argument("TimeQueue::runEvery interval must be positive");
    }

    return addTimer(Clock::now() + interval, interval, std::move(callback), true);
}

void TimerQueue::cancel(TimerId id)
{
    const auto it = index_.find(id);
    if (it == index_.end())
    {
        return;
    }

    timers_.erase(it->second);
    index_.erase(it);
    armTimer();
}

void TimerQueue::handleRead()
{
    uint64_t expirations = 0;
    while (true)
    {
        const ssize_t n = ::read(fd_, &expirations, sizeof(expirations));
        if (n == static_cast<ssize_t>(sizeof(expirations)))
        {
            continue;
        }
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        break;
    }

    const Clock::time_point now = Clock::now();

    inHandleRead_ = true;
    armed_ = false;

    while (!timers_.empty() && timers_.begin()->first <= now)
    {
        auto it = timers_.begin();
        Entry entry = std::move(it->second);
        timers_.erase(it);
        index_.erase(entry.id);

        // 周期性定时器先重新入队，保证回调中 cancel(id) 能生效
        if (entry.is_periodic)
        {
            // 用 now + interval（now 是本轮 handleRead 的起点）而不是 entry.expiration + interval
            // 因为重新入队发生在回调之前，回调自身的耗时不会累积到后续周期，周期不会逐次漂移
            // 回调阻塞超过一个周期的代价，只是恢复时立即补发一次，不会连发
            entry.expiration = now + entry.interval;

            auto newIt = timers_.emplace(entry.expiration, entry);
            index_[entry.id] = newIt;
        }

        try
        {
            if (entry.callback)
            {
                entry.callback();
            }
        }
        catch (const std::exception& e)
        {
            LOG_ERROR("timer") << "TimerQueue callback exception: "
                               << e.what();
        }
        catch (...)
        {
            LOG_ERROR("timer") << "TimerQueue callback unknown exception";
        }
    }

    inHandleRead_ = false;
    armTimer();
}