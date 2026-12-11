# Reactor HTTP Gateway

基于 **C++17 / Linux / epoll / Reactor** 实现的 HTTP/1.1 高性能反向代理与服务网关，支持多后端路由、负载均衡、故障恢复、流量控制及运行监控。

## 性能表现

在 WSL2 环境下使用 wrk 对 Release 版本进行压测（1 KiB 响应，关闭限流及访问日志）：

- 64 并发下 QPS 达到 **1.4 万**，256 并发下达到 **1.35 万**。
- 256 并发持续压测 5 分钟，平均 QPS 为 10,586，未报告错误。
- 256 并发短时压测下，网关进程 RSS 采样峰值约 10 MiB。
- 完成 32 MiB 定长响应流式转发验证，下游待发送队列控制在 1 MiB 以内。

## 目录

- [性能表现](#性能表现)
- [项目简介](#项目简介)
- [技术栈](#技术栈)
- [整体架构与设计](#整体架构与设计)
- [核心功能](#核心功能)
- [技术难点与解决方案](#技术难点与解决方案)
- [性能测试结果](#性能测试结果)
- [快速上手](#快速上手)
  - [安装依赖并编译](#1-安装依赖并编译)
  - [启动后端与网关](#2-启动后端与网关)
  - [自动化回归测试](#3-自动化回归测试)
  - [复现性能测试](#4-复现性能测试)
- [目录结构](#目录结构)
- [后续优化方向](#后续优化方向)

## 项目简介

本项目从自研 Reactor HTTP Server 演进而来，在原有非阻塞网络库的基础上实现 HTTP 反向代理、多后端路由、负载均衡及网关治理功能。

项目参考 Muduo 和 Nginx 的设计思路，重点研究事件驱动网络编程、HTTP 消息边界处理、异步连接管理及服务故障恢复，并通过自动化测试和性能压测验证系统的正确性与稳定性。

## 技术栈

| 分类 | 技术 |
| --- | --- |
| 编程语言 | C++17、STL、智能指针、RAII、Python |
| 网络编程 | Socket、TCP/IP、HTTP/1.1、epoll LT、Reactor、非阻塞 I/O、readv |
| 事件与定时 | timerfd、eventfd、异步回调、定时任务 |
| 网关治理 | 最长前缀匹配、RR/SWRR、TCP 健康检查、令牌桶、流式背压 |
| 配置与监控 | JSON / json-c、JSON Lines、Prometheus |
| 构建与测试 | Git、CMake、GCC/G++、CTest、ASan、UBSan、wrk |

## 整体架构与设计

```mermaid
flowchart TB

    Client["HTTP Client"]

    subgraph APP["网关应用层"]
        subgraph DP["数据面 Data Plane"]
            Gateway["HTTP Gateway"]
            Parser["HTTP 解析与路由匹配"]
            RateLimit["令牌桶限流"]
            LB["服务集群与负载均衡"]
            Proxy["代理事务与上游转发"]

            Gateway --> Parser
            Parser --> RateLimit
            RateLimit --> LB
            LB --> Proxy
        end

        subgraph CP["治理与观测"]
            Health["主动健康检查"]
            Metrics["Metrics 指标"]
            Log["访问日志"]
        end
    end

    subgraph NET["网络框架层 Network Runtime"]
        Conn["Connection / Buffer / Connector"]
        Reactor["EventLoop / Channel / epoll"]
        Timer["TimerQueue / timerfd"]

        Conn --> Reactor
        Reactor --> Timer
    end

    Backend["Backend Instances"]

    Client -->|HTTP 请求| Gateway
    Proxy -->|上游请求| Backend
    Backend -->|HTTP 响应| Proxy
    Proxy -->|响应转发与背压| Client

    Health -->|更新节点状态| LB
    Gateway -->|指标采集| Metrics
    Gateway -->|事务记录| Log

    Gateway --> Conn
    Proxy --> Conn
    Health --> Conn
    Health --> Timer

    classDef data fill:#1e3a5f,stroke:#60a5fa,color:#ffffff;
    classDef control fill:#164e3b,stroke:#34d399,color:#ffffff;
    classDef network fill:#49391e,stroke:#fbbf24,color:#ffffff;

    class Gateway,Parser,RateLimit,LB,Proxy data;
    class Health,Metrics,Log control;
    class Conn,Reactor,Timer network;
```

| 模块 | 职责 |
| --- | --- |
| 数据面 | HTTP 解析、路由匹配、限流、负载均衡与代理转发 |
| 治理与观测 | 健康检查、访问日志与运行指标统计 |
| 网络框架层 | 非阻塞 I/O、连接管理、事件分发与定时任务 |

当前网关采用单 Reactor 架构，网络事件、代理事务及定时任务由同一事件循环调度，减少跨线程同步开销。网络框架与网关业务分层设计，便于后续扩展多 Reactor 架构。

## 核心功能

### 基础网络与 HTTP 代理

- 基于 epoll LT 实现非阻塞事件驱动，支持异步 TCP 连接、部分读写及按需监听 EPOLLOUT。
- 自研 HTTP/1.1 增量解析器，支持 GET、POST、HEAD 转发及 Content-Length、Chunked、EOF 响应边界处理。
- 基于 JSON 配置管理路由与服务集群，实现最长前缀匹配、普通轮询（RR）及平滑加权轮询（SWRR）。

### 网关治理与性能优化

- **故障恢复：** 基于非阻塞 TCP 连接与定时器实现主动健康检查，通过连续探测阈值自动摘除及恢复故障节点。
- **超时管理：** 支持连接、请求写入、首字节响应、读取空闲及事务总超时。
- **流量控制：** 采用全局令牌桶限制突发流量，超限请求返回 HTTP 429。
- **流式背压：** 定长大响应采用分块转发，下游积压时暂停上游读取，待发送队列清空后恢复。
- **发送路径优化：** 写队列为空时优先尝试非阻塞直接发送，仅缓存未发送的数据，减少数据拷贝与写事件注册。
- **连接容量管理：** 支持配置最大客户端连接数，超容量连接关闭并计入拒绝指标。
- **可观测性：** 提供 JSON Lines 访问日志及 Prometheus 格式指标接口，统计请求数、响应状态、延迟分布、活跃连接及节点状态。

## 技术难点与解决方案

| 技术难点 | 解决方案 |
| --- | --- |
| TCP 部分读写与报文边界 | 采用读写索引、readv 和增量解析状态机，处理部分读写及 HTTP 消息边界。 |
| 后端故障 | 通过异步健康检查与连续探测阈值，实现故障节点自动摘除与恢复。 |
| 慢客户端与数据积压 | 采用流式转发与高水位背压机制，完成 32 MiB 数据传输，待发送队列控制在 1 MiB 以内。 |
| 超时与异常断连 | 采用分阶段超时及统一事务终止机制，避免重复响应并及时回收连接资源。 |
| 高并发连接拒绝 | 将连接容量由固定上限改为可配置，完成 256 并发压测及 fd 回收验证。 |

## 性能测试结果

### 测试环境

- 系统：WSL2 Ubuntu 24.04，x86_64，16 个逻辑核心。
- 编译：C++17 Release，关闭 ASan/UBSan。
- 工具：wrk 4.1.0，2 个压测线程。
- 后端：基于 asyncio 的固定响应模拟服务，响应体 1 KiB。
- 网络：客户端、网关与后端在同机回环网络运行，采用 HTTP 短连接。
- 配置：关闭限流及访问日志，保留健康检查与指标采集。
- 统计：每组重复测试 3 次，取 QPS 中位数；CPU、RSS 和 fd 约每 100 ms 采样一次。

### 并发阶梯测试

| 并发连接数 | 15 s QPS 中位数 | 60 s QPS 中位数 | 15 s P50 中位数 | 15 s RSS 采样峰值 | 15 s fd 采样峰值 |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 16 | 11,207 | 11,822 | 1.22 ms | 4.74 MiB | 41 |
| 64 | 12,412 | 13,560 | 4.71 ms | 5.80 MiB | 137 |
| 128 | 12,099 | 13,534 | 10.04 ms | 7.17 MiB | 265 |
| 256 | 12,054 | 13,452 | 20.75 ms | 9.82 MiB | 518 |

以上测试的最大客户端连接容量统一设置为 256。

在连接容量为 64 的独立对照实验中，64 并发下 QPS 中位数为 14,014，最高单轮 QPS 为 14,026。

### 持续压测与资源回收

| 测试项目 | 测试结果 |
| --- | --- |
| 持续压测 | 256 并发，300 s |
| 平均 QPS | 10,586 req/s |
| 单次持续压测请求量 | 约 317 万次 |
| 累计新版压测请求量 | 约 1880 万次 |
| 错误计数 | 46 轮新版压测均无报告错误 |
| 连接资源回收 | 33 轮短时压测 fd 均恢复至基线 |
| 大文件传输 | 32 MiB 数据完整性校验通过 |
| 下游待发送队列 | 单连接不超过 1 MiB |

累计请求量包含按 QPS 与测试时长估算的数据。

### 优化前后对照

相同连接容量下的 QPS 中位数对比：

| 并发数 | 优化前 | 优化后 | 变化 |
| ---: | ---: | ---: | ---: |
| 16 | 12,454 | 12,828 | +3.00% |
| 32 | 12,893 | 12,846 | -0.37% |
| 64 | 13,746 | 14,014 | +1.94% |

发送路径优化后的吞吐量变化较小，尚不足以证明显著的 QPS 提升。

连接容量由 64 扩展至 256 后，解决了原版本在 128、256 并发压测下大量拒绝连接的问题，新版对应的六轮测试均未报告错误。

当前网关采用单 Reactor 与 HTTP 短连接模式，部分测试存在 P99 长尾延迟，仍有进一步优化空间。

详细文档：

- [系统架构](docs/ARCHITECTURE.md)
- [性能测试指南](docs/STAGE5_BENCHMARK_GUIDE.md)
- [性能分析报告](docs/STAGE5_PERFORMANCE_REPORT.md)
- [自动化测试记录](docs/STAGE5_SANITIZER_TEST_RESULTS.txt)

## 快速上手

以下命令适用于 Linux / WSL Ubuntu，在项目根目录执行。

### 1. 安装依赖并编译

```bash
sudo apt update
sudo apt install build-essential cmake pkg-config libjson-c-dev python3 wrk

cmake -S . -B build-release \
    -DBUILD_LEGACY_SERVER=OFF \
    -DBUILD_TESTING=OFF \
    -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_SANITIZERS=OFF

cmake --build build-release --target gateway -j4
```

### 2. 启动后端与网关

终端 A：启动模拟后端。

```bash
python3 tests/routing_demo_backend.py
```

终端 B：启动网关。

```bash
./build-release/gateway --config config/gateway.json
```

终端 C：发送 HTTP 请求。

```bash
curl -i http://127.0.0.1:9998/api/user
```

验证轮询负载均衡：

```bash
for i in {1..6}; do
    curl -s http://127.0.0.1:9998/api/user
    echo
done
```

查看运行指标与访问日志：

```bash
curl -s http://127.0.0.1:9090/metrics

tail -n 5 logs/access.log
```

默认运行配置位于 `config/gateway.json`，可修改监听端口、路由规则、后端节点、负载均衡策略、健康检查及限流参数。

### 3. 自动化回归测试

```bash
cmake -S . -B build-asan \
    -DBUILD_LEGACY_SERVER=OFF \
    -DBUILD_TESTING=ON \
    -DCMAKE_BUILD_TYPE=Debug \
    -DENABLE_SANITIZERS=ON

cmake --build build-asan -j4

ctest --test-dir build-asan --output-on-failure
```

测试覆盖：

- HTTP 协议解析与反向代理。
- 路由匹配及负载均衡。
- 健康检查、故障摘除与自动恢复。
- 超时管理及令牌桶限流。
- 32 MiB 流式传输与背压。
- 非阻塞直接发送、部分写入及 EAGAIN。
- 连接容量限制及资源回收。
- 访问日志与指标统计。

### 4. 复现性能测试

使用 Release 版本进行压测，脚本自动启动后端与网关、采集资源并清理测试进程。

```bash
python3 benchmarks/run.py \
    --gateway build-release/gateway \
    --max-clients 256 \
    --connections 16 64 128 256 \
    --duration 60 \
    --warmup 10 \
    --repeats 3 \
    --output benchmarks/results/latency-60s-$(date +%Y%m%d-%H%M%S)
```

持续压力测试：

```bash
python3 benchmarks/run.py \
    --gateway build-release/gateway \
    --max-clients 256 \
    --connections 256 \
    --duration 300 \
    --warmup 10 \
    --repeats 1 \
    --output benchmarks/results/long-duration-$(date +%Y%m%d-%H%M%S)
```

测试结果保存在 `benchmarks/results/`，包含：

| 文件 | 内容 |
| --- | --- |
| REPORT.md | 性能测试摘要 |
| summary.csv | QPS、吞吐量、延迟及资源占用 |
| environment.json | 测试环境及程序哈希 |
| load.txt | wrk 原始输出 |
| resources.csv | CPU、RSS、fd 采样数据 |
| metrics-before.txt | 压测前网关指标 |
| metrics-after.txt | 压测后网关指标 |

## 目录结构

```text
.
├── app/                  # 网关及原 HTTP Server 入口
├── src/
│   ├── base/             # 基础工具、业务线程池
│   ├── net/              # Reactor、Socket、Buffer、定时器
│   ├── http/             # HTTP 协议处理
│   ├── proxy/            # TCP 代理
│   └── gateway/          # HTTP 网关、路由、调度与治理
├── cmake/                # CMake 构建模块
├── config/               # 运行配置与独立压测配置
├── tests/                # 单元、集成与回归测试
├── benchmarks/           # 压测脚本与资源采集
├── docs/                 # 架构及测试文档
├── www/                  # 原 HTTP Server 静态资源
├── .gitignore
├── CMakeLists.txt
└── README.md
```

## 后续优化方向

- **连接复用：** 实现 HTTP Keep-Alive 与上游连接池，减少重复 TCP 建连开销。
- **多 Reactor 架构：** 引入多 I/O 线程，提高多核 CPU 利用率与并发处理能力。