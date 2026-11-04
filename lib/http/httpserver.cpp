#include "httpserver.h"
#include <iostream>
#include <exception>

HttpServer::HttpServer(size_t threadNum) : server_(threadNum) {
    server_.setConnectionCallback([this](Connection* conn) { onConnection(conn); });
    server_.setMessageCallback([this](Connection* conn, Buffer* buf) { onMessage(conn, buf); });
    server_.setCloseCallback([this](Connection* conn) { onClose(conn); });
}

HttpServer::~HttpServer() {
    // 清理连接上下文
    std::lock_guard<std::mutex> lock(contextMutex_);
    connectionContexts_.clear();
}

bool HttpServer::start(const std::string& ip, int port) {
    return server_.start(ip, port);
}

void HttpServer::run() {
    server_.run();
}

void HttpServer::stop() {
    server_.stop();
}

void HttpServer::onConnection(Connection* conn) {
    // 连接建立时创建一个新的 HttpContext；断开时在 onClose 里清理
    if (conn->connected()) {
        std::lock_guard<std::mutex> lock(contextMutex_);
        connectionContexts_[conn] = std::make_shared<HttpContext>();
    }
}

void HttpServer::onMessage(Connection* conn, Buffer* buf) {
    // 只在锁内取 shared_ptr，解析/业务处理放到锁外，避免长时间持锁
    std::shared_ptr<HttpContext> context;
    {
        std::lock_guard<std::mutex> lock(contextMutex_);
        auto it = connectionContexts_.find(conn);
        if (it == connectionContexts_.end()) {
            return;
        }
        context = it->second;
    }

    handleRequest(conn, context, buf);
}

void HttpServer::onClose(Connection* conn) {
    std::lock_guard<std::mutex> lock(contextMutex_);
    connectionContexts_.erase(conn); // 必须清理，否则内存泄漏
}

void HttpServer::handleRequest(Connection* conn, const std::shared_ptr<HttpContext>& context, Buffer* buffer) {
    // 一次 read 可能包含多个请求（pipelining），循环处理到缓冲区里没有完整请求为止
    while (true) {
        if (!context->parseRequest(buffer)) {
            // 解析失败，发送 400 并关闭连接
            HttpResponse response(true);
            response.setStatusCode(HttpResponse::HttpStatusCode::BadRequest);
            response.setStatusMessage("Bad Request");
            response.setContentType("text/plain; charset=utf-8");
            response.setBody("400 Bad Request\n");

            Buffer output;
            response.appendToBuffer(&output);
            conn->send(output.retrieveAsString(output.readableBytes()));
            conn->shutdown();
            return;
        }

        if (!context->getAll()) {
            return; // 请求还不完整，等下一次数据到来
        }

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

        // 是否关闭连接统一以 response 为准，而不是再看一次 request.isKeepAlive()
        const bool close = response.closeConnection();

        Buffer output;
        response.appendToBuffer(&output);
        conn->send(output.retrieveAsString(output.readableBytes()));

        context->reset(); // 重置上下文，准备解析下一个请求

        if (close) {
            conn->shutdown();
            return;
        }
        // 不关闭则继续循环，处理缓冲区里可能残留的下一个请求
    }
}
