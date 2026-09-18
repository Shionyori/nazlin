#pragma once

#include "buffer.h"
#include "httprequest.h"

class HttpContext {
public:
    enum class HttpRequestParseState {
        ExpectRequestLine,
        ExpectHeaders,
        ExpectBody,
        GotAll,
    };

private:
    // 必须显式初始化，否则栈上默认构造时是未定义行为
    // （HttpServer 里 make_shared 只是碰巧 value-initialize 为 0，不能依赖）
    HttpRequestParseState state_ = HttpRequestParseState::ExpectRequestLine;
    HttpRequest request_;

public:
    bool parseRequest(Buffer* buf); // 解析 Request

    bool getAll() const { return state_ == HttpRequestParseState::GotAll; }
    const HttpRequest& request() const { return request_; }
    HttpRequest& request() { return request_; }

    void reset();

private:
    bool processRequestLine(const char* begin, const char* end);
    void processHeaders(const char* begin, const char* end);
    void processBody(const char* begin, const char* end);
};
