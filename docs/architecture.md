# Nazlin 架构说明

本文档描述 Nazlin 的模块划分、线程模型、对象生命周期和关键流程。

## 1. 模块与依赖

代码位于 `lib/`，构建为多个静态库。依赖关系严格单向，图中箭头表示依赖关系（对应 `target_link_libraries`）：

```mermaid
flowchart BT
    base["nl-base<br/>Logger"]
    socket["nl-socket<br/>Socket / 地址工具"]
    core["nl-core<br/>EventLoop / Epoll / Channel<br/>TimerQueue / Buffer / Connection"]
    tcp["nl-tcp<br/>TcpServer / TcpClient"]
    udp["nl-udp<br/>UdpServer / UdpClient"]
    http["nl-http<br/>HttpRequest / HttpResponse<br/>HttpContext / HttpServer"]
    all["nazlin<br/>汇总接口目标"]

    socket --> base
    core --> socket
    tcp --> core
    tcp --> socket
    udp --> socket
    http --> tcp
    http --> core
    all -.->|INTERFACE| http
    all -.->|INTERFACE| udp
    all -.->|INTERFACE| tcp
```

对应到 CMake 目标：

| 目标 | 直接依赖 | 包含内容 |
| --- | --- | --- |
| `nl-base` | 无 | `Logger` |
| `nl-socket` | `nl-base` | `Socket`、地址/非阻塞工具 |
| `nl-core` | `nl-socket` | `EventLoop`、`Epoll`、`Channel`、`TimerQueue`、`Buffer`、`Connection` |
| `nl-tcp` | `nl-core`、`nl-socket` | `TcpServer`、`TcpClient` |
| `nl-udp` | `nl-socket` | `UdpServer`、`UdpClient` |
| `nl-http` | `nl-tcp`、`nl-core` | `HttpRequest`、`HttpResponse`、`HttpContext`、`HttpServer` |
| `nazlin` | `nl-http`、`nl-udp`、`nl-tcp` | 聚合接口目标（`nazlin::nazlin`） |

- 所有公共头文件都通过 `lib/` 作为根目录引用，例如 `#include "core/eventloop.h"`。
- 依赖只向下，不存在反向依赖；`nl-udp` 不依赖 `nl-core`，因此不会带入 `EventLoop`。
- `Connection` 属于 `nl-core`，被 `TcpServer`、`HttpServer` 等上层模块复用。

## 2. 线程模型

采用 one loop per thread：

- **mainLoop**：`TcpServer` 自带一个 `EventLoop`，在调用 `run()` 的线程中通过 `loop()` 阻塞运行，负责 `accept` 新连接和统一停止流程。
- **ioLoop 线程池**：`EventLoopThreadPool` 创建 `numThreads` 个线程，每个线程运行一个 `EventLoop`。新连接按轮询（`getNextLoop()`）分配到某个 ioLoop，此后该连接的所有读写、定时器、关闭都在这个线程执行。
- **numThreads = 0**：不启动额外线程，`getNextLoop()` 直接返回 mainLoop，所有连接回到 mainLoop 处理。

线程契约：

| 操作 | 允许的线程 |
| --- | --- |
| `EventLoop::loop()` | 独占该 EventLoop 的线程 |
| `addChannel / updateChannel / removeChannel` | loop 线程（loop 启动前的注册除外，如 `TcpServer::start`） |
| `runAfter / runEvery / cancelTimer` | loop 线程（跨线程通过 `runInLoop`） |
| `Connection::setIdleTimeout` | 连接所属 ioLoop 线程 |
| `Connection::send / shutdownWrite / closeAfterWrite / forceClose / drain` | 任意线程（内部自动投递到所属 ioLoop） |
| `EventLoop::quit` | 任意线程（置原子标志并唤醒 loop） |
| 用户回调（连接、消息、关闭、定时器） | 对应连接的 ioLoop 线程（HTTP handler 也在 ioLoop 线程同步执行） |
| `TcpServer::run()` | 调用线程，阻塞直到 `mainLoop.quit()` |
| `TcpServer::start()` | `run()` 之前，调用线程 |
| `TcpServer::stop()` | `run()` 之后，非 ioLoop 线程；阻塞直到停止完成 |

跨线程通知通过 `eventfd` wakeup：

- `EventLoop::runInLoop(cb)`：在 loop 线程则直接执行，否则入队；
- `EventLoop::queueInLoop(cb)`：总是入队，并按需唤醒 loop；
- 待执行任务用 `callingPendingFunctors` 标志保证竞态窗口内也会唤醒；每个任务单独 try/catch，异常不会终止循环。

## 3. 核心组件

### EventLoop / Epoll / Channel

