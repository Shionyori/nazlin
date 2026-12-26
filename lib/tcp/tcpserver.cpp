#include "tcp/tcpserver.h"
#include "base/logger.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <utility>
#include <vector>
#include "socket/util.h"

TcpServer::TcpServer(size_t numThreads)
        : mainloop(1024),
            numThreads(numThreads),
            serverChannel(nullptr),
            threadPool(std::make_unique<EventLoopThreadPool>(&mainloop, numThreads)) {}

TcpServer::~TcpServer()
{
    if (idleFd_ >= 0)
    {
        ::close(idleFd_);
        idleFd_ = -1;
    }
}

bool TcpServer::start(const std::string& ip, int port)
{
    if (!server.create(AF_INET, SOCK_STREAM, IPPROTO_TCP))
    {
        LOG_ERROR("tcp") << "Server create failed";
        return false;
    }

    set_non_blocking(server.getFd()); // 设置服务器套接字为非阻塞模式

    if (!server.bind(ip, port))
    {
        LOG_ERROR("tcp") << "Server bind failed";
        server.close(); // 释放监听 fd，允许同一个对象重新 start()
        return false;
    }
    if (!server.listen(128))
    {
        LOG_ERROR("tcp") << "Server listen failed";
        server.close();
        return false;
    }

    idleFd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC); // 打开一个空闲文件描述符，用于处理 EMFILE 错误
    if (idleFd_ < 0)
    {
        LOG_WARN("tcp") << "open idle fd failed: " << std::strerror(errno);
        // 继续运行，只是 EMFILE 时可能无法接受新连接
    }

    serverChannel = std::make_unique<Channel>(server.getFd(), &server);
    serverChannel->setEvents(EPOLLIN); // 监听可读事件（即有新连接到来）
    serverChannel->setReadCallback([this]() { this->handleAccept(); }); // 绑定回调

    // 启动 subLoop 线程池，后续新连接会按轮询分配到各个 subLoop
    if (!threadPool->start())
    {
        LOG_ERROR("tcp") << "Server start thread pool failed";
        if (idleFd_ >= 0)
        {
            ::close(idleFd_);
            idleFd_ = -1;
        }
        serverChannel.reset();
        server.close();
        return false;
    }

    // epoll 添加服务器套接字
    if (!mainloop.addChannel(serverChannel.get()))
    {
        LOG_ERROR("tcp") << "Server add listen channel failed";
        threadPool->stop();
        if (idleFd_ >= 0)
        {
            ::close(idleFd_);
            idleFd_ = -1;
        }
        serverChannel.reset();
        server.close();
        return false;
    }

    LOG_INFO("tcp") << "Server listening on " << ip << ":" << port;
    return true;
}

void TcpServer::run()
{
    mainloop.loop();
}

void TcpServer::stop()
{
    // 串行化并发 stop()：第二个调用者会在这里等待，随后看到 stopped_ 直接返回
    std::lock_guard<std::mutex> stopLock(stopMutex_);

    {
        std::lock_guard<std::mutex> lock(connectionsMutex);
        if (stopped_)
        {
            return;
        }
    }

    stopping_ = true;

    // 1. 在 mainloop 线程关闭监听 socket，并向每个连接下发 drain
    mainloop.runInLoop([this]() { beginStopInLoop(); });

    std::vector<std::shared_ptr<Connection>> remaining;

    {
        std::unique_lock<std::mutex> lock(connectionsMutex);

        // 先等监听关闭 + drain 已下发，再开始计算超时
        stopCv_.wait(lock, [this]() { return drainStarted_; });

        // 2. 等连接自然排空
        const bool drained = stopCv_.wait_for(
            lock, stopTimeout_, [this]() { return connections.empty(); });

        if (!drained)
        {
            // 3. 超时：持锁只做快照，真正的 forceClose 放到锁外
            remaining.reserve(connections.size());
            for (const auto& entry : connections)
            {
                remaining.push_back(entry.second);
            }
        }
    }

    for (auto& conn : remaining)
    {
        conn->forceClose();
    }

    if (!remaining.empty())
    {
        // 给 forceClose 的排队任务一点执行时间；最终还有下面的 clear 兜底
        std::unique_lock<std::mutex> lock(connectionsMutex);
        stopCv_.wait_for(lock, std::chrono::milliseconds(200),
                         [this]() { return connections.empty(); });
    }

    // 4. quit + join 所有 ioLoop
    threadPool->stop();

    // 5. 监听已关闭，不再需要空闲 fd
    if (idleFd_ >= 0)
    {
        ::close(idleFd_);
        idleFd_ = -1;
    }

    // 6. 兜底清空；此时 ioLoop 已停，销毁 Connection 是安全的
    {
        std::lock_guard<std::mutex> lock(connectionsMutex);
        connections.clear();
        stopped_ = true;
    }
    stopCv_.notify_all();

    // 7. 让 run() 返回
    mainloop.quit();
}

