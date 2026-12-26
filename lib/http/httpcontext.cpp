#include "http/httpcontext.h"

#include <algorithm>
#include <cctype>

namespace {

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

bool isValidHeaderValue(const char* begin, const char* end) {
    for (const char* p = begin; p < end; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if ((c < 0x20 && c != '\t') || c == 0x7f) {
            return false;
        }
    }
    return true;
}

} // namespace

HttpContext::ParseResult HttpContext::parseRequest(Buffer* buf) {
    bool keepParsing = true;

    // 状态机解析 HTTP 请求
    while (keepParsing) {
        switch (state_) {
            case HttpRequestParseState::ExpectRequestLine: {
                const char* crlf = buf->findCRLF();
                // buf 中是否存在完整的请求行（以 CRLF 结尾）
                if (!crlf) {
                    // 一直没有 CRLF，请求行持续累积
                    if (buf->readableBytes() > kMaxRequestLineSize) {
                        return ParseResult::RequestLineTooLong;
                    }
                    keepParsing = false;
                    break;
                }

                if (static_cast<size_t>(crlf - buf->peek()) > kMaxRequestLineSize) {
                    return ParseResult::RequestLineTooLong;
                }

                if (!processRequestLine(buf->peek(), crlf)) {
                    return ParseResult::BadRequest;
                }

                buf->retrieveUntil(crlf + 2); // 取出已解析的部分（+2 是为了跳过 CRLF）
                state_ = HttpRequestParseState::ExpectHeaders;
                break;
            }

            case HttpRequestParseState::ExpectHeaders: {
                const char* crlf = buf->findCRLF();
                // buf 中是否存在完整的头部行（以 CRLF 结尾）
                if (!crlf) {
                    // 一直没有 CRLF，头部持续累积
                    if (headerBytes_ + buf->readableBytes() > kMaxHeaderSize) {
                        return ParseResult::HeadersTooLarge;
                    }
                    keepParsing = false;
                    break;
                }

                const size_t lineSize = static_cast<size_t>(crlf - buf->peek()) + 2;
                if (headerBytes_ + lineSize > kMaxHeaderSize) {
                    return ParseResult::HeadersTooLarge;
                }
                headerBytes_ += lineSize;

                // 是否遇到空行（即下一个可读数据是 CRLF，说明头部已经结束）
                if (crlf == buf->peek()) {
                    buf->retrieveUntil(crlf + 2);

                    if (request_.version() == HttpRequest::Version::HTTP_1_1) {
                        const auto hosts = request_.headerValues("host");
                        if (hosts.size() != 1 || hosts[0].empty()) {
                            return ParseResult::BadRequest;
                        }
                    }

                    const auto teValues = request_.headerValues("transfer-encoding");
                    const auto clValues = request_.headerValues("content-length");
                    if (!teValues.empty() && !clValues.empty()) {
                        return ParseResult::BadRequest;
                    }

                    // 暂不支持 chunked 等传输编码：明确拒绝，避免把 chunk 数据当成下一个请求
                    if (hasUnsupportedTransferEncoding()) {
                        return ParseResult::UnsupportedTransferEncoding;
                    }

                    size_t len = 0;
                    switch (request_.parseContentLength(len)) {
                        case HttpRequest::ContentLengthResult::Invalid:
                            return ParseResult::BadRequest;
                        case HttpRequest::ContentLengthResult::TooLarge:
                            return ParseResult::BodyTooLarge;
                        case HttpRequest::ContentLengthResult::Absent:
                        case HttpRequest::ContentLengthResult::Valid:
                            break;
                    }

                    if (len > 0) {
                        state_ = HttpRequestParseState::ExpectBody;
                    } else {
                        state_ = HttpRequestParseState::GotAll;
                        keepParsing = false;
                    }
                } else {
                    if (!processHeaders(buf->peek(), crlf)) {
                        return ParseResult::BadRequest;
                    }
                    buf->retrieveUntil(crlf + 2);
                }
                break;
            }

            case HttpRequestParseState::ExpectBody: {
                const size_t len = request_.contentLength();
                // 检查是否有足够的数据来解析 body
                if (buf->readableBytes() >= len) {
                    processBody(buf->peek(), buf->peek() + len); // 解析 body
                    buf->retrieve(len);
                    state_ = HttpRequestParseState::GotAll;
                }
                keepParsing = false;
                break;
            }

            case HttpRequestParseState::GotAll:
                keepParsing = false;
                break;
        }
    }
    return ParseResult::Ok;
}

void HttpContext::reset() {
    state_ = HttpRequestParseState::ExpectRequestLine;
    headerBytes_ = 0;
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

bool HttpContext::processHeaders(const char* begin, const char* end) {
    if (begin == end || *begin == ' ' || *begin == '\t') {
        return false;
    }

    const char* colon = std::find(begin, end, ':');
    if (colon == end || colon == begin) {
        return false;
    }

    for (const char* p = begin; p < colon; ++p) {
        if (!isTokenChar(*p)) {
            return false;
        }
    }
    if (!isValidHeaderValue(colon + 1, end)) {
        return false;
    }

    request_.addHeader(begin, colon, end);
    return true;
}

void HttpContext::processBody(const char* begin, const char* end) {
    request_.setBody(std::string(begin, end));
}

bool HttpContext::hasUnsupportedTransferEncoding() const {
    for (const std::string& value : request_.headerValues("transfer-encoding")) {
        std::string lowered = value;
        std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                       [](unsigned char c) {
                           return static_cast<char>(std::tolower(c));
                       });
        if (lowered != "identity") {
            return true;
        }
    }
    return false;
}
