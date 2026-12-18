#include "core/buffer.h"
#include "core/channel.h"
#include "core/epoll.h"
#include "socket/socket.h"

#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

using namespace nl;

namespace {

volatile sig_atomic_t g_signalCount = 0;

void onSignal(int)
{
    ++g_signalCount;
}

void installHandler(struct sigaction* oldAction)
{
    struct sigaction action{};
    action.sa_handler = onSignal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0; // 不设置 SA_RESTART，确保系统调用返回 EINTR
    if (sigaction(SIGUSR1, &action, oldAction) != 0)
    {
        std::perror("sigaction");
        std::exit(1);
    }
}

// 在指定线程上持续发信号，最后往 fd 写入一个字节
void interruptThenWrite(pthread_t target, int writeFd)
{
    for (int i = 0; i < 50; ++i)
    {
        pthread_kill(target, SIGUSR1);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const char c = 'x';
    (void)::write(writeFd, &c, 1);
}

void testEpollWaitEintr()
{
    int fds[2];
    if (pipe(fds) != 0)
    {
        std::perror("pipe");
        std::exit(1);
    }

    Epoll epoll;
    Channel channel(fds[0]);
    channel.setEvents(EPOLLIN);
    channel.setReadCallback([]() {});
    if (!epoll.add(&channel))
    {
        std::fprintf(stderr, "epoll.add failed\n");
        std::exit(1);
    }

    const pthread_t target = pthread_self();
    std::thread interrupter(interruptThenWrite, target, fds[1]);

    const int n = epoll.wait(2000);
    interrupter.join();

    std::printf("epoll_wait: n=%d, signals=%d\n",
                n, static_cast<int>(g_signalCount));
    if (n != 1)
    {
        std::fprintf(stderr, "FAIL: epoll_wait did not retry EINTR\n");
        std::exit(1);
    }

    ::close(fds[0]);
    ::close(fds[1]);
}

void testSocketRecvEintr()
{
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
    {
        std::perror("socketpair");
        std::exit(1);
    }

    Socket socket(sv[0]);
    const pthread_t target = pthread_self();
    std::thread interrupter(interruptThenWrite, target, sv[1]);

    char c = 0;
    const ssize_t n = socket.recv(&c, 1, 0);
    interrupter.join();

    std::printf("recv: n=%zd, c=%c, signals=%d\n",
                n, c, static_cast<int>(g_signalCount));
    if (n != 1 || c != 'x')
    {
        std::fprintf(stderr, "FAIL: Socket::recv did not retry EINTR\n");
        std::exit(1);
    }

    ::close(sv[1]);
}

void testBufferReadFdEintr()
{
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
    {
        std::perror("socketpair");
        std::exit(1);
    }

    Buffer buffer;
    const pthread_t target = pthread_self();
    std::thread interrupter(interruptThenWrite, target, sv[1]);

    int savedErrno = 0;
    const ssize_t n = buffer.readFd(sv[0], &savedErrno);
    interrupter.join();

    std::printf("readFd: n=%zd, readable=%zu, signals=%d\n",
                n, buffer.readableBytes(), static_cast<int>(g_signalCount));
    if (n != 1 || buffer.readableBytes() != 1)
    {
        std::fprintf(stderr, "FAIL: Buffer::readFd did not retry EINTR\n");
        std::exit(1);
    }

    ::close(sv[0]);
    ::close(sv[1]);
}

} // namespace

int main()
{
    struct sigaction oldAction{};
    installHandler(&oldAction);

    testEpollWaitEintr();
    testSocketRecvEintr();
    testBufferReadFdEintr();

    sigaction(SIGUSR1, &oldAction, nullptr);
    std::printf("PASS\n");
    return 0;
}
