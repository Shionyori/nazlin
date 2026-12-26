#include "http/httprequest.h"
#include "test_common.h"

#include <string>

namespace {

void addHeaderLine(HttpRequest& request, const std::string& line)
{
    const size_t colon = line.find(':');
    REQUIRE(colon != std::string::npos);
    request.addHeader(line.data(),
                      line.data() + colon,
                      line.data() + line.size());
}

void testContentLength()
{
    HttpRequest request;
    addHeaderLine(request, "Content-Length: 42");
    CHECK(request.contentLength() == 42);

    HttpRequest invalid;
    addHeaderLine(invalid, "Content-Length: 12x");
    CHECK(invalid.contentLength() == 0);

    HttpRequest missing;
    CHECK(missing.contentLength() == 0);

    HttpRequest tooLarge;
    addHeaderLine(tooLarge, "Content-Length: 70000000");
    CHECK(tooLarge.contentLength() == HttpRequest::kMaxBodySize + 1);
}

void testParseContentLength()
{
    HttpRequest missing;
    size_t len = 123;
    CHECK(missing.parseContentLength(len) == HttpRequest::ContentLengthResult::Absent);
    CHECK(len == 0);

    HttpRequest valid;
    addHeaderLine(valid, "Content-Length: 42");
    CHECK(valid.parseContentLength(len) == HttpRequest::ContentLengthResult::Valid);
    CHECK(len == 42);

    HttpRequest invalid;
    addHeaderLine(invalid, "Content-Length: 12x");
    CHECK(invalid.parseContentLength(len) == HttpRequest::ContentLengthResult::Invalid);

    HttpRequest tooLarge;
    addHeaderLine(tooLarge, "Content-Length: 70000000");
    CHECK(tooLarge.parseContentLength(len) == HttpRequest::ContentLengthResult::TooLarge);

    HttpRequest duplicate;
    addHeaderLine(duplicate, "Content-Length: 1");
    addHeaderLine(duplicate, "Content-Length: 1");
    CHECK(duplicate.parseContentLength(len) == HttpRequest::ContentLengthResult::Invalid);
}

void testHeaderLookup()
{
    HttpRequest request;
    addHeaderLine(request, "Host: Example.COM");
    addHeaderLine(request, "X-Test  :   value   ");

    CHECK(request.header("host") == "Example.COM");
    CHECK(request.header("HOST") == "Example.COM");
    CHECK(request.header("x-test") == "value");
    CHECK(request.header("missing").empty());
}

void testKeepAlive()
{
    HttpRequest http11;
    http11.setVersion(HttpRequest::Version::HTTP_1_1);
    CHECK(http11.isKeepAlive());

    HttpRequest http11Close;
    http11Close.setVersion(HttpRequest::Version::HTTP_1_1);
    addHeaderLine(http11Close, "Connection: close");
    CHECK(!http11Close.isKeepAlive());

    HttpRequest http10;
    http10.setVersion(HttpRequest::Version::HTTP_1_0);
    CHECK(!http10.isKeepAlive());

    HttpRequest http10KeepAlive;
    http10KeepAlive.setVersion(HttpRequest::Version::HTTP_1_0);
    addHeaderLine(http10KeepAlive, "Connection: Keep-Alive");
    CHECK(http10KeepAlive.isKeepAlive());
}

void testDuplicateRequestHeaders()
{
    HttpRequest request;
    addHeaderLine(request, "Cookie: a=1");
    addHeaderLine(request, "Cookie: b=2");

    const auto values = request.headerValues("cookie");
    REQUIRE(values.size() == 2);
    CHECK(values[0] == "a=1");
    CHECK(values[1] == "b=2");
    CHECK(request.header("cookie") == "a=1");
}

void testKeepAliveWithDuplicateConnectionHeaders()
{
    // 多个 Connection 头时，任意一个含 close 都不能保持连接
    HttpRequest keepAliveThenClose;
    keepAliveThenClose.setVersion(HttpRequest::Version::HTTP_1_1);
    addHeaderLine(keepAliveThenClose, "Connection: keep-alive");
    addHeaderLine(keepAliveThenClose, "Connection: close");
    CHECK(!keepAliveThenClose.isKeepAlive());

    HttpRequest closeThenKeepAlive;
    closeThenKeepAlive.setVersion(HttpRequest::Version::HTTP_1_1);
    addHeaderLine(closeThenKeepAlive, "Connection: close");
    addHeaderLine(closeThenKeepAlive, "Connection: keep-alive");
    CHECK(!closeThenKeepAlive.isKeepAlive());
}

void testReset()
{
    HttpRequest request;
    request.setMethod(HttpRequest::Method::POST);
    request.setVersion(HttpRequest::Version::HTTP_1_1);
    request.setPath("/x");
    request.setBody("body");
    addHeaderLine(request, "Host: example.com");

    request.reset();

    CHECK(request.method() == HttpRequest::Method::Invalid);
    CHECK(request.version() == HttpRequest::Version::Unknown);
    CHECK(request.path().empty());
    CHECK(request.body().empty());
    CHECK(request.header("host").empty());
}

} // namespace

int main()
{
    testContentLength();
    testParseContentLength();
    testHeaderLookup();
    testKeepAlive();
    testDuplicateRequestHeaders();
    testKeepAliveWithDuplicateConnectionHeaders();
    testReset();

    return testFailureCount() == 0 ? 0 : 1;
}
