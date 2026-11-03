#include "tcpserver.h"
#include <iostream>
#include <cerrno>
#include <utility>
#include "util.h"

TcpServer::TcpServer(size_t numThreads)
        : mainloop(1024),
            numThreads(numThreads),
            serverChannel(nullptr),
            threadPool(std::make_unique<EventLoopThreadPool>(&mainloop, numThreads)) {}

TcpServer::~TcpServer() = default; // Connection 的析构会自动清理资源，RAII 管理连接对象

bool TcpServer::start(const std::string& ip, int port)
{
    if (!server.create(AF_INET, SOCK_STREAM, IPPROTO_TCP))
    {
        std::cerr << "Server create failed\n";
        return false;
    }

    set_non_blocking(server.getFd()); // 设置服务器套接字为非阻塞模式

    if (!server.bind(ip, port))
    {
        std::cerr << "Server bind failed\n";
        return false;
    }
    if (!server.listen(128))
    {
        std::cerr << "Server listen failed\n";
        return false;
    }

    serverChannel = std::make_unique<Channel>(server.getFd(), &server);
    serverChannel->setEvents(EPOLLIN); // 监听可读事件（即有新连接到来）
    serverChannel->setReadCallback([this]() { this->handleAccept(); }); // 绑定回调

    // 启动 subLoop 线程池，后续新连接会按轮询分配到各个 subLoop
    threadPool->start();
    
    // epoll 添加服务器套接字
    mainloop.addChannel(serverChannel.get());

    std::cout << "Server listening on " << ip << ":" << port << std::endl;
    return true;
}

void TcpServer::run()
{
    mainloop.loop();
}

void TcpServer::stop()
{
    // 在 mainloop 线程中移除服务器套接字的 Channel，并关闭服务器套接字
    mainloop.runInLoop([this]() {
        mainloop.removeChannel(serverChannel.get());
        server.close();
    });

    // 停止线程池中的所有线程和事件循环
    threadPool->stop();
    {
        // 清理 connections 表
        std::lock_guard<std::mutex> lock(connectionsMutex);
        connections.clear();
    }

    // 停止 mainloop
    mainloop.quit();
}

void TcpServer::handleAccept()
{
    while (true)
    {
        Socket client = server.accept();
        if (!client.isValid())
        {
            break;
        }

        set_non_blocking(client.getFd()); // 设置客户端套接字为非阻塞模式

        int clientFd = client.getFd();
        std::cout << "New client connected: " << clientFd << std::endl;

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
            connections[clientFd] = connection;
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
    int fd = conn->fd();
    EventLoop* ioLoop = conn->getLoop(); // 获取连接所属的 ioLoop

    if (closeCallback)
    {
        closeCallback(conn);
    }

    // 连接的关闭操作应该在它所属的 ioLoop 中进行，而非 mainloop，避免跨线程操作
    ioLoop->queueInLoop([this, fd]() {
        std::lock_guard<std::mutex> lock(connectionsMutex);
        connections.erase(fd);
    });
}