#include "core/eventloop.h"
#include "core/eventloopthread.h"
#include "test_common.h"

#include <atomic>
#include <stdexcept>
#include <string>
#include <thread>

int main()
{
    // 1) 初始化失败：startLoop() 应把异常重新抛给调用方，而不是永久阻塞
    {
        EventLoopThread thread([](EventLoop *) {
            throw std::runtime_error("init boom");
        });

        std::atomic<bool> returned{false};
        std::string message;

        std::thread caller([&]() {
            try
            {
                thread.startLoop();
            }
            catch (const std::exception &e)
            {
                message = e.what();
            }
            returned = true;
        });

        CHECK(waitFor([&]() { return returned.load(); }, 1000));
        caller.join();

        CHECK(message == "init boom");
        CHECK(thread.getLoop() == nullptr);

        // 失败之后 stop()/析构不能再等一个永远不来的 loop
        thread.stop();
    }

    // 2) 失败可以重试：第二次初始化成功，loop 正常工作
    {
        std::atomic<int> initCalls{0};
        EventLoopThread thread([&](EventLoop *) {
            if (++initCalls == 1)
            {
                throw std::runtime_error("first init fails");
            }
        });

        bool threw = false;
        try
        {
            thread.startLoop();
        }
        catch (const std::exception &)
        {
            threw = true;
        }

        CHECK(threw);
        CHECK(initCalls.load() == 1);

        EventLoop *loop = thread.startLoop();
        CHECK(loop != nullptr);
        CHECK(initCalls.load() == 2);

        // 重试拿到的 loop 真的在跑
        std::atomic<bool> ran{false};
        loop->runInLoop([&]() { ran = true; });
        CHECK(waitFor([&]() { return ran.load(); }, 1000));

        thread.stop();
    }

    // 3) 正常的 startLoop()/stop() 仍然幂等
    {
        EventLoopThread thread;
        EventLoop *loop = thread.startLoop();
        CHECK(loop != nullptr);
        CHECK(thread.startLoop() == loop);
        CHECK(thread.getLoop() == loop);

        std::atomic<bool> ran{false};
        loop->runInLoop([&]() { ran = true; });
        CHECK(waitFor([&]() { return ran.load(); }, 1000));

        thread.stop();
        thread.stop();
    }

    return testFailureCount() == 0 ? 0 : 1;
}
