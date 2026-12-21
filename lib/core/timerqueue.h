#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <unordered_map>

class TimerQueue {
public:
    using TimerId = uint64_t;
    using Clock = std::chrono::steady_clock;

    TimerQueue();
    ~TimerQueue();

    TimerQueue(const TimerQueue&) = delete;
    TimerQueue operator=(const TimerQueue&) = delete;
    
    int fd() const { return fd_; }

    // 设置并添加逻辑定时器
    TimerId runAfter(std::chrono::milliseconds delay, std::function<void()> callback);
    TimerId runEvery(std::chrono::milliseconds interval, std::function<void()> callback);

    // 取消逻辑定时器
    void cancel(TimerId id);

    // 处理已到期的逻辑定时器（timerfd 可读，说明倒计时已结束）
    void handleRead();

private:
    struct Entry {
        TimerId id;
        Clock::time_point expiration;
        std::chrono::milliseconds interval;
        std::function<void()> callback;
        bool is_periodic;
    };

    using TimerMap = std::multimap<Clock::time_point, Entry>;
    using TimerIterator = TimerMap::iterator;

    // 添加一个逻辑定时器
    TimerId addTimer(Clock::time_point expiration, std::chrono::milliseconds interval, std::function<void()> callback, bool is_periodc);

    // 重置 timerfd 的倒计时（设为列队中最早的逻辑定时器的剩余时间）
    void armTimer();

    int fd_; // 内核中真正负责倒计时的 timerfd
    TimerId nextId_ = 1;
    TimerMap timers_;
    std::unordered_map<TimerId, TimerIterator> index_;
    bool armed_ = false;
    Clock::time_point armedUntil_{};
    bool inHandleRead_ = false;
};
