# M4 表情与状态反馈（静默表情 · 屏幕提示 · 验收）

| 项目 | 内容 |
|---|---|
| Issue | #21 / #22 / #23（M4 表情与状态反馈） |
| 里程碑 | M4 表情与状态反馈（PRD v0.1 · 2026-12-14） |
| 基线提交 | `828deae`（main，含 M3） |
| 交付 | 静默倾听/思考表情 · 屏幕保存/完成/故障提示 · 验收方案 |
| 结论 | M4.1/M4.2 宿主机测试通过 + 目标板编译通过；**M4.3 实机验收因无设备阻塞** |

> M4 里程碑：#21/#22 实现并测试；#23 为实机验收，**缺设备标记阻塞，禁止以模拟或编译代替**。表情仅切换表情，不触发语音/舵机/灯光。

---

## 1. M4.1 静默倾听与思考表情（#21）

`main/audio/meeting_expression.{h,cc}`：

- `MeetingExpressionController` + `IExpressionSink`（测试假实现；真机接 `M5StackAvatarDisplay::SetEmotion`）。
- **录音中**（含录音中识别）进入 **低频静默循环** `[listening, thinking]`，最短间隔可配置（默认 4000 ms）。
- **退出复位**：saving/done/fault/idle 停止循环并按状态显示。
- **无副作用**：只调用 `SetExpression`，**不触发 TTS、舵机、灯光**，不暗示已理解会议内容。
- 循环由主循环 `Tick()` 驱动，**不创建定时器**（无遗留）。

**测试**（`tests/meeting_feedback_test.cc`）：最短间隔、长静音 1 小时稳定、反复进出无残留、复位、只调用表情接口。

---

## 2. M4.2 屏幕保存、完成与故障提示（#22）

`main/audio/meeting_status.{h,cc}`：

- `MeetingStatusPresenter` + `IStatusDisplay`（测试假实现；真机接 `Display::SetStatus/SetChatMessage`）。
- `Build()` 纯函数：会议状态 + 存储状态 → 快照（状态栏 / 提示 / 是否可恢复）。
- **成功仅在保存校验通过后**：`kDone` 且 `save_verified` 才显示「已保存」，否则仍「保存中」。
- **故障分类**：无卡 / 空间不足 / 只读 / 拔卡 / 写入失败 / 采集停止，各有文案。
- **可恢复文件**：保存失败且保留 `.tmp` 时提示「可恢复文件已保留」。
- **不泄露会话内容**：提示均为通用文案，不含会话 ID / 音频 / 文件路径。

**测试**：状态快照回放、成功仅校验通过、故障分类、可恢复标记、无内容泄露、故障确认后重试旧提示不覆盖新会话、**屏幕与灯光一致性**（录音→红/录音中，完成→绿/已保存，故障→白/异常）。

---

## 3. M4.3 验收表情、灯光与屏幕一致性（#23）—— 🚫 阻塞

**需要原装 K151**：启用表情后回放开始/再次唤醒/保存/完成/故障，记录屏幕与灯光；注入情绪灯和触摸确认录音提示持续可见且无声音；复跑 M3 长测对比丢帧/成功率/资源。本机无设备，未执行。**#23 保持 OPEN。**

---

## 4. 测试（假表情/假屏幕/假灯 + 模拟时钟）

```bash
clang++ -std=c++17 -Wall -Wextra -I main/audio \
    tests/meeting_feedback_test.cc main/audio/meeting_expression.cc \
    main/audio/meeting_status.cc main/audio/meeting_light.cc \
    main/audio/meeting_state_machine.cc -o /tmp/meeting_feedback_test
/tmp/meeting_feedback_test
```

| 用例 | 断言 |
|---|---|
| 表情循环 | 最短间隔；listening↔thinking 回绕；退出停止 |
| 长静音 | 1 小时稳定在静默表情 |
| 反复进出 | 无残留，仅调用表情接口 |
| 状态快照 | 待机/录音/保存/完成/故障文案；成功仅校验通过 |
| 故障分类 | 无卡/满/只读/拔卡/采集停止 |
| 无泄露 | 提示不含会话 ID/路径 |
| 重试 | 故障确认清屏；新会话不被旧提示覆盖 |
| 一致性 | 屏幕种类与灯光颜色对同一状态一致 |

**结果**：`ALL TESTS PASSED (3679 checks)`。

---

## 5. 固件构建结果

在干净构建目录（ESP-IDF v5.5.3 / esp32s3 / m5stack-core-s3）集成 `meeting_expression.cc`、`meeting_status.cc` 后编译：

| 项 | 结果 |
|---|---|
| 退出码 | **0** |
| error | **0** |
| 应用镜像 | **2,974,048 bytes**（较 M3 的 2,973,792 **+256 bytes**） |
| 应用分区剩余 | 171,680 bytes（**≈5.5%**） |

> 两个新组件均编译进入固件；目标板构建通过。**未上板**，实机一致性待 #23。

---

## 6. 已知限制与风险

| # | 项 | 说明 |
|---|---|---|
| 1 | **#23 实机阻塞** | 表情/灯光/屏幕一致性、长测对照未验证，Issue 保持 OPEN |
| 2 | 未接真机显示 | Presenter/Controller 驱动假实现；真机接入待实机 |
| 3 | 文案可配置 | 屏幕文案为暂定中文，可按产品调整 |
