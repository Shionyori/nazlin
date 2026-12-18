#include "http/httprequest.h"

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

bool isSpace(char c) {
    return c == ' ' || c == '\t';
}

} // namespace

void HttpRequest::addHeader(const char* start, const char* colon, const char* end) {
    // field 是 [start, colon)，去掉尾部空白后统一转小写
    const char* fieldEnd = colon;
    while (fieldEnd > start && isSpace(fieldEnd[-1])) {
        --fieldEnd;
    }
    std::string field = toLower(std::string(start, fieldEnd));

    // value 是 colon 之后到行尾，跳过前导空白，再去掉尾部空白
    const char* valueBegin = colon + 1;
    while (valueBegin < end && isSpace(*valueBegin)) {
        ++valueBegin;
    }
    const char* valueEnd = end;
    while (valueEnd > valueBegin && isSpace(valueEnd[-1])) {
        --valueEnd;
    }
    std::string value(valueBegin, valueEnd);

    if (!field.empty()) {
        headers_.emplace(field, value);
    }
}

std::string HttpRequest::header(const std::string& field) const {
    auto it = headers_.find(toLower(field));
    return it == headers_.end() ? std::string() : it->second;
}

std::vector<std::string> HttpRequest::headerValues(const std::string& field) const {
    std::vector<std::string> values;

    auto range = headers_.equal_range(toLower(field));
    for (auto it = range.first; it != range.second; ++it) {
        values.push_back(it->second);
    }
    return values;
}

size_t HttpRequest::contentLength() const {
    // 手动解析，绝不抛异常，非法值一律视为 0（没有 body）
    auto it = headers_.find("content-length");
    if (it == headers_.end()) {
        return 0;
    }
    const std::string& value = it->second;
    if (value.empty()) {
        return 0;
    }

    size_t n = 0;
    for (char c : value) {
        if (c < '0' || c > '9') {
            return 0;
        }
        n = n * 10 + static_cast<size_t>(c - '0');
        if (n > kMaxBodySize) {
            // 返回一个必定大于上限的值，交给 parseRequest 判为非法请求
            return kMaxBodySize + 1;
        }
    }
    return n;
}

bool HttpRequest::isKeepAlive() const {
    // 多个 Connection 头时，任意一个含 close 就不能保持连接
    bool sawKeepAlive = false;

    auto range = headers_.equal_range("connection");
    for (auto it = range.first; it != range.second; ++it) {
        const std::string value = toLower(it->second);
        if (value.find("close") != std::string::npos) {
            return false;
        }
        if (value.find("keep-alive") != std::string::npos) {
            sawKeepAlive = true;
        }
    }

    if (sawKeepAlive) {
        return true;
    }
    // HTTP/1.1 默认长连接，HTTP/1.0 默认短连接
    return version_ == Version::HTTP_1_1;
}

void HttpRequest::swap(HttpRequest& other) {
    std::swap(method_, other.method_);
    std::swap(version_, other.version_);
    std::swap(path_, other.path_);
    std::swap(query_, other.query_);
    std::swap(headers_, other.headers_);
    std::swap(body_, other.body_);
}

void HttpRequest::reset() {
    method_ = Method::Invalid;
    version_ = Version::Unknown;
    path_.clear();
    query_.clear();
    headers_.clear();
    body_.clear();
}
