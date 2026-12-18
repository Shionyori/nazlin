#pragma once

#include "core/epoll.h"
#include <vector>
#include "core/channel.h"
#include <atomic>
#include <thread>
#include <functional>
#include <memory>
#include <mutex>
#include "core/timerqueue.h"
#include <chrono>

class EventLoop {
private:
    Epoll epoll;

    std::vector<Channel*> activeChannels;

    std::atomic<bool> looping;
    std::atomic<bool> isQuit;
    std::atomic<bool> callingPendingFunctors;

    std::atomic<std::thread::id> threadId; // loop 线程写入，其他线程可能读取

    int wakeupFd;
    std::unique_ptr<Channel> wakeupChannel;

    std::mutex pendingMutex;
    std::vector<std::function<void()>> pendingFunctors;

    std::unique_ptr<TimerQueue> timerQueue_;
    std::unique_ptr<Channel> timerChannel_;

public:
    EventLoop(int maxEvents = 1024);
    ~EventLoop();

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    void loop();
    void quit();

    // 返回 epoll_ctl 是否成功：监听/连接注册失败必须让调用方看到
    bool addChannel(Channel* channel);
    bool updateChannel(Channel* channel);
    bool removeChannel(Channel* channel);

    void runInLoop(const std::function<void()>& cb);
    void queueInLoop(const std::function<void()>& cb);

    bool isInLoopThread() const;

    using TimerId = TimerQueue::TimerId;

    // 定时器接口必须在 loop 线程调用，跨线程只能通过 runInLoop 间接调用
    TimerId runAfter(std::chrono::milliseconds delay, std::function<void()> callback);
    TimerId runEvery(std::chrono::milliseconds interval, std::function<void()> callback);
    void cancelTimer(TimerId id);

private:
    void wakeup();
    void handleWakeupRead();
    void doPendingFunctors();
};