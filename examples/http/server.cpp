#include "http/httpserver.h"

#include <iostream>

int main() {
    HttpServer server;

    // GET /hello -> 返回纯文本
    server.addRouteCallback("/hello", [](const HttpRequest& req, HttpResponse& resp) {
        resp.setStatusCode(HttpResponse::HttpStatusCode::OK);
        resp.setStatusMessage("OK");
        resp.setContentType("text/plain; charset=utf-8");
        resp.setBody("Hello, " + req.path() + "\n");
    });

    // POST /echo -> 回显请求体，用来验证 Content-Length 与 body 解析
    server.addRouteCallback("/echo", [](const HttpRequest& req, HttpResponse& resp) {
        resp.setStatusCode(HttpResponse::HttpStatusCode::OK);
        resp.setStatusMessage("OK");
        resp.setContentType("text/plain; charset=utf-8");
        resp.setBody("request body: " + req.body() + "\n");
    });

    if (!server.start("0.0.0.0", 8080)) {
        std::cerr << "HTTP server start failed\n";
        return 1;
    }

    std::cout << "HTTP server listening on 0.0.0.0:8080\n";
    server.run();
    return 0;
}