void TcpServer::beginStopInLoop()
{
    if (serverChannel)
    {
        mainloop.removeChannel(serverChannel.get());
        serverChannel.reset();
    }
    server.close();

    std::vector<std::shared_ptr<Connection>> snapshot;
    {
        std::lock_guard<std::mutex> lock(connectionsMutex);
        for (const auto& entry : connections)
        {
            snapshot.push_back(entry.second);
        }
    }

    for (const auto& conn : snapshot)
    {
        conn->drain();
    }

    {
        std::lock_guard<std::mutex> lock(connectionsMutex);
        drainStarted_ = true;
    }
    stopCv_.notify_all();
}

void TcpServer::handleAccept()
{
    while (true)
    {
        nl::Socket client = server.accept();

        // 处理 accept 失败的情况
        if (!client.isValid())
        {
            // 1. 没有更多连接可接受
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                break;
            }
            // 2. 连接在 accept 前被中止（如客户端关闭了连接）
            if (errno == ECONNABORTED)
            {
                continue;
            }
            // 3. 文件描述符耗尽
            if (errno == EMFILE || errno == ENFILE)
            {
                if (idleFd_ < 0)
                {
                    LOG_WARN("tcp") << "accept failed: fd exhausted, no idle fd";
                    break;
                }

                // 腾出一个 fd
                ::close(idleFd_);
                idleFd_ = -1;

                // 接受并立刻关闭一个连接，给 epoll 一个推进的机会
                {
                    nl::Socket dropped = server.accept();
                    if (dropped.isValid())
                    {
                        dropped.close();
                    }
                }

                // 重新占住 idle fd
                idleFd_ = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
                if (idleFd_ < 0)
                {
                    LOG_ERROR("tcp") << "reopen idle fd failed: "
                                      << std::strerror(errno);
                    break;
                }
                continue;
            }
            // 4. 其他错误
            LOG_ERROR("tcp") << "accept failed: " << std::strerror(errno);
            break;
        }

        set_non_blocking(client.getFd()); // 设置客户端套接字为非阻塞模式

        // TCP 原本默认启用 Nagle 算法，禁用后延迟显著降低
        int nodelay = 1;
        if (::setsockopt(client.getFd(), IPPROTO_TCP, TCP_NODELAY,
                         &nodelay, sizeof(nodelay)) < 0)
        {
            LOG_WARN("tcp") << "setsockopt(TCP_NODELAY) failed: "
                            << std::strerror(errno);
        }

        int clientFd = client.getFd();
        LOG_INFO("tcp") << "New client connected: " << clientFd;

        EventLoop* ioLoop = threadPool->getNextLoop();
        auto connection = std::make_shared<Connection>(ioLoop, std::move(client));

        // 设置回调
        connection->setConnectionCallback([this](Connection* conn) { onConnection(conn); });
        connection->setMessageCallback([this](Connection* conn, Buffer* buffer) { onMessage(conn, buffer); });
        connection->setCloseCallback([this](Connection* conn) { onClose(conn); });

        // 先存储，再建立连接，避免回调期间查不到该连接
        {
            // 保护 connections 表，防止多线程访问冲突
            std::lock_guard<std::mutex> lock(connectionsMutex);
            connections[connection.get()] = connection;
        }

        // 在所属 ioLoop 线程中建立连接（注册事件，调用用户回调）
        std::weak_ptr<Connection> weakConn = connection;
        ioLoop->runInLoop([weakConn]() {
            if (auto conn = weakConn.lock())
            {
                conn->connectEstablished();
            }
        });

    }
}

void TcpServer::onConnection(Connection* conn)
{
    if (connectionCallback)
    {
        connectionCallback(conn);
    }
}

void TcpServer::onMessage(Connection* conn, Buffer* buffer)
{
    if (messageCallback)
    {
        messageCallback(conn, buffer);
    }
}

void TcpServer::onClose(Connection* conn)
{
    EventLoop* ioLoop = conn->getLoop(); // 获取连接所属的 ioLoop

    if (closeCallback)
    {
        closeCallback(conn);
    }

    // 连接的关闭操作应该在它所属的 ioLoop 中进行，而非 mainloop，避免跨线程操作
    ioLoop->queueInLoop([this, conn]() {
        std::lock_guard<std::mutex> lock(connectionsMutex);
        connections.erase(conn);

        // 如果正在等待连接排空，且 connections 为空，则通知 stop() 继续执行
        if (stopping_ && connections.empty())
        {
            stopCv_.notify_all();
        }
    });
}