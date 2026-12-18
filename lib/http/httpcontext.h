#pragma once

#include "core/buffer.h"
#include "http/httprequest.h"

class HttpContext {
public:
    enum class HttpRequestParseState {
        ExpectRequestLine,
        ExpectHeaders,
        ExpectBody,
        GotAll,
    };

    enum class ParseResult {
        Ok,
        BadRequest,
        RequestLineTooLong,
        HeadersTooLarge,
        BodyTooLarge,
        UnsupportedTransferEncoding,
    };

    static constexpr size_t kMaxRequestLineSize = 8 * 1024;
    static constexpr size_t kMaxHeaderSize = 64 * 1024;

private:
    // 必须显式初始化，否则栈上默认构造时是未定义行为
    // （HttpServer 里 make_shared 只是碰巧 value-initialize 为 0，不能依赖）
    HttpRequestParseState state_ = HttpRequestParseState::ExpectRequestLine;
    bool draining_ = false; // 连接级停止标记，reset() 不清理
    size_t headerBytes_ = 0; // 当前请求已解析的头部字节数
    HttpRequest request_;

public:
    ParseResult parseRequest(Buffer* buf); // 解析 Request

    bool getAll() const { return state_ == HttpRequestParseState::GotAll; }

    // 是否处于两个请求之间的空闲边界（没有半截请求）
    bool atRequestBoundary() const { return state_ == HttpRequestParseState::ExpectRequestLine; }

    // 服务器正在停止：当前响应写完后关闭连接
    void setDraining(bool draining) { draining_ = draining; }
    bool draining() const { return draining_; }

    const HttpRequest& request() const { return request_; }
    HttpRequest& request() { return request_; }

    void reset();

private:
    bool processRequestLine(const char* begin, const char* end);
    void processHeaders(const char* begin, const char* end);
    void processBody(const char* begin, const char* end);

    // 头部解析完、决定 body 之前检查；目前只接受 identity（等价于没有传输编码）
    bool hasUnsupportedTransferEncoding() const;
};
