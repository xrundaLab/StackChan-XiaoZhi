# M7 Harness 对接（契约 · 异步上传 · 幂等重试 · 会话关联 · 端到端验收）

| 项目 | 内容 |
|---|---|
| Issue | #31 / #32 / #33 / #34 / #35（M7 Harness 对接） |
| 里程碑 | M7 Harness 对接（PRD v0.1 · 2026-12-14） |
| 基线提交 | `cf63f63`（main，含 M6） |
| 交付 | 默认关闭的异步上传队列 · 幂等重试 · 会话结果关联 · 契约/端到端方案 |
| 结论 | M7.2/M7.3/M7.4 用假传输/合成事件测试通过 + 目标板编译通过；**M7.1 契约确认、M7.5 端到端验收因无正式契约/设备阻塞**，不虚构端点 |

> M7 里程碑：#32/#33/#34 实现并测试（假传输/合成事件）；#31 契约、#35 实机端到端**缺契约/设备标记阻塞**。**不虚构 Harness 端点、不提交凭据。**

---

## 1. M7.1 确认 Harness 接口与数据处理约定（#31）—— 🚫 阻塞

**未获正式契约前只整理待确认清单**（不虚构端点）：

| 待确认项 | 说明 |
|---|---|
| 上传目标 | 端点 URL、协议（HTTPS/WebSocket） |
| 认证 | 凭据类型、刷新、撤销 |
| 加密 | 传输 TLS 版本、静态加密 |
| 会话 ID | 格式、生成方、唯一性 |
| 校验 | 文件摘要算法（SHA-256/CRC32）、幂等键 |
| 错误分类 | 可重试 vs 永久（4xx/5xx/限流） |
| 结果获取 | 轮询/推送、状态机 |
| 保留/删除 | 保留期限、删除 API、授权撤销 |
| 授权/访问 | 谁可读、审计 |

**本机无正式接口文档/审批依据，未确认。** #31 保持 OPEN。

---

## 2. M7.2 默认关闭的异步上传队列（#32）

`main/audio/upload_queue.{h,cc}`：

- `UploadQueue` + `UploadTaskStore`（持久化）+ `IUploadTransport`（传输抽象）。
- **默认关闭**：`enabled=false` 时零上传；`authorized=false` 时零上传。
- **仅对已校验的完整文件**入队：未校验 / `.tmp` 临时文件 / 空校验值 / 无会话 → 拒绝，**无网络请求**。
- **会话绑定 + 幂等标识**：`idempotency_key = session_id:checksum`，重复入队不重复创建。
- **断网/重启后任务仍在**：`Load()` 从持久化恢复。
- **上传失败不删除源文件**（本层从不触碰本地文件）；上传期间新录音入队不阻塞。

**测试**（`tests/upload_queue_test.cc`，39 断言）：默认关闭/未授权/未校验/临时/损坏零请求；成功与去重；重试复用幂等键；超限失败；永久失败；重启恢复；新录音不阻塞；幂等键稳定。

---

## 3. M7.3 传输、校验与幂等重试（#33）

- 结果分类 `UploadOutcome{kOk,kRetryable,kPermanent}`；可重试上限 `max_retries`（默认 3），**复用同一幂等标识**。
- 永久错误（认证/校验/4xx）直接失败；可重试（超时/限流/5xx）累计尝试，超限失败。
- 真实 Harness 传输按契约实现（阻塞于 #31）；本 PR 用**假传输**验证重试时间线与幂等，**不访问生产服务**。

**测试**：可重试→成功（3 次调用同一幂等键）；超限→失败；永久→失败。

---

## 4. M7.4 会议处理结果与本地会话关联（#34）

`main/audio/session_result_store.{h,cc}`：

- `SessionResultStore`：按会话隔离，状态 `processing→succeeded/failed`。
- **终态不可倒退**：重复/乱序结果被忽略，不串会、不状态倒退。
- **未知 ID 忽略**（未知会话不创建记录）。
- **删除按契约**：`Delete` 移除会话；`Serialize/Deserialize` 支持重启一致性。
- detail 为状态描述，**不承载录音正文**（日志脱敏）。

**测试**（`tests/session_result_store_test.cc`，20 断言）：两会话交错无串会；乱序不倒退；未知 ID 忽略；删除；重启一致；日志无正文。

---

## 5. M7.5 授权测试环境端到端上传（#35）—— 🚫 阻塞

**需要已获授权的非生产环境 + K151**：无配置时零上传 → 授权后完成一次录音导出与上传；断网重试后对比两端摘要（仅一个对应会话）；核查日志脱敏、测试数据清理、本地录音可用性。本机无授权环境/设备，未执行。**#35 保持 OPEN。**

---

## 6. 测试（假传输 / 合成事件，不访问生产服务）

```bash
clang++ -std=c++17 -Wall -Wextra -I main/audio \
    tests/upload_queue_test.cc main/audio/upload_queue.cc -o /tmp/upload_queue_test && /tmp/upload_queue_test
clang++ -std=c++17 -Wall -Wextra -I main/audio \
    tests/session_result_store_test.cc main/audio/session_result_store.cc -o /tmp/session_result_test && /tmp/session_result_test
```

**结果**：upload_queue `ALL TESTS PASSED (39)`；session_result `ALL TESTS PASSED (20)`。

---

## 7. 固件构建结果

在干净构建目录（ESP-IDF v5.5.3 / esp32s3 / m5stack-core-s3）集成 `upload_queue.cc`、`session_result_store.cc` 后编译：

| 项 | 结果 |
|---|---|
| 退出码 | **0** |
| error | **0** |
| 应用镜像 | **2,974,880 bytes**（较 M6 的 2,974,208 **+672 bytes**） |
| 应用分区剩余 | 170,848 bytes（**≈5.4%**） |

> 两个新组件均编译进入固件；目标板构建通过。**未上板**，真实上传链路待 #31/#35。

---

## 8. 已知限制与风险

| # | 项 | 说明 |
|---|---|---|
| 1 | **#31 契约阻塞** | 无正式接口文档/审批，端点/认证/加密/保留均待确认 |
| 2 | **#35 实机阻塞** | 无授权测试环境 + K151，端到端上传未验证 |
| 3 | 假传输 | #33 用假传输验证重试/幂等，真实 Harness 传输待契约 |
| 4 | 不虚构端点 | 未提供契约前不写死 URL/凭据 |
| 5 | 本地文件生命周期 | 上传失败不删除源文件；保留/删除策略待契约 |
