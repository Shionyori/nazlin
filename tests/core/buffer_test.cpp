#include "core/buffer.h"
#include "test_common.h"

#include <string>

namespace {

std::string contents(const Buffer& buffer)
{
    return std::string(buffer.peek(), buffer.readableBytes());
}

void testAppendAndRetrieve()
{
    Buffer buffer;
    CHECK(buffer.readableBytes() == 0);

    buffer.append("hello");
    CHECK(buffer.readableBytes() == 5);
    CHECK(contents(buffer) == "hello");

    buffer.retrieve(2);
    CHECK(contents(buffer) == "llo");
    CHECK(buffer.prependBytes() == 2);

    buffer.retrieveAll();
    CHECK(buffer.readableBytes() == 0);
    CHECK(buffer.prependBytes() == 0);
}

void testFindCrlf()
{
    Buffer buffer(8);
    buffer.append("abc\r\ndef");

    const char* crlf = buffer.findCRLF();
    REQUIRE(crlf != nullptr);
    CHECK(std::string(buffer.peek(), crlf - buffer.peek()) == "abc");

    buffer.retrieveUntil(crlf + 2);
    CHECK(contents(buffer) == "def");

    Buffer noCrlf;
    noCrlf.append("abc");
    CHECK(noCrlf.findCRLF() == nullptr);
}

void testGrowthAndWrapAround()
{
    Buffer buffer(4);
    buffer.append(std::string(5000, 'a'));
    CHECK(buffer.readableBytes() == 5000);

    // 制造可回收空间，再追加超过剩余容量的数据，触发 makeSpace 的搬移/扩容分支
    buffer.retrieve(4000);
    buffer.append(std::string(5000, 'b'));

    CHECK(buffer.readableBytes() == 6000);
    const std::string data = contents(buffer);
    CHECK(data.substr(0, 1000) == std::string(1000, 'a'));
    CHECK(data.substr(1000) == std::string(5000, 'b'));
}

void testRetrieveAsString()
{
    Buffer buffer;
    buffer.append("abcdef");

    CHECK(buffer.retrieveAsString(3) == "abc");
    CHECK(contents(buffer) == "def");
}

void testMove()
{
    Buffer source;
    source.append("move me");

    Buffer target(std::move(source));
    CHECK(contents(target) == "move me");
    CHECK(source.readableBytes() == 0);
}

} // namespace

int main()
{
    testAppendAndRetrieve();
    testFindCrlf();
    testGrowthAndWrapAround();
    testRetrieveAsString();
    testMove();

    return testFailureCount() == 0 ? 0 : 1;
}
