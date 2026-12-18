#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <atomic>

#include "core/eventloop.h"
#include "http/httpcontext.h"
#include "http/httprequest.h"
#include "http/httpresponse.h"
#include "tcp/tcpserver.h"

struct HttpConnectionState {
    std::shared_ptr<HttpContext> context;
    EventLoop::TimerId requestDeadlineId{0}; // 0 表示未启动
};

class HttpServer {
public:
    using HttpCallback = std::function<void(const HttpRequest&, HttpResponse&)>;

private:
    TcpServer server_;
    HttpCallback httpCallback_;
    std::map<std::string, HttpCallback> routeCallbacks_; // 路由回调映射，key 为路由路径

    // 连接状态映射（key 为连接指针，value 为对应的 HttpConnectionState）
    std::unordered_map<Connection*, std::shared_ptr<HttpConnectionState>> connectionStates_;
    // 不同连接跑在各自的 ioLoop 线程，会并发访问上面的 map，必须加锁
    std::mutex contextMutex_;

    std::atomic<bool> stopping_{false}; // 已进入停止流程，供响应收尾判断

    std::chrono::milliseconds keepAliveTimeout_{std::chrono::seconds(60)}; // 默认 60 秒
    std::chrono::milliseconds requestTimeout_{std::chrono::seconds(10)};   // 默认 10 秒

public:
    HttpServer(size_t threadNum = 0);
    ~HttpServer();

    void setHttpCallback(const HttpCallback& cb) {
        httpCallback_ = cb;
    }

    // 约定在 start() 之前注册路由，避免运行时并发修改
    void addRouteCallback(const std::string& route, const HttpCallback& cb) {
        routeCallbacks_[route] = cb;
    }

    bool start(const std::string& ip, int port);
    void run();
    void stop();

    // 设置等待连接自然排空的最长时间，超时后 forceClose，必须在 stop() 之前调用
    void setStopTimeout(std::chrono::milliseconds timeout) { server_.setStopTimeout(timeout); }
    // 设置 keep-alive 超时时间，必须在 start() 之前调用
    void setKeepAliveTimeout(std::chrono::milliseconds timeout) { keepAliveTimeout_ = timeout; }
    // 设置请求超时时间，必须在 start() 之前调用
    void setRequestTimeout(std::chrono::milliseconds timeout) { requestTimeout_ = timeout; }
    
private:
    void onConnection(Connection* conn);
    void onMessage(Connection* conn, Buffer* buf);
    void onClose(Connection* conn);
    void onDrain(Connection* conn);

    // 请求截止时间的启动、取消与到期处理；都必须在连接所属的 ioLoop 线程调用
    void armRequestDeadline(Connection* conn,
                            const std::shared_ptr<HttpConnectionState>& state);
    void cancelRequestDeadline(Connection* conn,
                               const std::shared_ptr<HttpConnectionState>& state);
    void handleRequestDeadline(Connection* conn,
                               const std::shared_ptr<HttpConnectionState>& state);

    // 处理一个连接上缓冲区里所有已完整的请求（支持 pipelining）
    void handleRequest(Connection* conn,
                       const std::shared_ptr<HttpConnectionState>& state,
                       Buffer* buffer);
};
