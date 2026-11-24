#include "httpresponse.h"
#include "test_common.h"

#include <string>

namespace {

std::string serialize(const HttpResponse& response)
{
    Buffer output;
    response.appendToBuffer(&output);
    return output.retrieveAsString(output.readableBytes());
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

    return testFailureCount() == 0 ? 0 : 1;
}
