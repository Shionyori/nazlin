#include "http/httpresponse.h"
#include "test_common.h"

#include <cctype>
#include <string>

namespace {

std::string serialize(const HttpResponse& response)
{
    Buffer output;
    response.appendToBuffer(&output);
    return output.retrieveAsString(output.readableBytes());
}

std::string toLower(const std::string& s)
{
    std::string result = s;
    for (char& c : result)
    {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return result;
}

std::string dateValue(const std::string& data)
{
    const std::string marker = "Date: ";
    const size_t pos = data.find(marker);
    if (pos == std::string::npos)
    {
        return {};
    }

    const size_t end = data.find("\r\n", pos);
    if (end == std::string::npos)
    {
        return {};
    }
    return data.substr(pos + marker.size(), end - pos - marker.size());
}

size_t countDateHeaders(const std::string& data)
{
    size_t count = 0;
    size_t pos = 0;

    while (pos < data.size())
    {
        const size_t end = data.find("\r\n", pos);
        if (end == std::string::npos)
        {
            break;
        }

        const std::string line = data.substr(pos, end - pos);
        if (line.size() >= 5 && toLower(line.substr(0, 5)) == "date:")
        {
            ++count;
        }
        pos = end + 2;
    }
    return count;
}

void testDefaultOkResponse()
{
    HttpResponse response(/* close = */ false);
    response.setContentType("text/plain");
    response.addHeader("X-Test", "1");
    response.setBody("hello");

    const std::string data = serialize(response);

    CHECK(data.rfind("HTTP/1.1 200 OK\r\n", 0) == 0);
    CHECK(contains(data, "Content-Type: text/plain\r\n"));
    CHECK(contains(data, "X-Test: 1\r\n"));
    CHECK(contains(data, "Content-Length: 5\r\n"));
    CHECK(contains(data, "Connection: keep-alive\r\n"));
    CHECK(data.size() >= 5 && data.substr(data.size() - 5) == "hello");
}

void testCloseConnectionHeader()
{
    HttpResponse response(/* close = */ true);
    response.setBody("bye");

    const std::string data = serialize(response);
    CHECK(contains(data, "Connection: close\r\n"));
}

void testStatusCodeReasons()
{
    HttpResponse notFound(/* close = */ true);
    notFound.setStatusCode(HttpResponse::HttpStatusCode::NotFound);
    CHECK(serialize(notFound).rfind("HTTP/1.1 404 Not Found\r\n", 0) == 0);

    HttpResponse badRequest(/* close = */ true);
    badRequest.setStatusCode(HttpResponse::HttpStatusCode::BadRequest);
    CHECK(serialize(badRequest).rfind("HTTP/1.1 400 Bad Request\r\n", 0) == 0);

    HttpResponse requestTimeout(/* close = */ true);
    requestTimeout.setStatusCode(HttpResponse::HttpStatusCode::RequestTimeout);
    CHECK(serialize(requestTimeout).rfind(
              "HTTP/1.1 408 Request Timeout\r\n", 0) == 0);

    HttpResponse serverError(/* close = */ true);
    serverError.setStatusCode(HttpResponse::HttpStatusCode::InternalServerError);
    CHECK(serialize(serverError).rfind(
              "HTTP/1.1 500 Internal Server Error\r\n", 0) == 0);

    HttpResponse payloadTooLarge(/* close = */ true);
    payloadTooLarge.setStatusCode(HttpResponse::HttpStatusCode::PayloadTooLarge);
    CHECK(serialize(payloadTooLarge).rfind(
              "HTTP/1.1 413 Payload Too Large\r\n", 0) == 0);

    HttpResponse uriTooLong(/* close = */ true);
    uriTooLong.setStatusCode(HttpResponse::HttpStatusCode::RequestUriTooLong);
    CHECK(serialize(uriTooLong).rfind(
              "HTTP/1.1 414 URI Too Long\r\n", 0) == 0);

    HttpResponse headersTooLarge(/* close = */ true);
    headersTooLarge.setStatusCode(
        HttpResponse::HttpStatusCode::RequestHeaderFieldsTooLarge);
    CHECK(serialize(headersTooLarge).rfind(
              "HTTP/1.1 431 Request Header Fields Too Large\r\n", 0) == 0);
}

void testCustomStatusMessage()
{
    HttpResponse response(/* close = */ false);
    response.setStatusCode(HttpResponse::HttpStatusCode::OK);
    response.setStatusMessage("Fine");

    CHECK(serialize(response).rfind("HTTP/1.1 200 Fine\r\n", 0) == 0);
}

void testUserContentLengthIsIgnored()
{
    HttpResponse response(/* close = */ false);
    response.addHeader("Content-Length", "999");
    response.setBody("abcd");

    const std::string data = serialize(response);
    CHECK(contains(data, "Content-Length: 4\r\n"));
    CHECK(!contains(data, "Content-Length: 999\r\n"));
}

void testEmptyBody()
{
    HttpResponse response(/* close = */ false);
    const std::string data = serialize(response);
    CHECK(contains(data, "Content-Length: 0\r\n"));
}

void testHeadResponseOmitsBody()
{
    HttpResponse response(/* close = */ false);
    response.setContentType("text/plain");
    response.setBody("hello");

    Buffer output;
    response.appendToBuffer(&output, /* includeBody = */ false);
    const std::string data = output.retrieveAsString(output.readableBytes());

    CHECK(data.rfind("HTTP/1.1 200 OK\r\n", 0) == 0);
    CHECK(contains(data, "Content-Length: 5\r\n"));
    CHECK(data.find("hello") == std::string::npos);
}

void testDateHeaderFormat()
{
    HttpResponse response(/* close = */ false);
    const std::string data = serialize(response);
    const std::string value = dateValue(data);

    CHECK(!value.empty());
    CHECK(value.size() == 29); // "Tue, 24 Nov 2026 12:34:56 GMT"
    CHECK(value.substr(value.size() - 4) == " GMT");
    CHECK(value[3] == ',' && value[4] == ' ');
    CHECK(countDateHeaders(data) == 1);
}

void testDateHeaderNoDuplicate()
{
    HttpResponse withDate(/* close = */ false);
    withDate.addHeader("Date", "custom");
    const std::string data = serialize(withDate);
    CHECK(countDateHeaders(data) == 1);
    CHECK(contains(data, "Date: custom\r\n"));

    HttpResponse withLowerDate(/* close = */ false);
    withLowerDate.addHeader("date", "custom2");
    const std::string data2 = serialize(withLowerDate);
    CHECK(countDateHeaders(data2) == 1);
    CHECK(contains(data2, "date: custom2\r\n"));
}

void testInvalidHeaderCharacters()
{
    HttpResponse response(/* close = */ false);
    response.addHeader("X-Test", "ok\r\nInjected: yes");
    response.addHeader("X-Bad\r\n", "value");
    response.setContentType("text/plain\r\nInjected: yes");
    response.setStatusMessage("OK\r\nInjected: yes");

    const std::string data = serialize(response);
    CHECK(!contains(data, "Injected"));
    CHECK(!contains(data, "X-Bad"));
    CHECK(!contains(data, "X-Test"));
    CHECK(!contains(data, "Content-Type:"));
    CHECK(data.rfind("HTTP/1.1 200 OK\r\n", 0) == 0);
}

void testDuplicateResponseHeaders()
{
    HttpResponse response(/* close = */ false);
    response.addHeader("Set-Cookie", "a=1");
    response.addHeader("Set-Cookie", "b=2");

    const std::string data = serialize(response);

    CHECK(contains(data, "Set-Cookie: a=1\r\n"));
    CHECK(contains(data, "Set-Cookie: b=2\r\n"));
}

} // namespace

int main()
{
    testDefaultOkResponse();
    testCloseConnectionHeader();
    testStatusCodeReasons();
    testCustomStatusMessage();
    testUserContentLengthIsIgnored();
    testEmptyBody();
    testHeadResponseOmitsBody();
    testDateHeaderFormat();
    testDateHeaderNoDuplicate();
    testDuplicateResponseHeaders();
    testInvalidHeaderCharacters();

    return testFailureCount() == 0 ? 0 : 1;
}
