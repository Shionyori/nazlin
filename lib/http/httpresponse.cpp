#include "http/httpresponse.h"

#include <cctype>
#include <cstdio>
#include <ctime>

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

bool isTokenChar(char ch) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (std::isalnum(c)) {
        return true;
    }
    switch (c) {
        case '!': case '#': case '$': case '%': case '&': case '\'':
        case '*': case '+': case '-': case '.': case '^': case '_':
        case '`': case '|': case '~':
            return true;
        default:
            return false;
    }
}

bool isValidHeaderField(const std::string& field) {
    if (field.empty()) {
        return false;
    }
    for (char c : field) {
        if (!isTokenChar(c)) {
            return false;
        }
    }
    return true;
}

bool isValidHeaderValue(const std::string& value) {
    for (char ch : value) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if ((c < 0x20 && c != '\t') || c == 0x7f) {
            return false;
        }
    }
    return true;
}

// RFC 1123 格式：Tue, 24 Nov 2026 12:34:56 GMT
// 用固定英文缩写而不是 strftime("%a/%b")，避免受 locale 影响
std::string formatHttpDate(std::time_t now)
{
    static const char* days[] = {"Sun", "Mon", "Tue", "Wed",
                                 "Thu", "Fri", "Sat"};
    static const char* months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

    std::tm tm{};
    if (::gmtime_r(&now, &tm) == nullptr)
    {
        return {};
    }

    char buf[64];
    std::snprintf(buf, sizeof(buf),
                  "%s, %02d %s %04d %02d:%02d:%02d GMT",
                  days[tm.tm_wday], tm.tm_mday, months[tm.tm_mon],
                  tm.tm_year + 1900, tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

} // namespace

void HttpResponse::setStatusMessage(const std::string& message) {
    if (isValidHeaderValue(message)) {
        statusMessage_ = message;
    }
}

void HttpResponse::setContentType(const std::string& contentType) {
    if (isValidHeaderValue(contentType)) {
        contentType_ = contentType;
    }
}

void HttpResponse::addHeader(const std::string& field, const std::string& value) {
    if (!isValidHeaderField(field) || !isValidHeaderValue(value)) {
        return;
    }
    headers_.emplace(field, value);
}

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
        case HttpStatusCode::NotImplemented:    return "Not Implemented";
        default:                                return "Unknown";
    }
}

void HttpResponse::appendToBuffer(Buffer* output, bool includeBody) const {
    // 状态行
    output->append("HTTP/1.1 " + std::to_string(static_cast<int>(statusCode_)) +
                   " " + reasonPhrase() + "\r\n");

    // Date：HTTP/1.1 响应应带 RFC 1123 时间；用户显式设置时不重复添加
    bool hasDate = false;
    for (const auto& header : headers_) {
        if (toLower(header.first) == "date") {
            hasDate = true;
            break;
        }
    }
    if (!hasDate) {
        const std::string date = formatHttpDate(std::time(nullptr));
        if (!date.empty()) {
            output->append("Date: " + date + "\r\n");
        }
    }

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
