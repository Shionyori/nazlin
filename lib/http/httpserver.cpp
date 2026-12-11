#include "httpserver.h"
#include <iostream>
#include <exception>
#include <utility>

namespace {

HttpResponse makeParseErrorResponse(HttpContext::ParseResult result)
{
    HttpResponse response(/* close = */ true);

    switch (result)
    {
        case HttpContext::ParseResult::RequestLineTooLong:
            response.setStatusCode(HttpResponse::HttpStatusCode::RequestUriTooLong);
            response.setBody("414 URI Too Long\n");
            break;

        case HttpContext::ParseResult::HeadersTooLarge:
            response.setStatusCode(HttpResponse::HttpStatusCode::RequestHeaderFieldsTooLarge);
            response.setBody("431 Request Header Fields Too Large\n");
            break;

        case HttpContext::ParseResult::BodyTooLarge:
            response.setStatusCode(HttpResponse::HttpStatusCode::PayloadTooLarge);
            response.setBody("413 Payload Too Large\n");
            break;

        case HttpContext::ParseResult::UnsupportedTransferEncoding:
            response.setStatusCode(HttpResponse::HttpStatusCode::NotImplemented);
            response.setBody("501 Not Implemented\n");
            break;

        case HttpContext::ParseResult::BadRequest:
        case HttpContext::ParseResult::Ok:
        default:
            response.setStatusCode(HttpResponse::HttpStatusCode::BadRequest);
            response.setBody("400 Bad Request\n");
            break;
    }

    response.setContentType("text/plain; charset=utf-8");
    return response;
}

} // namespace

HttpServer::HttpServer(size_t threadNum) : server_(threadNum) {
    server_.setConnectionCallback([this](Connection* conn) { onConnection(conn); });
    server_.setMessageCallback([this](Connection* conn, Buffer* buf) { onMessage(conn, buf); });
    server_.setCloseCallback([this](Connection* conn) { onClose(conn); });
}

HttpServer::~HttpServer() {
    // 清理连接状态
    std::lock_guard<std::mutex> lock(contextMutex_);
    connectionStates_.clear();
}

bool HttpServer::start(const std::string& ip, int port) {
    return server_.start(ip, port);
}

void HttpServer::run() {
    server_.run();
}

void HttpServer::stop() {
    stopping_ = true;

    // 阻塞：等待空闲连接关闭、在途响应写完、半截请求超时强杀
    server_.stop();

    // 兜底清理：被 forceClose 且没走 onClose 的连接不会自己删除状态
    std::lock_guard<std::mutex> lock(contextMutex_);
    connectionStates_.clear();
}

void HttpServer::onConnection(Connection* conn)
{
    if (!conn->connected())
    {
        return;
    }

    conn->setIdleTimeout(keepAliveTimeout_); // 设置 keep-alive 超时

    // drain 回调会在连接自己的 ioLoop 上执行
    conn->setDrainCallback([this](Connection* c) { onDrain(c); });

    // 为新连接创建状态与 HttpContext，并存储在 connectionStates_ 中
    auto state = std::make_shared<HttpConnectionState>();
    state->context = std::make_shared<HttpContext>();

    std::lock_guard<std::mutex> lock(contextMutex_);
    connectionStates_[conn] = std::move(state);
}

void HttpServer::onMessage(Connection* conn, Buffer* buf) {
    // 只在锁内取 shared_ptr，解析/业务处理放到锁外，避免长时间持锁
    std::shared_ptr<HttpConnectionState> state;
    {
        std::lock_guard<std::mutex> lock(contextMutex_);
        auto it = connectionStates_.find(conn);
        if (it != connectionStates_.end()) {
            state = it->second;
        }
    }

    // 没有 state 说明这个连接已经不在 HTTP 管理下（onClose 跑在 lock 外）
    // 不能直接 return：缓冲区里的数据不会被消费，LT 模式下 epoll 会反复回调
    if (!state) {
        std::cerr << "HttpServer: no state for connection fd " << conn->fd()
                  << ", closing" << std::endl;
        conn->forceClose();
        return;
    }

    handleRequest(conn, state, buf);
}

void HttpServer::onClose(Connection* conn) {
    std::shared_ptr<HttpConnectionState> state;
    {
        std::lock_guard<std::mutex> lock(contextMutex_);
        auto it = connectionStates_.find(conn);
        if (it == connectionStates_.end()) {
            return;
        }
        state = it->second;
        connectionStates_.erase(it); // 必须清理，否则内存泄漏
    }

    // onClose 在连接所属的 ioLoop 上执行，可以安全取消定时器
    cancelRequestDeadline(conn, state);
}

void HttpServer::onDrain(Connection* conn) {
    // 该回调由 Connection::drain() 投递到连接自己的 ioLoop 上执行，
    // 因此可以安全读取 inputBuffer 和 context 的解析状态
    std::shared_ptr<HttpConnectionState> state;
    {
        std::lock_guard<std::mutex> lock(contextMutex_);
        auto it = connectionStates_.find(conn);
        if (it == connectionStates_.end()) {
            conn->shutdown();
            return;
        }
        state = it->second;
    }

    const std::shared_ptr<HttpContext>& context = state->context;
    context->setDraining(true);

    // 空闲连接（没有半截请求，也没有待处理数据），立即半关闭
    if (context->atRequestBoundary() && conn->inputBufferPtr()->readableBytes() == 0) {
        conn->shutdown();
    }

    // 否则什么也不做
    // 等待正在处理的请求处理完，handleRequest() 会因为 draining 标记而在响应完成后关闭连接
    // 等待半截请求，如果一直不完整，TcpServer::forceClose() 会在超时后强制关闭连接
}

