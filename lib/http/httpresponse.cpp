#include "httpresponse.h"

#include <cctype>

namespace {

// 统一转小写（HTTP 头字段名大小写不敏感）
std::string toLower(const std::string& s) {
    std::string result = s;
    for (char& c : result) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return result;
}

// Content-Length 由 appendToBuffer 按 body_ 自动计算，忽略用户手动设置的，避免重复
bool isContentLength(const std::string& field) {
    return toLower(field) == "content-length";
}

} // namespace

std::string HttpResponse::reasonPhrase() const {
    if (!statusMessage_.empty()) {
        return statusMessage_;
    }
    switch (statusCode_) {
        case HttpStatusCode::OK:                return "OK";
        case HttpStatusCode::MovedPermanently:  return "Moved Permanently";
        case HttpStatusCode::BadRequest:        return "Bad Request";
        case HttpStatusCode::NotFound:          return "Not Found";
        case HttpStatusCode::RequestTimeout:    return "Request Timeout";
        case HttpStatusCode::PayloadTooLarge:   return "Payload Too Large";
        case HttpStatusCode::RequestUriTooLong: return "URI Too Long";
        case HttpStatusCode::RequestHeaderFieldsTooLarge:
                                                return "Request Header Fields Too Large";
        case HttpStatusCode::InternalServerError: return "Internal Server Error";
        default:                                return "Unknown";
    }
}

void HttpResponse::appendToBuffer(Buffer* output, bool includeBody) const {
    // 状态行
    output->append("HTTP/1.1 " + std::to_string(static_cast<int>(statusCode_)) +
                   " " + reasonPhrase() + "\r\n");

    // 用户自定义头
    for (const auto& header : headers_) {
        if (isContentLength(header.first)) {
            continue;
        }
        output->append(header.first + ": " + header.second + "\r\n");
    }

    if (!contentType_.empty()) {
        output->append("Content-Type: " + contentType_ + "\r\n");
    }

    // Content-Length 必须按字节数输出，keep-alive 下客户端靠它判断 body 何时结束
    output->append("Content-Length: " + std::to_string(body_.size()) + "\r\n");

    // Connection 头
    output->append(std::string("Connection: ") +
                   (closeConnection_ ? "close" : "keep-alive") + "\r\n");

    output->append("\r\n"); // 头部结束

    // 响应体（HEAD 请求只回头部，但 Content-Length 仍按 body_ 计算）
    if (includeBody) {
        output->append(body_);
    }
}
