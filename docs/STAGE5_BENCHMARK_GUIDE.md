# Stage 5：压测、资源监控和优化指南

## 1. 合并前保存第四阶段基线

请先在本地第四阶段工程执行；若已经合并第五阶段，可从第四阶段提交使用 `git worktree` 构建基线，或者暂时不做前后对照。不要拿 `build-stage4` 的 Debug/ASan 二进制与 Release 对比。

```bash
cd ~/projects/reactor_v0_1
cmake -S . -B build-stage4-release -DBUILD_LEGACY_SERVER=OFF -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release -DENABLE_SANITIZERS=OFF
cmake --build build-stage4-release --target gateway -j4
mkdir -p ~/gateway-bench-baseline
cp build-stage4-release/gateway ~/gateway-bench-baseline/gateway
```

然后备份本地源码并合并第五阶段增量包。保留原 `config/gateway.json`、根 `CMakeLists.txt`、旧 HTTP Server 等模块；替换 `cmake/Gateway.cmake` 并添加测试文件。README 若已有自己的内容，先备份或合并。不要直接把独立网关工程覆盖完整项目。

## 2. 功能回归与 Release 构建

```bash
sudo apt install wrk libjson-c-dev pkg-config
cmake -S . -B build-stage5-asan -DBUILD_LEGACY_SERVER=OFF -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=ON
cmake --build build-stage5-asan -j4
ctest --test-dir build-stage5-asan --output-on-failure -V | tee docs/STAGE5_LOCAL_TEST_RESULTS.txt
cmake -S . -B build-stage5-release -DBUILD_LEGACY_SERVER=OFF -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release -DENABLE_SANITIZERS=OFF
cmake --build build-stage5-release --target gateway -j4
```

应出现 8 个 CTest 测试套件。使用 `python3 benchmarks/test_run.py` 验证负载工具输出解析器。

## 3. 三组自动化实验

所有实验脚本仅启动自己创建的进程，并在结束时清理，不会停止现有 Nginx/网关。动态回环端口在绑定前有很小竞争窗口；若失败查看原始 gateway.log。输出目录必须不存在，防止覆盖历史证据。

先检查 `ulimit -n` 和 `cat /proc/sys/net/ipv4/ip_local_port_range`。单个活跃代理事务可能同时占用上下游两个 TCP fd，再加监听、epoll、timerfd 等。若 fd 软上限不足，先使用较低并发量，或按权限和机器预算调整。不要盲目调大连接容量。每轮都重新启动后端与网关；短暂预热后收集测量数据。

A. 相同上限，观察发送路径优化（16/32/64 并发，64 上限）：

```bash
python3 benchmarks/run.py --gateway build-stage5-release/gateway --baseline-gateway ~/gateway-bench-baseline/gateway --max-clients 64 --connections 16 32 64 --duration 15 --warmup 3 --repeats 3 --output benchmarks/results/same-cap
```

B. 扩容后检查并发阶梯、CPU、RSS 和 fd。基线第四阶段不支持 limits，仍为 64；候选版本为 256，故此实验不能把差异全部归因于发送优化。

```bash
python3 benchmarks/run.py --gateway build-stage5-release/gateway --baseline-gateway ~/gateway-bench-baseline/gateway --max-clients 256 --connections 16 64 128 256 --duration 15 --warmup 3 --repeats 3 --output benchmarks/results/capacity
```

若未保留基线二进制，删掉 `--baseline-gateway` 参数即可。

C. 日志开销（与 B 中 candidate 的相同参数比较）：

```bash
python3 benchmarks/run.py --gateway build-stage5-release/gateway --max-clients 256 --connections 16 64 128 256 --duration 15 --warmup 3 --repeats 3 --access-log --output benchmarks/results/log-on
```

压测期间不要同时编译、运行 Sanitizer 测试或启动其它压力任务。固定机器、编译选项、响应体大小、连接关闭语义、并发数和压测线程数。每个并发等级至少三轮，使用中位数而非最高值。默认线程数 2，可用 `--threads` 修改；记录环境及二进制哈希。

