#include "socket/socket.h"
#include "test_common.h"
#include "socket/util.h"

#include <cerrno>

using namespace nl;

namespace {

constexpr const char* kIp = "127.0.0.1";

bool startListener(Socket& listener, int port)
{
    return listener.create(AF_INET, SOCK_STREAM, IPPROTO_TCP) &&
           listener.bind(kIp, port) &&
           listener.listen(8);
}

bool createClient(Socket& client, bool nonBlocking)
{
    if (!client.create(AF_INET, SOCK_STREAM, IPPROTO_TCP))
    {
        return false;
    }
    if (nonBlocking && set_non_blocking(client.getFd()) != 0)
    {
        return false;
    }
    return true;
}

void testNonBlockingConnectSuccess()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    Socket listener;
    REQUIRE(startListener(listener, port));

    Socket client;
    REQUIRE(createClient(client, /* nonBlocking = */ true));

    CHECK(client.connect(kIp, port));

    // 连接已建立时再次 connect 应返回成功（EISCONN）
    CHECK(client.connect(kIp, port));

    Socket accepted = listener.accept();
    CHECK(accepted.isValid());
}

void testBlockingConnectSuccess()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    Socket listener;
    REQUIRE(startListener(listener, port));

    Socket client;
    REQUIRE(createClient(client, /* nonBlocking = */ false));

    CHECK(client.connect(kIp, port));

    Socket accepted = listener.accept();
    CHECK(accepted.isValid());
}

void testNonBlockingConnectRefused()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    Socket client;
    REQUIRE(createClient(client, /* nonBlocking = */ true));

    const bool ok = client.connect(kIp, port);
    const int err = errno;

    CHECK(!ok);
    CHECK(err == ECONNREFUSED);
}

void testBlockingConnectRefused()
{
    const int port = reserveFreePort();
    REQUIRE(port > 0);

    Socket client;
    REQUIRE(createClient(client, /* nonBlocking = */ false));

    const bool ok = client.connect(kIp, port);
    const int err = errno;

    CHECK(!ok);
    CHECK(err == ECONNREFUSED);
}

} // namespace

int main()
{
    testNonBlockingConnectSuccess();
    testBlockingConnectSuccess();
    testNonBlockingConnectRefused();
    testBlockingConnectRefused();

    return testFailureCount() == 0 ? 0 : 1;
}