void HttpServer::armRequestDeadline(Connection* conn,
                                    const std::shared_ptr<HttpConnectionState>& state)
{
    if (!conn->connected() || requestTimeout_.count() <= 0 ||
        state->requestDeadlineId != 0)
    {
        return;
    }

    std::weak_ptr<HttpConnectionState> weakState = state;
    state->requestDeadlineId = conn->getLoop()->runAfter(
        requestTimeout_,
        [this, conn, weakState]() {
            if (auto locked = weakState.lock())
            {
                handleRequestDeadline(conn, locked);
            }
        });
}

void HttpServer::cancelRequestDeadline(Connection* conn,
                                       const std::shared_ptr<HttpConnectionState>& state)
{
    if (state->requestDeadlineId == 0)
    {
        return;
    }

    conn->getLoop()->cancelTimer(state->requestDeadlineId);
    state->requestDeadlineId = 0;
}

void HttpServer::handleRequestDeadline(Connection* conn,
                                       const std::shared_ptr<HttpConnectionState>& state)
{
    state->requestDeadlineId = 0;

    // 确认表里这一项仍是当前连接的状态，防止连接地址被复用后误伤新连接
    {
        std::lock_guard<std::mutex> lock(contextMutex_);
        auto it = connectionStates_.find(conn);
        if (it == connectionStates_.end() || it->second != state)
        {
            return;
        }
    }

    if (!conn->connected())
    {
        conn->forceClose();
        return;
    }

    HttpResponse response(/* close = */ true);
    response.setStatusCode(HttpResponse::HttpStatusCode::RequestTimeout);
    response.setContentType("text/plain; charset=utf-8");
    response.setBody("408 Request Timeout\n");

    const bool head =
        state->context->request().method() == HttpRequest::Method::HEAD;

    Buffer output;
    response.appendToBuffer(&output, !head);
    conn->send(output.retrieveAsString(output.readableBytes()));
    conn->shutdown();
}

void HttpServer::handleRequest(Connection* conn,
                               const std::shared_ptr<HttpConnectionState>& state,
                               Buffer* buffer) {
    const std::shared_ptr<HttpContext>& context = state->context;

    // 一次 read 可能包含多个请求（pipelining），循环处理到缓冲区里没有完整请求为止
    while (true) {
        const HttpContext::ParseResult parseResult = context->parseRequest(buffer);
        if (parseResult != HttpContext::ParseResult::Ok)
        {
            cancelRequestDeadline(conn, state);

            // 解析失败：按具体原因返回 400/413/414/431，并关闭连接
            HttpResponse response = makeParseErrorResponse(parseResult);

            const bool head =
                context->request().method() == HttpRequest::Method::HEAD;

            Buffer output;
            response.appendToBuffer(&output, !head);
            conn->send(output.retrieveAsString(output.readableBytes()));
            conn->shutdown();
            return;
        }

        if (!context->getAll()) {
            // 只有“确实存在半截请求”才启动截止时间：
            // 空缓冲区 + ExpectRequestLine 表示下一个请求还没开始
            // 这种情况交给 keep-alive 空闲超时，不能按请求截止时间处理
            const bool partial = !context->atRequestBoundary() ||
                                 buffer->readableBytes() > 0;
            if (partial) {
                armRequestDeadline(conn, state);
            }
            return; // 请求还不完整，等下一次数据到来
        }

        // 请求完整：进入 handler 前先取消截止时间
        cancelRequestDeadline(conn, state);

        const HttpRequest& request = context->request();
        // 默认是否关闭由请求的 keep-alive 语义决定；handler 可通过 setCloseConnection 覆盖
        HttpResponse response(!request.isKeepAlive());

        auto routeIt = routeCallbacks_.find(request.path());

        try {
            if (routeIt != routeCallbacks_.end()) {
                // 找到路由回调，调用它处理请求
                routeIt->second(request, response);
            } else if (httpCallback_) {
                // 没有路由回调，调用全局回调处理请求
                httpCallback_(request, response);
            } else {
                // 没有任何回调，返回 404
                response.setStatusCode(HttpResponse::HttpStatusCode::NotFound);
                response.setStatusMessage("Not Found");
                response.setContentType("text/plain; charset=utf-8");
                response.setBody("404 Not Found\n");
                response.setCloseConnection(true); // 没有回调就关闭连接，避免客户端一直等待
            }
        } catch (const std::exception& e) {
            std::cerr << "Exception in request handler: " << e.what() << std::endl;

            response = HttpResponse(/* close = */ true);
            response.setStatusCode(HttpResponse::HttpStatusCode::InternalServerError);
            response.setContentType("text/plain; charset=utf-8");
            response.setBody("500 Internal Server Error\n");
        } catch (...) {
            std::cerr << "Unknown exception in request handler" << std::endl;

            response = HttpResponse(/* close = */ true);
            response.setStatusCode(HttpResponse::HttpStatusCode::InternalServerError);
            response.setContentType("text/plain; charset=utf-8");
            response.setBody("500 Internal Server Error\n");
        }

        // 停止期间：当前响应发完就关闭，不再复用连接
        if (stopping_ || context->draining()) {
            response.setCloseConnection(true);
        }

        // 是否关闭连接统一以 response 为准，而不是再看一次 request.isKeepAlive()
        const bool close = response.closeConnection();

        Buffer output;
        response.appendToBuffer(&output,
                                request.method() != HttpRequest::Method::HEAD);
        conn->send(output.retrieveAsString(output.readableBytes()));

        context->reset(); // 重置上下文，准备解析下一个请求

        if (close) {
            conn->shutdown();
            return;
        }
        // 不关闭则继续循环，处理缓冲区里可能残留的下一个请求
    }
}
