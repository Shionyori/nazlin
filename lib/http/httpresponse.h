#pragma once

#include <map>
#include <string>

#include "core/buffer.h"

class HttpResponse {
public:
    enum class HttpStatusCode {
        Unknown,
        OK = 200,
        MovedPermanently = 301,
        BadRequest = 400,
        NotFound = 404,
        RequestTimeout = 408,
        PayloadTooLarge = 413,
        RequestUriTooLong = 414,
        RequestHeaderFieldsTooLarge = 431,
        InternalServerError = 500,
        NotImplemented = 501,
    };

private:
    bool closeConnection_;
    HttpStatusCode statusCode_;
    std::string statusMessage_;
    // multimap：保留同名头，例如多个 Set-Cookie
    std::multimap<std::string, std::string> headers_;
    std::string contentType_;
    std::string body_; // 响应体

public:
    explicit HttpResponse(bool close)
        : closeConnection_(close), statusCode_(HttpStatusCode::OK) {}

    void setStatusCode(HttpStatusCode code) { statusCode_ = code; }
    void setStatusMessage(const std::string& message) { statusMessage_ = message; }
    void setCloseConnection(bool on) { closeConnection_ = on; }
    void setContentType(const std::string& contentType) { contentType_ = contentType; }
    void setBody(const std::string& body) { body_ = body; }

    bool closeConnection() const { return closeConnection_; }
    std::string statusMessage() const { return statusMessage_; }
    HttpStatusCode statusCode() const { return statusCode_; }
    const std::string& body() const { return body_; }

    void addHeader(const std::string& field, const std::string& value) {
        headers_.emplace(field, value);
    }

    // 将 response 内容写入输出缓冲区
    // includeBody = false 用于 HEAD 请求：仍输出 Content-Length，但不写 body
    void appendToBuffer(Buffer* output, bool includeBody = true) const;

private:
    // 状态码 -> 默认原因短语（用户未显式设置 statusMessage 时使用）
    std::string reasonPhrase() const;
};
