#pragma once

#include "socket/socket.h"
#include <unordered_map>
#include <memory>
#include "core/channel.h"
#include "core/eventloop.h"
#include "core/connection.h"
#include "core/buffer.h"
#include "core/eventloopthreadpool.h"
#include <cstddef>
#include <mutex>
#include <atomic>
#include <chrono>
#include <condition_variable>

class TcpServer {
private:
    nl::Socket server;
    EventLoop mainloop;
    size_t numThreads;

    std::unique_ptr<Channel> serverChannel;

    // 连接表 connections 会被 mainloop 和各 ioLoop 访问，必须加锁
    std::unordered_map<Connection*, std::shared_ptr<Connection>> connections;
    std::mutex connectionsMutex;

    std::unique_ptr<EventLoopThreadPool> threadPool;

    Connection::ConnectionCallback connectionCallback;
    Connection::MessageCallback messageCallback;
    Connection::CloseCallback closeCallback;

    // ===== 优雅停止 =====
    std::atomic<bool> stopping_{false}; // 已进入停止流程，供 onClose 判断
    std::chrono::milliseconds stopTimeout_{5000}; // 等待连接自然排空的最长时间，超时后 forceClose

    std::mutex stopMutex_; // 串行化 stop()，只允许一个线程执行停止流程
    std::condition_variable stopCv_; // 必须和 connectionsMutex 配套使用
    bool drainStarted_ = false;      // 受 connectionsMutex 保护
    bool stopped_ = false;           // 受 connectionsMutex 保护

    // 空闲文件描述符，用于处理 EMFILE 错误
    int idleFd_ = -1;

public:
    TcpServer(size_t numThreads = 0);
    ~TcpServer();

    TcpServer(const TcpServer&) = delete;
    TcpServer& operator=(const TcpServer&) = delete;

    bool start(const std::string& ip, int port);
    void run();

    // 阻塞式优雅停止
    // 契约：必须在 run() 之后调用，且只能由非 ioLoop 线程调用
    void stop();

    void setConnectionCallback(const Connection::ConnectionCallback& cb) { connectionCallback = cb; }
    void setMessageCallback(const Connection::MessageCallback& cb) { messageCallback = cb; }
    void setCloseCallback(const Connection::CloseCallback& cb) { closeCallback = cb; }

    // 等待连接自然排空的最长时间，超时后 forceClose；必须在 stop() 之前设置
    void setStopTimeout(std::chrono::milliseconds timeout) { stopTimeout_ = timeout; }

private:
    void handleAccept(); // accept 新连接
    void onConnection(Connection* conn); // 连接建立/断开回调（转发给用户）
    void onMessage(Connection* conn, Buffer* buffer); // 消息到达回调（转发给用户）
    void onClose(Connection* conn); // 连接关闭回调（清理资源）
    void beginStopInLoop(); // 在 mainloop 中开始优雅停止
};