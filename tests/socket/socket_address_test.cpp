#include "socket/socket.h"
#include "test_common.h"
#include "socket/util.h"

#include <arpa/inet.h>
#include <netinet/in.h>

#include <cerrno>
#include <string>

using namespace nl;

namespace {

void testParseIPv4Valid()
{
    in_addr addr{};

    CHECK(parse_ipv4_address("127.0.0.1", addr));
    CHECK(addr.s_addr == htonl(0x7f000001));

    CHECK(parse_ipv4_address("0.0.0.0", addr));
    CHECK(addr.s_addr == 0);

    CHECK(parse_ipv4_address("255.255.255.255", addr));
    CHECK(addr.s_addr == INADDR_BROADCAST);
}

void testParseIPv4Invalid()
{
    in_addr addr{};

    // inet_addr 会把非法地址返回成 INADDR_NONE，和广播地址无法区分
    CHECK(!parse_ipv4_address("999.1.1.1", addr));
    CHECK(!parse_ipv4_address("1.2.3", addr));
    CHECK(!parse_ipv4_address("not-an-ip", addr));
    CHECK(!parse_ipv4_address("", addr));
}

void testFormatIPv4()
{
    in_addr addr{};
    addr.s_addr = htonl(0x7f000001);
    CHECK(format_ipv4_address(addr) == "127.0.0.1");

    addr.s_addr = 0;
    CHECK(format_ipv4_address(addr) == "0.0.0.0");
}

void testRoundTrip()
{
    in_addr addr{};
    REQUIRE(parse_ipv4_address("192.168.1.10", addr));
    CHECK(format_ipv4_address(addr) == "192.168.1.10");
}

void testBindInvalidAddress()
{
    Socket socket;
    REQUIRE(socket.create(AF_INET, SOCK_STREAM, IPPROTO_TCP));

    errno = 0;
    CHECK(!socket.bind("999.1.1.1", 0));
    CHECK(errno == EINVAL);
}

void testConnectInvalidAddress()
{
    Socket socket;
    REQUIRE(socket.create(AF_INET, SOCK_STREAM, IPPROTO_TCP));

    errno = 0;
    CHECK(!socket.connect("999.1.1.1", 1));
    CHECK(errno == EINVAL);
}

void testSendToInvalidAddress()
{
    Socket socket;
    REQUIRE(socket.create(AF_INET, SOCK_DGRAM, IPPROTO_UDP));

    errno = 0;
    CHECK(socket.sendTo("x", "999.1.1.1", 1) == -1);
    CHECK(errno == EINVAL);
}

} // namespace

int main()
{
    testParseIPv4Valid();
    testParseIPv4Invalid();
    testFormatIPv4();
    testRoundTrip();
    testBindInvalidAddress();
    testConnectInvalidAddress();
    testSendToInvalidAddress();

    return testFailureCount() == 0 ? 0 : 1;
}
