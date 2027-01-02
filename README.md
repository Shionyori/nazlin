# Nazlin

Nazlin 是一个用于学习与个人使用的 C++17 网络库。基于 Linux epoll，采用经典的 Reactor 架构（one loop per thread）。

## 特性

- 事件循环：非阻塞 epoll，主从 EventLoop 多线程模型，支持跨线程任务投递
- 定时器：支持一次性/周期性任务，可随时取消
- 连接管理：输出背压（高低水位与硬上限），连接空闲超时
- TCP 服务端/客户端：优雅停止，处理 EINTR、EMFILE、SIGPIPE 等常见异常
- UDP 服务端/客户端：基础阻塞式收发封装
- HTTP/1.1 服务器：keep-alive，请求超时（408），请求行/头部/body 上限（414/431/413），严格请求头校验（Content-Length/Host），HEAD 请求，自动 Date，同名头，非 identity 的 `Transfer-Encoding` 返回 501
- 日志：分级 `Logger`（Debug/Info/Warn/Error），支持自定义 Sink
- 测试：单元测试（CTest），内存/未定义行为检查（ASan/UBSan）和线程竞争检查（TSan），模糊测试（libFuzzer），HTTP 性能基准（bench）

## 构建与测试

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -G Ninja
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Sanitizer：

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DNL_SANITIZE=ON -G Ninja
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DNL_TSAN=ON -G Ninja
```

Fuzz（需要 Clang）：

```bash
cmake -S . -B build-fuzz -DCMAKE_CXX_COMPILER=clang++ -DNL_BUILD_FUZZERS=ON -G Ninja
cmake --build build-fuzz --target http_context_fuzz
./build-fuzz/fuzz/http_context_fuzz fuzz/corpus
```

性能基准：

```bash
bench/run_bench.sh [http|tcp|micro] --record 20261220-baseline
bench/run_bench.sh [http|tcp|micro] --compare 20261220-baseline
```

## 作为依赖使用

```bash
cmake --install build --prefix /path/to/prefix
```

安装后在其它项目的 `CMakeLists.txt` 中：

```cmake
find_package(nazlin CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE nazlin::nazlin)
```

也可以按模块只链接 `nazlin::nl-core`、`nazlin::nl-tcp`、`nazlin::nl-http` 等目标，头文件安装在 `<prefix>/include/nazlin` 下。

架构与线程模型设计见 [docs/architecture.md](docs/architecture.md)。
