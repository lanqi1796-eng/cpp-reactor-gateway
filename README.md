# Reactor HTTP Gateway

基于 C++17、Linux epoll 和非阻塞 Socket 的 HTTP/1.1 反向代理与服务网关。项目从 Reactor 网络库逐步扩展到路由、负载均衡、治理与性能测试，采用 JSON 配置和 CMake 构建。

## 功能与边界

- 非阻塞上游连接、HTTP 请求/响应解析、GET/POST/HEAD 转发。
- 最长前缀路由、多上游集群、RR 和 SWRR 负载均衡。
- TCP 主动健康检查、阈值摘除及恢复；连接、首字节、空闲及事务超时。
- 全局令牌桶、结构化访问日志、Prometheus 文本格式指标（本地管理端口）。
- 定长大响应流式背压；已验证 32 MiB 数据完整性及 1 MiB 下游待发送队列限制。
- 第五阶段：非阻塞直接发送优化、可配置连接容量及拒绝计数、可重复的压测与资源采集。

当前为单 Reactor、单连接单事务 HTTP 网关，不支持 HTTP Keep-Alive / 上游连接池、TLS、HTTP/2、多 Reactor 调度、HTTP 健康检查、Chunked/EOF 流式代理。不是生产就绪网关。内存上限指应用层待发送队列，不是总 RSS。

## 架构与目录

```text
app/                  网关入口（本地完整项目还可保留 TcpServer.cpp）
src/net/              Reactor、TCP、Buffer、TimerQueue
src/http/             HTTP 协议解析
src/gateway/          路由、集群、代理事务、治理
src/base/ src/proxy/  本地完整项目的基础工具与 TCP 代理（独立网关包不含）
cmake/                编译模块
config/               运行配置、独立压测配置
tests/                单元/集成/回归测试
benchmarks/           负载生成、后端、资源采集、报告
docs/                 架构、性能报告、历史记录
```

[架构图与生命周期](docs/ARCHITECTURE.md) · [性能测试指南](docs/STAGE5_BENCHMARK_GUIDE.md) · [测试记录](docs/STAGE5_SANITIZER_TEST_RESULTS.txt) · [性能报告](docs/STAGE5_PERFORMANCE_REPORT.md)

## WSL Ubuntu 快速运行

```bash
sudo apt update
sudo apt install build-essential cmake pkg-config libjson-c-dev python3 wrk
cmake -S . -B build-stage5-asan -DBUILD_LEGACY_SERVER=OFF -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=ON
cmake --build build-stage5-asan -j4
ctest --test-dir build-stage5-asan --output-on-failure
```

运行网关（在项目根目录启动）：

```bash
# 终端 A
python3 tests/routing_demo_backend.py
# 终端 B
./build-stage5-asan/gateway --config config/gateway.json
# 终端 C
curl -i http://127.0.0.1:9998/api/user
curl -s http://127.0.0.1:9090/metrics
tail -n 5 logs/access.log
```

原正常配置保留第四阶段限流设置和 64 连接默认上限。新增可选 `"limits":{"max_clients":256}`，合法范围 1～4096，需按机器 fd/内存预算设置，超限 TCP 连接关闭并计入 `gateway_connections_rejected_total`；并非返回 HTTP 503。正常请求超时/限流逻辑不变。提高上限可能提高内存压力，不等同于提高吞吐量。

## 性能基准

```bash
cmake -S . -B build-stage5-release -DBUILD_LEGACY_SERVER=OFF -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release -DENABLE_SANITIZERS=OFF
cmake --build build-stage5-release --target gateway -j4
python3 benchmarks/run.py --gateway build-stage5-release/gateway --max-clients 256 --connections 16 64 128 256 --duration 15 --warmup 3 --repeats 3
```

脚本使用独立回环端口、临时配置和固定 1 KiB 响应；仅在压测中关闭限流，默认不写访问日志，保留健康检查和指标。输出 `summary.csv`、`REPORT.md`、`environment.json`、每轮原始工具结果、资源采样及指标快照。使用 `--access-log` 比较日志开销；`--baseline-gateway` 比较第四阶段 Release 二进制。不要将错误请求吞吐、Debug/Sanitizer 或 ApacheBench 数字包装为 wrk 实测 QPS。

## 验证记录

第四阶段用户 WSL：6/6 CTest 通过（8.74 s）。第五阶段独立测试环境：8/8 CTest 通过（含直接发送、部分写入、EAGAIN 和连接容量）。实际 WSL 第五阶段性能数据仍待采集。性能报告明确区分临时环境的短程 ApacheBench 对照与正式 wrk 数据。
