#include "core/channel.h"
#include "core/eventloop.h"
#include "tcp/tcpserver.h"
#include "test_common.h"

#include <unistd.h>

#include <type_traits>

// Channel 不能拷贝/移动：Epoll 里存的是 Channel*，回调也常捕获自身；
// 一旦允许移动，原地址上的对象就会变成悬空/语义不一致的壳子。
static_assert(!std::is_copy_constructible<Channel>::value, "Channel 不应可拷贝");
static_assert(!std::is_copy_assignable<Channel>::value, "Channel 不应可拷贝赋值");
static_assert(!std::is_move_constructible<Channel>::value, "Channel 不应可移动");
static_assert(!std::is_move_assignable<Channel>::value, "Channel 不应可移动赋值");

int main()
{
    // 1) EventLoop 把 epoll_ctl 的结果暴露给调用方，而不是静默吞掉
    {
        EventLoop loop;

        int fds[2];
        REQUIRE(::pipe(fds) == 0);

        Channel channel(fds[0]);
        CHECK(loop.addChannel(&channel));
        CHECK(!loop.addChannel(&channel)); // 重复 ADD → EEXIST

        CHECK(loop.removeChannel(&channel));
        CHECK(!loop.removeChannel(&channel)); // 重复 DEL → ENOENT

        ::close(fds[0]);
        ::close(fds[1]);
    }

    // 2) 端口被占用时 start() 必须返回 false；失败路径要清理干净，之后还能重新 start()
    {
        const int port = reserveFreePort();
        REQUIRE(port > 0);

        TcpServer first(0);
        REQUIRE(first.start("127.0.0.1", port));

        TcpServer second(0);
        CHECK(!second.start("127.0.0.1", port));

        const int otherPort = reserveFreePort();
        REQUIRE(otherPort > 0);
        CHECK(second.start("127.0.0.1", otherPort));
    }

    return testFailureCount() == 0 ? 0 : 1;
}
