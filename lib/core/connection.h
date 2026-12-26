#pragma once

#include <functional>
#include <memory>
#include <string>

#include "core/buffer.h"
#include "core/channel.h"
#include "core/eventloop.h"
#include "socket/socket.h"

#include <chrono>

class Connection : public std::enable_shared_from_this<Connection> {
public:
    using ConnectionCallback = std::function<void(Connection*)>;
    using MessageCallback = std::function<void(Connection*, Buffer*)>;
    using CloseCallback = std::function<void(Connection*)>;
    using DrainCallback = std::function<void(Connection*)>;
    // 输出缓冲水位回调
    using WaterMarkCallback = std::function<void(Connection*, size_t)>;

    Connection(EventLoop* loop, nl::Socket&& socket);
    ~Connection();

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    int fd() const { return this->socket.getFd(); }
    EventLoop* getLoop() const { return loop; }

    // 连接级用户上下文，供上层挂载协议状态
    void setContext(const std::shared_ptr<void>& context) { context_ = context; }
    std::shared_ptr<void> getContext() const { return context_; }
    void clearContext() { context_.reset(); }

    // 仅应在连接所属的 ioLoop 线程调用
    bool connected() const { return state == State::Connected; }

    void setConnectionCallback(const ConnectionCallback& cb) { connectionCallback = cb; }
    void setMessageCallback(const MessageCallback& cb) { messageCallback = cb; }
    void setCloseCallback(const CloseCallback& cb) { closeCallback = cb; }
    void setDrainCallback(const DrainCallback& cb) { drainCallback = cb; }

    // 输出缓冲背压：高水位通知、低水位恢复、硬上限关闭
    void setHighWaterMark(size_t bytes) { highWaterMark_ = bytes; }
    void setLowWaterMark(size_t bytes) { lowWaterMark_ = bytes; }
    void setOutputBufferLimit(size_t bytes) { outputBufferLimit_ = bytes; }
    void setHighWaterCallback(const WaterMarkCallback& cb) { highWaterCallback_ = cb; }
    void setLowWaterCallback(const WaterMarkCallback& cb) { lowWaterCallback_ = cb; }

    // 当前待发送字节数
    size_t outputBufferBytes() const { return outputBuffer.readableBytes(); }

    void connectEstablished();

    void send(const std::string& data);

    void shutdownWrite(); // 半关闭写方向，保留读方向等待对端关闭
    void closeAfterWrite(); // 当前输出发送完后完整关闭连接
    void forceClose(); // 强制关闭连接
    void drain();      // 优雅关闭连接（等待缓冲区排空后再关闭）

    Buffer* inputBufferPtr() { return &inputBuffer; }
    Buffer* outputBufferPtr() { return &outputBuffer; }

    // 空闲超时；0 表示禁用，应在连接所属 ioLoop 线程调用
    void setIdleTimeout(std::chrono::milliseconds timeout);

private:
    enum class State {
        Connecting,
        Connected,
        Disconnecting,
        Disconnected,
    };

    void setState(State s) { state = s; }

    void handleRead();
    void handleWrite();
    void handleClose();
    void handleError();

    void sendInLoop(const char* data, size_t len);
    void shutdownWriteInLoop();
    void closeAfterWriteInLoop();
    void forceCloseInLoop(); // 强制关闭连接的具体实现
    void drainInLoop();      // 优雅关闭连接的具体实现

    // 检查硬上限后追加数据，失败表示连接已关闭
    bool appendOutput(const char* data, size_t len);
    // 检查是否越过高水位
    void checkHighWaterMark();

    void refreshIdleTimer();
    void cancelIdleTimer();
    void handleIdleTimeout();

private:
    EventLoop* loop;
    nl::Socket socket;
    std::unique_ptr<Channel> channel;
    std::shared_ptr<void> context_;

    State state;
    bool closeAfterWrite_ = false;
    Buffer inputBuffer;
    Buffer outputBuffer;

    ConnectionCallback connectionCallback;
    MessageCallback messageCallback;
    CloseCallback closeCallback;
    DrainCallback drainCallback;

    // 输出缓冲水位与状态（默认 64/32/128 MiB）
    size_t highWaterMark_ = 64 * 1024 * 1024;
    size_t lowWaterMark_ = 32 * 1024 * 1024;
    size_t outputBufferLimit_ = 128 * 1024 * 1024;
    bool highWaterMarked_ = false;
    WaterMarkCallback highWaterCallback_;
    WaterMarkCallback lowWaterCallback_;

    std::chrono::milliseconds idleTimeout_{0};
    EventLoop::TimerId idleTimerId_{0};
};
