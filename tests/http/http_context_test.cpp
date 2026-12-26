#include "http/httpcontext.h"
#include "http/httprequest.h"
#include "test_common.h"

#include <string>

namespace {

void testCompleteRequest()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("GET /hello?x=1 HTTP/1.1\r\nHost: example.com\r\n\r\n");

    CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::Ok);
    CHECK(context.getAll());
    CHECK(context.request().method() == HttpRequest::Method::GET);
    CHECK(context.request().path() == "/hello");
    CHECK(context.request().query() == "x=1");
    CHECK(context.request().version() == HttpRequest::Version::HTTP_1_1);
    CHECK(context.request().header("host") == "example.com");
    CHECK(context.request().isKeepAlive());
    CHECK(buffer.readableBytes() == 0);
}

void testRequestLineSplit()
{
    HttpContext context;
    Buffer buffer;

    buffer.append("GET /split HTTP/1.1\r\nHo");
    CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::Ok);
    CHECK(!context.getAll());

    buffer.append("st: example.com\r\n\r\n");
    CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::Ok);
    CHECK(context.getAll());
    CHECK(context.request().path() == "/split");
}

void testBodySplit()
{
    HttpContext context;
    Buffer buffer;

    buffer.append("POST /echo HTTP/1.1\r\nHost: test\r\nContent-Length: 5\r\n\r\nhe");
    CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::Ok);
    CHECK(!context.getAll());
    CHECK(context.request().body().empty());

    buffer.append("llo");
    CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::Ok);
    CHECK(context.getAll());
    CHECK(context.request().body() == "hello");
    CHECK(buffer.readableBytes() == 0);
}

void testPipelining()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("GET /first HTTP/1.1\r\nHost: a\r\n\r\n"
                  "GET /second HTTP/1.1\r\nHost: b\r\n\r\n");

    CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::Ok);
    CHECK(context.getAll());
    CHECK(context.request().path() == "/first");

    context.reset();
    CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::Ok);
    CHECK(context.getAll());
    CHECK(context.request().path() == "/second");
    CHECK(buffer.readableBytes() == 0);
}

void testInvalidRequestLine()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("BOGUS / HTTP/1.1\r\nHost: test\r\n\r\n");

    CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    CHECK(!context.getAll());
}

void testBodyTooLarge()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("POST /x HTTP/1.1\r\nHost: test\r\nContent-Length: 70000000\r\n\r\n");

    CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BodyTooLarge);
}

void testRequestLineTooLong()
{
    {
        HttpContext context;
        Buffer buffer;
        buffer.append(std::string(HttpContext::kMaxRequestLineSize + 1, 'A'));
        CHECK(context.parseRequest(&buffer) ==
              HttpContext::ParseResult::RequestLineTooLong);
    }

    {
        HttpContext context;
        Buffer buffer;
        buffer.append("GET /" + std::string(HttpContext::kMaxRequestLineSize, 'a') +
                      " HTTP/1.1\r\n\r\n");
        CHECK(context.parseRequest(&buffer) ==
              HttpContext::ParseResult::RequestLineTooLong);
    }
}

void testHeadersTooLarge()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("GET / HTTP/1.1\r\n");

    const std::string header = "X-Test: " + std::string(1024, 'a') + "\r\n";
    while (buffer.readableBytes() <= HttpContext::kMaxHeaderSize)
    {
        buffer.append(header);
    }

    CHECK(context.parseRequest(&buffer) ==
          HttpContext::ParseResult::HeadersTooLarge);
}

void testUnsupportedTransferEncoding()
{
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("POST /x HTTP/1.1\r\nHost: test\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n");
        CHECK(context.parseRequest(&buffer) ==
              HttpContext::ParseResult::UnsupportedTransferEncoding);
    }

    {
        HttpContext context;
        Buffer buffer;
        buffer.append("POST /x HTTP/1.1\r\nHost: test\r\nTransfer-Encoding: gzip\r\n\r\n");
        CHECK(context.parseRequest(&buffer) ==
              HttpContext::ParseResult::UnsupportedTransferEncoding);
    }

    {
        // 多个 Transfer-Encoding 头：任意一个不是 identity 就拒绝
        HttpContext context;
        Buffer buffer;
        buffer.append("POST /x HTTP/1.1\r\n"
                      "Host: test\r\n"
                      "Transfer-Encoding: identity\r\n"
                      "Transfer-Encoding: chunked\r\n\r\n");
        CHECK(context.parseRequest(&buffer) ==
              HttpContext::ParseResult::UnsupportedTransferEncoding);
    }

    {
        HttpContext context;
        Buffer buffer;
        buffer.append("POST /x HTTP/1.1\r\n"
                      "Host: test\r\n"
                      "Transfer-Encoding: identity\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::Ok);
        CHECK(context.getAll());
    }

    {
        // Content-Length 与 Transfer-Encoding 同时出现必须拒绝
        HttpContext context;
        Buffer buffer;
        buffer.append("POST /x HTTP/1.1\r\n"
                      "Host: test\r\n"
                      "Transfer-Encoding: identity\r\n"
                      "Content-Length: 0\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
}

void testContentLengthValidation()
{
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("POST /x HTTP/1.1\r\nHost: test\r\n"
                      "Content-Length: 5\r\nContent-Length: 5\r\n\r\nhello");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("POST /x HTTP/1.1\r\nHost: test\r\n"
                      "Content-Length: 5\r\nContent-Length: 6\r\n\r\nhello");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("POST /x HTTP/1.1\r\nHost: test\r\n"
                      "Content-Length: abc\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("POST /x HTTP/1.1\r\nHost: test\r\n"
                      "Content-Length: \r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
}

void testHostValidation()
{
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("GET / HTTP/1.1\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("GET / HTTP/1.1\r\nHost: \r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
    {
        // HTTP/1.0 不强制要求 Host
        HttpContext context;
        Buffer buffer;
        buffer.append("GET / HTTP/1.0\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::Ok);
        CHECK(context.getAll());
    }
}

void testMalformedHeaders()
{
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("GET / HTTP/1.1\r\nHost: test\r\nBadHeader\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("GET / HTTP/1.1\r\nHost: test\r\nBad Header: x\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("GET / HTTP/1.1\r\nHost: test\r\nX-Test : x\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("GET / HTTP/1.1\r\nHost: test\r\n folded\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
    {
        HttpContext context;
        Buffer buffer;
        buffer.append("GET / HTTP/1.1\r\nHost: test\r\nX-Test: a\x01b\r\n\r\n");
        CHECK(context.parseRequest(&buffer) == HttpContext::ParseResult::BadRequest);
    }
}

void testReset()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("GET /a HTTP/1.1\r\nHost: test\r\n\r\n");

    REQUIRE(context.parseRequest(&buffer) == HttpContext::ParseResult::Ok);
    REQUIRE(context.getAll());
    context.reset();

    CHECK(!context.getAll());
    CHECK(context.request().path().empty());
    CHECK(context.request().method() == HttpRequest::Method::Invalid);
}

} // namespace

int main()
{
    testCompleteRequest();
    testRequestLineSplit();
    testBodySplit();
    testPipelining();
    testInvalidRequestLine();
    testBodyTooLarge();
    testRequestLineTooLong();
    testHeadersTooLarge();
    testUnsupportedTransferEncoding();
    testContentLengthValidation();
    testHostValidation();
    testMalformedHeaders();
    testReset();

    return testFailureCount() == 0 ? 0 : 1;
}
