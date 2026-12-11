# Reactor HTTP Gateway 架构

## 模块分层

```mermaid
flowchart TD
  C[HTTP Client / wrk] -->|downstream TCP| S[HttpProxyServer]
  S --> R[RouteTable]
  R --> L[RateLimiter]
  L --> U[UpstreamCluster / LoadBalancer]
  U --> P[ProxySession]
  P --> UC[UpstreamClient / TcpClient]
  UC --> B[Backend instances]
  P --> H[HttpRequest / HttpResponseParser]
  P --> N[Connection / Buffer / Connector]
  UC --> N
  S --> N
  N --> E[EventLoop / Channel / epoll]
  E --> T[TimerQueue / timerfd]
  HC[HealthChecker] --> U
  HC --> N
  HC --> T
  S --> A[AccessLogger]
  S --> M[Metrics]
  M --> MS[MetricsServer: loopback]
```

- `src/net/`：单 I/O 线程网络层，非阻塞 Socket、事件分发、定时器、缓冲区。
- `src/http/`：HTTP 请求/响应解析、消息边界、逐跳首部处理。
- `src/gateway/`：路由、集群、调度、健康检查、事务超时、限流、日志和指标。
- `app/proxy_main.cpp`：程序入口，配置加载、信号退出。
- `benchmarks/`：独立压测工具，不进入网关二进制。

## 请求生命周期与发送优化

```mermaid
sequenceDiagram
  participant C as Client
  participant G as Gateway
  participant B as Backend
  C->>G: HTTP request
  G->>G: Parse / route / rate limit / select
  G->>B: Nonblocking connect + HTTP request
  B-->>G: Response header / body
  G->>G: Validate framing / bounded buffer
  alt output queue empty
    G-->>C: trySend direct nonblocking send
  else pending output or partial/EAGAIN
    G->>G: append unsent suffix; enable EPOLLOUT
    G-->>C: handleWrite drains queue
  end
  G->>G: close / record metrics and access log
```

对定长大响应，代理在下游待发送队列达到阈值时暂停上游读取；写队列清空后恢复。小响应仍可能走完整缓冲模式。当前每个下游连接只处理一个请求，上游也不复用连接。Chunked 和 EOF 响应不支持流式背压。访问日志为同步输出、周期刷盘，健康检查为 TCP 探测，限流为全局令牌桶。此图不表示多 Reactor 或上游连接池已经实现。

## 性能测量拓扑

```mermaid
flowchart LR
  W[wrk: loopback] --> G[gateway Release]
  G --> B[asyncio fixed response backend]
  P[run.py] --> W
  P -. /proc PID stat, status, fd .-> G
  P -. /proc PID stat, status, fd .-> B
  P -. metrics before and after .-> G
  P --> CSV[raw output / CSV / Markdown report]
```

客户端、网关和后端默认运行在同一台 WSL/Linux 主机。CPU/网络栈竞争意味着结果是整条链路的性能，不是网关理论峰值。
