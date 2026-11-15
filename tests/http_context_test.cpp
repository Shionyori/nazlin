#include "httpcontext.h"
#include "httprequest.h"
#include "test_common.h"

#include <string>

namespace {

void testCompleteRequest()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("GET /hello?x=1 HTTP/1.1\r\nHost: example.com\r\n\r\n");

    CHECK(context.parseRequest(&buffer));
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
    CHECK(context.parseRequest(&buffer));
    CHECK(!context.getAll());

    buffer.append("st: example.com\r\n\r\n");
    CHECK(context.parseRequest(&buffer));
    CHECK(context.getAll());
    CHECK(context.request().path() == "/split");
}

void testBodySplit()
{
    HttpContext context;
    Buffer buffer;

    buffer.append("POST /echo HTTP/1.1\r\nContent-Length: 5\r\n\r\nhe");
    CHECK(context.parseRequest(&buffer));
    CHECK(!context.getAll());
    CHECK(context.request().body().empty());

    buffer.append("llo");
    CHECK(context.parseRequest(&buffer));
    CHECK(context.getAll());
    CHECK(context.request().body() == "hello");
    CHECK(buffer.readableBytes() == 0);
}

void testPipelining()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("GET /first HTTP/1.1\r\n\r\n"
                  "GET /second HTTP/1.1\r\n\r\n");

    CHECK(context.parseRequest(&buffer));
    CHECK(context.getAll());
    CHECK(context.request().path() == "/first");

    context.reset();
    CHECK(context.parseRequest(&buffer));
    CHECK(context.getAll());
    CHECK(context.request().path() == "/second");
    CHECK(buffer.readableBytes() == 0);
}

void testInvalidRequestLine()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("BOGUS / HTTP/1.1\r\n\r\n");

    CHECK(!context.parseRequest(&buffer));
    CHECK(!context.getAll());
}

void testBodyTooLarge()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("POST /x HTTP/1.1\r\nContent-Length: 70000000\r\n\r\n");

    CHECK(!context.parseRequest(&buffer));
}

void testReset()
{
    HttpContext context;
    Buffer buffer;
    buffer.append("GET /a HTTP/1.1\r\n\r\n");

    REQUIRE(context.parseRequest(&buffer));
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
    testReset();

    return testFailureCount() == 0 ? 0 : 1;
}