- `Epoll` 封装 epoll fd 与事件数组，通过 `epoll_event.data.ptr` 在注册时保存 `Channel*`，就绪时原样取回。
- `Channel` 保存 fd、关注事件（events）、就绪事件（revents）和读/写/错误回调；禁止拷贝和移动，生命周期由持有者（如 `Connection`）管理。
- `EventLoop` 持有 `Epoll`、wakeup channel、timer channel 和 pending functor 队列。
- `threadId` 用 `std::atomic<std::thread::id>` 保存，支持 `isInLoopThread()` 判断与线程亲和性断言。
- 在 `loop()` 启动前沿 loop 线程（如 `TcpServer::start`）注册 channel 是允许的；启动后注册/更新/删除都要求处于 loop 线程。

### TimerQueue

- 基于 `timerfd` + `std::multimap<时间点, Entry>` 的定时器队列，`index_` 哈希表支持 O(1) 取消。
- 支持一次性与周期性任务，`TimerId` 从 1 单调递增（0 表示无效）。
- 到期处理在 loop 线程的 timer channel 回调中执行。

### Buffer

- 输入/输出缓冲区，支持从 fd 读取、写入 fd、按长度取出、`retrieveAsString` 等；所有网络 I/O 使用非阻塞 fd，配合 `EAGAIN/EWOULDBLOCK` 处理。

### Connection

对一条 TCP 连接的封装（当前由 `TcpServer` 在 accept 后创建），使用 `std::shared_ptr` 管理，并继承 `enable_shared_from_this`。构造后初始状态为 `Connecting`，注册到 ioLoop 后才进入 `Connected`。

状态机：

```mermaid
stateDiagram-v2
    [*] --> Connecting: TcpServer 接受连接后构造
    Connecting --> Connected: connectEstablished()
    Connected --> Disconnecting: shutdownWrite() / drain()（无 drainCallback） / closeAfterWrite()
    Connected --> Disconnected: forceClose() / 对端 FIN / 读写错误 / 空闲超时 / 输出超硬上限
    Disconnecting --> Disconnecting: 缓冲排空后 shutdown(SHUT_WR) 并等待对端 FIN
    Disconnecting --> Disconnected: closeAfterWrite 缓冲排空 / 对端 FIN / 读写错误 / forceClose()
    Disconnected --> [*]: 从连接表移除并析构
```

各转换的实际行为：

| 当前状态 | 触发 | 下一状态 | 动作 |
| --- | --- | --- | --- |
| `Connecting` | `connectEstablished()` | `Connected` | 注册 `EPOLLIN`，调用 `connectionCallback`，启动空闲定时器 |
| `Connected` | `shutdownWrite()` | `Disconnecting` | 输出缓冲为空则立即 `shutdown(SHUT_WR)`，否则等写完 |
| `Connected` | `drain()`（未设置 `drainCallback`） | `Disconnecting` | 同上；若设置了 `drainCallback`，则状态不变，由上层决定何时关闭 |
| `Connected` | `closeAfterWrite()` | `Disconnecting` | 标记 `closeAfterWrite_`；输出缓冲已空则直接 `forceClose` → `Disconnected` |
| `Connected` | `forceClose()` / 读 0 / 读写错误 / 空闲超时 / 输出超硬上限 | `Disconnected` | `removeChannel`、调用 `closeCallback`、关闭 fd |
| `Disconnecting` | 输出缓冲排空（`closeAfterWrite_` 为假） | `Disconnecting` | 执行 `shutdown(SHUT_WR)`，继续读等待对端 FIN |
| `Disconnecting` | 输出缓冲排空且 `closeAfterWrite_` 为真 | `Disconnected` | 直接 `forceClose` |
| `Disconnecting` | 对端 FIN / 读写错误 / `forceClose()` | `Disconnected` | 同 `Connected → Disconnected` 的关闭动作 |

主要行为和回调：

- **读**：`handleRead()` 读入 inputBuffer，调用 `messageCallback(conn, buf)`；读 0（对端 FIN）或读出错时关闭；若回调中连接仍为 `Connected`，随后刷新空闲定时器。
- **写/背压**：`send()` 在输出缓冲为空且未监听 `EPOLLOUT` 时先尝试直接写，剩余追加到 outputBuffer 并注册 `EPOLLOUT`；后续由 `handleWrite()` 继续发送。
  - 高水位（默认 64 MiB）首次越过触发 `highWaterCallback`，并用 `highWaterMarked_` 避免重复触发；
  - 回落到低水位（默认 32 MiB）触发 `lowWaterCallback`；
  - 超过硬上限（默认 128 MiB）直接 `forceClose()`（先检查上限再追加，避免先分配大块内存）。
- **空闲超时**：每次读/写刷新空闲定时器；超时 `forceClose()`。`setIdleTimeout(0)` 禁用。
- **优雅关闭**：
  - `shutdownWrite()`：半关闭写方向，等待对端关闭；
  - `drain()`：有 `drainCallback` 时交给上层决定关闭时机，否则默认半关闭；
  - `closeAfterWrite()`：等输出缓冲写完后完整关闭；
  - `forceClose()`：立即关闭（`removeChannel` + `closeCallback` + 关闭 fd）；
  - 进入 `Disconnecting` 后继续读，直到对端 FIN、错误或 `closeAfterWrite` 排空后关闭。
