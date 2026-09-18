#include "httpcontext.h"

#include <algorithm>

bool HttpContext::parseRequest(Buffer* buf) {
    bool ok = true;
    bool hasMore = true;

    // 状态驱动，而不是 buf 里有 CRLF 就整体解析
    // body 阶段跟 CRLF 完全无关，必须能在没有 CRLF 的情况下把请求解析完
    // 每次循环只前进一步，收到半包时通过 !crlf / 数据不够来退出等待
    while (hasMore) {
        switch (state_) {
            case HttpRequestParseState::ExpectRequestLine: {
                const char* crlf = buf->findCRLF();
                if (!crlf) {
                    hasMore = false; // 请求行还没收全，等下次数据
                    break;
                }
                ok = processRequestLine(buf->peek(), crlf);
                if (ok) {
                    buf->retrieveUntil(crlf + 2); // 消费掉请求行 + CRLF
                    state_ = HttpRequestParseState::ExpectHeaders;
                } else {
                    hasMore = false;
                }
                break;
            }

            case HttpRequestParseState::ExpectHeaders: {
                const char* crlf = buf->findCRLF();
                if (!crlf) {
                    hasMore = false; // 头部行没收全
                    break;
                }
                if (crlf == buf->peek()) {
                    // 空行 = 头部结束
                    buf->retrieveUntil(crlf + 2);
                    const size_t len = request_.contentLength();
                    if (len > HttpRequest::kMaxBodySize) {
                        ok = false; // 超大 / 非法 Content-Length，判为非法请求
                    } else if (len > 0) {
                        state_ = HttpRequestParseState::ExpectBody;
                    } else {
                        state_ = HttpRequestParseState::GotAll;
                    }
                    hasMore = false;
                } else {
                    processHeaders(buf->peek(), crlf);
                    buf->retrieveUntil(crlf + 2);
                }
                break;
            }

            case HttpRequestParseState::ExpectBody: {
                const size_t len = request_.contentLength();
                if (buf->readableBytes() >= len) {
                    processBody(buf->peek(), buf->peek() + len);
                    buf->retrieve(len);
                    state_ = HttpRequestParseState::GotAll;
                }
                // 数据不够就等下次，不能因为这一批没有 CRLF 就跳过 body
                hasMore = false;
                break;
            }

            case HttpRequestParseState::GotAll:
                hasMore = false;
                break;
        }
    }
    return ok;
}

void HttpContext::reset() {
    state_ = HttpRequestParseState::ExpectRequestLine;
    request_.reset();
}

bool HttpContext::processRequestLine(const char* begin, const char* end) {
    const char* space1 = std::find(begin, end, ' ');
    if (space1 == end) return false;
    const char* space2 = std::find(space1 + 1, end, ' ');
    if (space2 == end) return false;

    std::string methodStr(begin, space1);
    if (methodStr == "GET") {
        request_.setMethod(HttpRequest::Method::GET);
    } else if (methodStr == "POST") {
        request_.setMethod(HttpRequest::Method::POST);
    } else if (methodStr == "PUT") {
        request_.setMethod(HttpRequest::Method::PUT);
    } else if (methodStr == "DELETE") {
        request_.setMethod(HttpRequest::Method::DELETE);
    } else if (methodStr == "HEAD") {
        request_.setMethod(HttpRequest::Method::HEAD);
    } else {
        request_.setMethod(HttpRequest::Method::Invalid);
        return false;
    }

    std::string pathAndQuery(space1 + 1, space2);
    size_t queryPos = pathAndQuery.find('?');
    if (queryPos != std::string::npos) {
        request_.setPath(pathAndQuery.substr(0, queryPos));
        request_.setQuery(pathAndQuery.substr(queryPos + 1));
    } else {
        request_.setPath(pathAndQuery);
        request_.setQuery("");
    }

    std::string versionStr(space2 + 1, end);
    if (versionStr == "HTTP/1.0") {
        request_.setVersion(HttpRequest::Version::HTTP_1_0);
    } else if (versionStr == "HTTP/1.1") {
        request_.setVersion(HttpRequest::Version::HTTP_1_1);
    } else {
        request_.setVersion(HttpRequest::Version::Unknown);
        return false;
    }

    return true;
}

void HttpContext::processHeaders(const char* begin, const char* end) {
    const char* colon = std::find(begin, end, ':');
    if (colon != end) {
        request_.addHeader(begin, colon, end);
    }
}

void HttpContext::processBody(const char* begin, const char* end) {
    request_.setBody(std::string(begin, end));
}