## 4. 手工 wrk 实验（可选）

```bash
# A
python3 benchmarks/backend.py --port 19001
# B
./build-stage5-release/gateway --config config/gateway.benchmark.json
# C
wrk -t2 -c128 -d15s --timeout 3s --latency -H 'Connection: close' http://127.0.0.1:19998/bench
curl -s http://127.0.0.1:19090/metrics
```

此配置是专门用于本地测试的独立文件，禁用限流，不可用于生产。正式自动化实验不要求启动 A/B。官方 wrk: https://github.com/wg/wrk 。如果没有 wrk，可用 `--tool ab` 进行脚本冒烟测试；AB 默认 HTTP/1.0、整数毫秒百分位，不能和 wrk 结果混算。

## 5. 如何读报告

- QPS：工具报告的完成速率，错误响应或失败会污染；`clean_run=false` 不能当作有效吞吐。
- `transfer_bytes_s`：客户端工具报告的传输字节/秒（包含响应头等，非纯业务 Body）。
- `p50_ms` / `p95_ms` / `p99_ms`：工具测量窗口中的延迟百分位，AB 与 wrk 口径不同；wrk 为闭环负载，不代表真实外部到达过程。
- `gateway_cpu_pct` / `backend_cpu_pct`：测量窗口内进程 user+system CPU 时间变化，100% 为一个逻辑核；并非整机百分比。
- `gateway_peak_rss_kib` / `gateway_peak_fds`：100 ms 采样得到的峰值，可能漏掉瞬时峰值；RSS 不是分配器精确统计。`gateway_fds_before/after` 可用于筛查资源未释放，但短窗口不能证明没有长期泄漏。
- `gateway_200`、`gateway_aborted`、`rejected_connections`：前后指标差值。客户端停止时可能仍有在途请求，网关计数和客户端完成数不保证严格相同。旧版本没有拒绝计数，CSV 留空。AB 的 `transport_errors` 对应 Failed requests，含长度检查等失败；wrk 对应四类 Socket error 之和。
- `clean_run` 只是筛选（工具退出 0、完成请求数非零、无工具错误/非成功响应、未观察到新增拒绝），不是生产 SLO。原始日志必须保留。

## 6. 定位下一步优化，而非盲目改代码

| 现象 | 优先调查 |
|---|---|
| gateway CPU 接近 100%、QPS 平台 | 单 Reactor 热点，使用 perf record/report 确认热点后考虑多 I/O 线程 |
| backend CPU 先饱和 | 模拟后端或同机竞争，先换后端/分离负载机 |
| 连接拒绝数增加 | 容量限制、fd 预算；不要将拒绝算作成功 |
| 429 增加 | 限流配置，另做治理测试 |
| P99 升高但 CPU 不饱和 | 上游连接等待、排队、TCP 端口/队列、同步日志 I/O |
| 日志开启后吞吐下降 | 实测证据后再开发有界异步日志队列 |
| 每个请求重复 connect | 后续实现 HTTP 持久连接及上游池，需要完整消息边界/回收契约与重试语义 |
| RSS 或 fd 持续增长 | 延长压力测试、检查事务/定时器/连接生命周期 |

若 WSL 的 perf 可用，可在手动实验中另开终端：`sudo perf record -F 99 -g -p <gateway_pid> -- sleep 15`，然后 `sudo perf report`。部分 WSL 内核不支持硬件性能计数器，不能据此断言程序问题。也可用 `pidstat -p <pid> -u -r 1`（sysstat）。本轮未实际做 perf profiling，不能将上述候选直接定性为已实测 CPU 热点。

## 7. 交付证据

保留 `benchmarks/results/<experiment>/summary.csv`、`REPORT.md`、`environment.json` 及原始子目录。建议把正式报告提交到 docs，避免提交大量运行日志及构建产物。建议在 `.gitignore` 增加 `/benchmarks/results/` 与 `/build-*/`，不覆盖已有规则。
