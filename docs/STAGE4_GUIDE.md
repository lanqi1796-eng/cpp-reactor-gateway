# 第四阶段：可靠性与网关治理

## 合并（推荐）
本增量包基于上一轮交付的 stage3 ZIP 与目录重构后的 CMake 布局，保留 app/、src/net/、src/http/、src/gateway/、cmake/、config/、tests/。先备份本地工程，逐文件比较再覆盖，尤其是 Connection、TcpClient 和 ProxySession；不要覆盖你自己后续修改的代码。本增量不含根 CMakeLists.txt，保留上一轮目录重构版本（应 include(cmake/Gateway.cmake)）。如果尚未整理文件，先完成目录迁移。

```bash
sudo apt install libjson-c-dev pkg-config
cd ~/projects/reactor_v0_1
cmake -S . -B build-stage4 -DBUILD_LEGACY_SERVER=OFF -DCMAKE_BUILD_TYPE=Debug -DENABLE_SANITIZERS=ON
cmake --build build-stage4 -j4
ctest --test-dir build-stage4 --output-on-failure -V
```
独立完整包仅包含网关所需源码，不含你原 HTTP Server、TCP Tunnel、业务线程池等旧模块，默认 BUILD_LEGACY_SERVER=OFF；不要将它整体覆盖本地原项目。

## 手动验证
终端 A：`python3 tests/routing_demo_backend.py`（启动 9001～9006）。
终端 B：`./build-stage4/gateway --config config/gateway.json`。
终端 C：`curl -i http://127.0.0.1:9998/api/user`，`curl -s http://127.0.0.1:9090/metrics`，`tail -f logs/access.log`。
健康检查默认 5 秒一次，连续失败 3 次摘除、连续成功 2 次恢复；TCP 探测只验证连接建立，不验证 HTTP 业务健康。禁用节点不探测。节点初始视为健康，达到阈值才改变状态。配置可通过降低间隔与阈值加快实验。后端失败不重试。

## 配置
保留旧的 timeout_seconds；如果同时指定 timeouts.total_seconds，后者优先。缺少治理配置的第三阶段 JSON 与命令行启动方式保持可用。示例 gateway.json 默认启用治理功能。
- health_check: enabled, interval_seconds, timeout_seconds, unhealthy_threshold, healthy_threshold。启用时总节点数限制为 256。
- timeouts: connect_seconds, request_write_seconds, first_byte_seconds, read_idle_seconds, total_seconds, downstream_write_seconds。客户端请求接收仍固定 10 秒。总超时覆盖连接到响应解析完成，后续独立下游写出期限。请求写入计时以入队及写入内核完成回调为基础；若已收到响应则进入读取计时。
- rate_limit: enabled, rate, burst。全局令牌桶，仅匹配有效路由后才消耗令牌，不包含管理端口请求。尚未实现集群级/IP级限流。
- backpressure: stream_fixed_length, max_stream_body_bytes。启用时大于 8 MiB 且不超过 max_stream_body_bytes 的 Content-Length 响应流式转发。下游待发送队列最多 1 MiB；接近上限（预留 64 KiB）暂停上游读取，写队列清空后恢复。不是整个进程 RSS 上限；小响应、Chunked、EOF 仍完整缓冲且 Body 上限 8 MiB。暂停期间上游读取空闲计时替换为背压写出期限，事务总超时仍有效。已提交响应后出错直接关闭连接，不拼接第二条 HTTP 响应。
- access_log: enabled, path。JSON Lines，每秒刷盘；仍是 EventLoop 内同步文件输出，非异步日志库。记录 request_id、method、path（无 query）、cluster、upstream、status、duration_ms、outcome、error_reason 和计划发送字节数，不记录认证字段或请求体。duration 从 accept 到 close，write_drained 指数据已交给内核，不代表客户端已收到。日志文件路径相对启动工作目录。
- metrics: enabled, port。固定绑定 127.0.0.1，独立管理端口，仅提供 GET /metrics。状态码计数是计划/提交响应状态，不等同于客户端成功接收；aborted 单独计数。超时计数目前统计 504 状态（包括上游本身的 504），已提交响应后的失败以 aborted 与日志区分。健康指标表示节点可参与调度。背压次数/历史最大待发送字节数在事务结束时汇总。延迟为 accept 到 close 的累计直方图。

## 测试证据
见 STAGE4_TEST_RESULTS.txt。ASan/UBSan 独立 Linux Debug 编译，最终 6/6 套件通过。初次增加测试时旧并发回归有一次失败，重跑通过；日志测试最初未等待第二条日志刷盘，修正测试等待条件。未验证本地 Legacy server、真实不可达黑洞的 TCP 连接超时、长期压力及所有协议的流式背压；没有 GitHub 写入。
