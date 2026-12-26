#include "core/connection.h"
#include "base/logger.h"

#include <cerrno>
#include <sys/epoll.h>
#include <sys/socket.h>

#include <iostream>
#include <cstring>

Connection::Connection(EventLoop* loop_, nl::Socket&& socket_)
    : loop(loop_),
      socket(std::move(socket_)),
      channel(std::make_unique<Channel>(socket.getFd(), &socket)),
      state(State::Connecting),
      inputBuffer(),
      outputBuffer()
{
    channel->setReadCallback([this]() { handleRead(); });
    channel->setWriteCallback([this]() { handleWrite(); });
    channel->setErrorCallback([this]() { handleError(); });
}

Connection::~Connection()
{
    // 避免定时器一直持有 weak_ptr 导致 Connection 对象无法销毁
    if (idleTimerId_ != 0 && loop->isInLoopThread())
    {
        loop->cancelTimer(idleTimerId_);
        idleTimerId_ = 0;
    }
}

void Connection::connectEstablished()
{
    setState(State::Connected);
    channel->setEvents(EPOLLIN);
    loop->addChannel(channel.get());

    if (connectionCallback)
    {
        connectionCallback(this);
    }

    refreshIdleTimer();
}

void Connection::send(const std::string& data)
{
    // 如果当前线程是 EventLoop 所在的线程，直接调用 sendInLoop 发送数据
    if (loop->isInLoopThread())
    {
        sendInLoop(data.data(), data.size());
        return;
    }

    // 如果直接捕获 this 指针，它可能在调用前就因为 Connection 对象的销毁而悬空
    // 所以这里用 weak_ptr 来避免悬空指针问题
    auto weak = weak_from_this();
    loop->runInLoop([weak, data]() {
        if (auto self = weak.lock()) // 如果 Connection 对象存在，就会创建一个 shared_ptr
        {
            // 再由这个 shared_ptr 调用 sendInLoop()
            self->sendInLoop(data.data(), data.size());
        }
    });
}

void Connection::shutdownWrite()
{
    if (loop->isInLoopThread())
    {
        shutdownWriteInLoop();
        return;
    }

    // 同上，使用 weak_ptr 避免跨线程访问已销毁的连接
    auto weak = weak_from_this();
    loop->runInLoop([weak]() {
        if (auto self = weak.lock())
        {
            self->shutdownWriteInLoop();
        }
    });
}

void Connection::closeAfterWrite()
{
    if (loop->isInLoopThread())
    {
        closeAfterWriteInLoop();
        return;
    }

    auto weak = weak_from_this();
    loop->runInLoop([weak]() {
        if (auto self = weak.lock())
        {
            self->closeAfterWriteInLoop();
        }
    });
}

void Connection::closeAfterWriteInLoop()
{
    if (state == State::Disconnected)
    {
        return;
    }

    closeAfterWrite_ = true;
    if (state == State::Connected)
    {
        setState(State::Disconnecting);
    }

    if (outputBuffer.readableBytes() == 0)
    {
        forceCloseInLoop();
    }
}

// 关闭连接全部放到在所属的 ioLoop 线程中进行，避免跨线程操作
void Connection::shutdownWriteInLoop()
{
    if (state != State::Connected)
    {
        return;
    }

    setState(State::Disconnecting);

    if (outputBuffer.readableBytes() == 0)
    {
        ::shutdown(socket.getFd(), SHUT_WR);
    }
}

void Connection::forceClose()
{
    // 如果当前线程是 EventLoop 所在的线程，直接调用 handleClose 关闭连接
    if (loop->isInLoopThread())
    {
        forceCloseInLoop();
        return;
    }

    // 否则，添加一个关闭任务到任务队列中，由 EventLoop 所在的线程来执行关闭操作
    auto weak = weak_from_this();
    loop->runInLoop([weak]() {
        if (auto self = weak.lock())
        {
            self->forceCloseInLoop();
        }
    });
}

void Connection::forceCloseInLoop()
{
    if (state == State::Disconnected)
    {
        socket.close();
        return;
    }

    handleClose(); // removeChannel + closeCallback
    socket.close(); // 不依赖对象析构，立即释放 fd
}

void Connection::drain()
{
    if (loop->isInLoopThread())
    {
        drainInLoop();
        return;
    }

    // 跨线程时用 weak_ptr 保证调用时对象还在
    auto weak = weak_from_this();
    loop->runInLoop([weak]() {
        if (auto self = weak.lock())
        {
            self->drainInLoop();
        }
    });
}

void Connection::drainInLoop()
{
    if (state != State::Connected)
    {
        return;
    }

    // 上层注册了回调：由上层决定什么时候真正关闭
    if (drainCallback)
    {
        drainCallback(this);
        return;
    }
    // 没有注册回调时默认半关闭，等待对端读完 FIN 后退出
    shutdownWriteInLoop();
}

void Connection::handleRead()
{
    int savedErrno = 0;
    const ssize_t n = inputBuffer.readFd(socket.getFd(), &savedErrno);

    if (n > 0)
    {
        if (messageCallback)
        {
            messageCallback(this, &inputBuffer);
        }

        if (state == State::Connected)
        {
            refreshIdleTimer();
        }

        return;
    }

    if (n == 0)
    {
        handleClose();
        return;
    }

    if (savedErrno != EAGAIN && savedErrno != EWOULDBLOCK)
    {
        handleClose();
    }
}

