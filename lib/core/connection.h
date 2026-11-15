#pragma once

#include <functional>
#include <memory>
#include <string>

#include "buffer.h"
#include "channel.h"
#include "eventloop.h"
#include "socket.h"

using namespace nl;

class Connection : public std::enable_shared_from_this<Connection> {
public:
    using ConnectionCallback = std::function<void(Connection*)>;
    using MessageCallback = std::function<void(Connection*, Buffer*)>;
    using CloseCallback = std::function<void(Connection*)>;
    using DrainCallback = std::function<void(Connection*)>;

    Connection(EventLoop* loop, Socket&& socket);
    ~Connection();

    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    int fd() const { return socket.getFd(); }
    EventLoop* getLoop() const { return loop; }

    // 仅应在连接所属的 ioLoop 线程调用
    bool connected() const { return state == State::Connected; }

    void setConnectionCallback(const ConnectionCallback& cb) { connectionCallback = cb; }
    void setMessageCallback(const MessageCallback& cb) { messageCallback = cb; }
    void setCloseCallback(const CloseCallback& cb) { closeCallback = cb; }
    void setDrainCallback(const DrainCallback& cb) { drainCallback = cb; }

    void connectEstablished();
    void connectDestroyed();

    void send(const std::string& data);
    void shutdown();
    void forceClose(); // 强制关闭连接
    void drain();      // 优雅关闭连接（等待缓冲区排空后再关闭）

    Buffer* inputBufferPtr() { return &inputBuffer; }
    Buffer* outputBufferPtr() { return &outputBuffer; }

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
    void shutdownInLoop();
    void forceCloseInLoop(); // 强制关闭连接的具体实现
    void drainInLoop();      // 优雅关闭连接的具体实现

private:
    EventLoop* loop;
    Socket socket;
    std::unique_ptr<Channel> channel;

    State state;
    Buffer inputBuffer;
    Buffer outputBuffer;

    ConnectionCallback connectionCallback;
    MessageCallback messageCallback;
    CloseCallback closeCallback;
    DrainCallback drainCallback;
};