- **用户上下文**：`setContext(shared_ptr<void>)` 用于把协议状态（如 `HttpConnectionState`）绑定到连接生命周期。
- **跨线程安全**：跨线程调用和定时器回调统一捕获 `weak_ptr`，避免对象已销毁造成悬空。

## 4. TcpServer

启动流程（`start(ip, port)` 返回 `bool`）：

1. create 并设为非阻塞，然后 bind / listen；打开 `idleFd` 用于处理 `EMFILE`（打开失败只告警，不阻止启动）；
2. 启动 `EventLoopThreadPool`；
3. 将监听 channel 注册到 mainLoop。

任一步失败都会回滚已分配资源（监听 fd、idleFd、线程池），允许重新 `start()`。

`handleAccept()` 循环 accept 直到 `EAGAIN`：

- 处理 `ECONNABORTED`（跳过）、`EMFILE/ENFILE`（关闭 idleFd，accept 并立即关闭一个连接，再重开 idleFd）；
- 新连接设为非阻塞并开启 `TCP_NODELAY`；
- 创建 `Connection` 存入 `connections` 表（`connectionsMutex` 保护），再通过 `ioLoop->runInLoop` 调用 `connectEstablished()`。

优雅停止（`stop()` 是阻塞调用，由 `stopMutex_` 串行化）：

1. 通过 `runInLoop` 在 mainLoop 关闭监听 socket，向所有连接下发 `drain()`，完成后置 `drainStarted_` 并唤醒 `stop()`；
2. 等 `connections` 连接表清空（连接自然排空），最多等待 `stopTimeout_`（默认 5s，可配）；
3. 超时后对剩余连接调用 `forceClose()`，并再等最多 200ms 让其从连接表移除；
4. 停止线程池（quit + join 所有 ioLoop）；
5. 关闭 `idleFd`，清空连接表，`mainLoop.quit()` 让 `run()` 返回。

`connections` 和停止状态由 `connectionsMutex` 与条件变量 `stopCv_` 同步；连接从表中移除在所属 ioLoop 中通过 `queueInLoop` 执行（`TcpServer::onClose`）。

## 5. HTTP 层

`HttpServer` 组合一个 `TcpServer`，为每个连接挂载 `HttpConnectionState`（含 `HttpContext` 和请求截止定时器 ID），整体流程：

- **解析**：`HttpContext::parseRequest()` 状态机（`ExpectRequestLine` → `ExpectHeaders` → `ExpectBody` → `GotAll`），支持半包/粘包；
  - 请求行上限 8 KiB（414）、头部上限 64 KiB（431）、body 上限 64 MiB（413）；
  - HTTP/1.1 要求恰好一个非空 `Host`，否则 400；`Transfer-Encoding` 与 `Content-Length` 同时出现返回 400；
  - 严格校验 `Content-Length`（重复、非法返回 400，超过上限返回 413）；
  - `Transfer-Encoding` 仅接受 `identity`，其他（例如 `chunked`）返回 501。
- **请求处理**：`handleRequest()` 循环处理缓冲区中所有完整请求（pipelining）；路由为精确路径匹配（`routeCallbacks_`），未命中则走全局 `httpCallback_`，都没有返回 404；handler 异常返回 500 并关闭连接。
- **超时**：
  - 连接级空闲超时 = keep-alive 超时（默认 60s）；
  - 存在半截请求时启动请求截止定时器（默认 10s），到期返回 408 并关闭；
  - 完整请求进入 handler 前取消截止定时器。
- **响应**：`HttpResponse` 序列化到临时 `Buffer` 后一次 `send`；`Content-Length` 始终按 `body_` 自动计算（忽略手动设置，避免重复）；HEAD 请求省略 body 但保留 `Content-Length`；`Date` 未显式设置时自动生成。
- **停止**：`HttpServer::stop()` 先置 `stopping_`，`TcpServer` 下发 drain 后，`onDrain` 标记 `HttpContext::draining`：处于空闲边界的连接立即关闭，在途请求在响应写完后关闭。

## 6. 错误与健壮性约定

- 发送路径使用 `MSG_NOSIGNAL`（`Socket::send` 默认带该标志，`Connection::handleWrite` 显式传入）避免 `SIGPIPE` 终止进程；EINTR 由底层封装处理（例如 `epoll_wait` 重试）。
- `EventLoop` 的 pending functor 异常隔离；HTTP handler 异常转换为 500。
- 资源所有权：`Connection` 由 `TcpServer::connections` 持有；`Channel` 不可移动，避免 epoll 注册的裸指针悬空；定时器回调持有 `weak_ptr`。
- 测试覆盖：`tests/` 按模块划分（core/socket/tcp/http/base），CI 中额外跑 ASan/UBSan、TSan、libFuzzer smoke 和 bench 编译检查。