void Connection::handleWrite()
{
    if ((channel->getEvents() & EPOLLOUT) == 0)
    {
        return;
    }
    const ssize_t n = socket.send(outputBuffer.peek(), outputBuffer.readableBytes(), MSG_NOSIGNAL);
    if (n < 0)
    {
        if (errno != EAGAIN && errno != EWOULDBLOCK)
        {
            handleClose();
        }
        return;
    }
    outputBuffer.retrieve(n);

    if (state == State::Connected)
    {
        refreshIdleTimer();
    }

    // 回落到低水位，解除背压
    if (highWaterMarked_ && outputBuffer.readableBytes() <= lowWaterMark_)
    {
        highWaterMarked_ = false;
        if (lowWaterCallback_)
        {
            lowWaterCallback_(this, outputBuffer.readableBytes());
            if (state == State::Disconnected)
            {
                return;
            }
        }
    }

    if (outputBuffer.readableBytes() == 0)
    {
        if (closeAfterWrite_)
        {
            forceCloseInLoop();
            return;
        }

        channel->setEvents(channel->getEvents() & ~EPOLLOUT);
        loop->updateChannel(channel.get());

        if (state == State::Disconnecting)
        {
            ::shutdown(socket.getFd(), SHUT_WR);
        }
    }
}

void Connection::handleClose()
{
    cancelIdleTimer();

    if (state == State::Disconnected)
    {
        return;
    }

    setState(State::Disconnected);
    loop->removeChannel(channel.get());

    if (closeCallback)
    {
        closeCallback(this);
    }
}

void Connection::handleError()
{
    int err = 0;
    socklen_t len = sizeof(err);
    if (getsockopt(socket.getFd(), SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err != 0)
    {
        LOG_WARN("conn") << "Connection error: " << strerror(err);
    }
    else
    {
        LOG_WARN("conn") << "Connection error: HUP";
    }

    handleClose();
}

void Connection::sendInLoop(const char* data, size_t len)
{
    if (state != State::Connected)
    {
        return;
    }

    // 优先直接写
    if ((channel->getEvents() & EPOLLOUT) == 0 && outputBuffer.readableBytes() == 0)
    {
        const ssize_t n = socket.send(data, len);
        if (n >= 0)
        {
            const size_t sent = static_cast<size_t>(n);
            if (sent == len)
            {
                return;
            }
            if (!appendOutput(data + sent, len - sent))
            {
                return;
            }
        }
        else
        {
            if (errno != EAGAIN && errno != EWOULDBLOCK)
            {
                handleClose();
                return;
            }
            if (!appendOutput(data, len))
            {
                return;
            }
        }
    }
    else
    {
        if (!appendOutput(data, len))
        {
            return;
        }
    }

    if ((channel->getEvents() & EPOLLOUT) == 0)
    {
        channel->setEvents(channel->getEvents() | EPOLLOUT);
        loop->updateChannel(channel.get());
    }

    // 注册 EPOLLOUT 后再检查水位
    checkHighWaterMark();
}

bool Connection::appendOutput(const char* data, size_t len)
{
    const size_t current = outputBuffer.readableBytes();

    // 先检查硬上限，避免先分配一大块再关闭
    if (current > outputBufferLimit_ ||
        len > outputBufferLimit_ - current)
    {
        LOG_ERROR("conn") << "Connection output buffer limit exceeded: fd=" << socket.getFd()
                           << " current=" << current
                           << " append=" << len
                           << " limit=" << outputBufferLimit_;
        forceCloseInLoop();
        return false;
    }

    outputBuffer.append(data, len);
    return true;
}

void Connection::checkHighWaterMark()
{
    // 只在首次越过高水位时通知
    if (highWaterMarked_)
    {
        return;
    }

    const size_t bytes = outputBuffer.readableBytes();
    if (bytes < highWaterMark_)
    {
        return;
    }

    highWaterMarked_ = true;
    if (highWaterCallback_)
    {
        highWaterCallback_(this, bytes);
    }
}

void Connection::setIdleTimeout(std::chrono::milliseconds timeout)
{
    idleTimeout_ = timeout;
    refreshIdleTimer();
}

void Connection::refreshIdleTimer()
{
    cancelIdleTimer();

    if (idleTimeout_.count() <= 0 || state == State::Disconnected)
    {
        return;
    }

    std::weak_ptr<Connection> weak = weak_from_this();
    idleTimerId_ = loop->runAfter(idleTimeout_, [weak]() {
        if (auto self = weak.lock())
        {
            self->handleIdleTimeout();
        }
    });
}

void Connection::cancelIdleTimer()
{
    if (idleTimerId_ != 0)
    {
        loop->cancelTimer(idleTimerId_);
        idleTimerId_ = 0;
    }
}

void Connection::handleIdleTimeout()
{
    idleTimerId_ = 0;
    if (state == State::Disconnected)
    {
        return;
    }
    forceCloseInLoop();
}