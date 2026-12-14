# M3 会议模式（状态机 · 静默 · 触摸停止 · 状态灯 · 命令接入 · 验收）

| 项目 | 内容 |
|---|---|
| Issue | #14 / #15 / #16 / #17 / #18 / #19 / #20（M3 静默会议模式） |
| 里程碑 | M3 静默会议模式（PRD v0.1 · 2026-12-14） |
| 基线提交 | `6184af3`（main，含 M2） |
| 交付 | 会议状态机 · 静默策略 · 触摸停止 · 状态灯 · 命令路由 · 验收方案 |
| 结论 | M3.1/M3.3/M3.4/M3.5/M3.6 宿主机测试通过 + 目标板编译通过；**M3.2 本地唤醒模型验证、M3.7 实机验收因无设备阻塞** |

> 一次性完成 M3 里程碑：#14/#16/#17/#18/#19 实现并测试；#15/#20 为实机验证/验收，**缺设备标记阻塞，禁止以模拟或编译代替**。

---

## 1. M3.1 会议状态机（#14）

`main/audio/meeting_state_machine.{h,cc}`：

状态：`idle → command_recognizing → recording → recognizing_while_recording → saving → done / fault`。

| 转换 | 条件 |
|---|---|
| idle→command_recognizing | 唤醒词 |
| command_recognizing→recording | 录音器打开 + 采集成功（`kRecordingOpened`） |
| recording→recognizing_while_recording | 再次唤醒 |
| recording/recognizing_while_recording→saving | 停止命令（语音/物理）→ 关闭校验 |
| saving→done | 关闭校验成功（**令牌匹配**） |
| saving→fault | 关闭/校验失败 |
| recording→fault | 采集失败 / 存储故障 |

**幂等启停**：录音中重复开始不打断；待机下停止为空操作；并发停止只保存一次。
**旧会话迟回调**：进入录音时 `session_token++`，`kSaveSucceeded/kSaveFailed` 携带令牌，不匹配则丢弃，**不误报成功**。
**命令路由**：`RouteMeetingCommand("开始录音"/"停止录音")`（容忍空白/全角空格/英文）。

---

## 2. M3.2 本地唤醒与固定命令模型（#15）—— 🚫 阻塞

**需要原装 K151 + 打包模型 + 断网**：验证「你好小智，开始录音 / 停止录音」、相似词、无效输入、识别延迟、内存与并行丢帧。本机无设备，未执行。**若 MultiNet6 不可用，需提交短时识别备选，不自动联网。**

---

## 3. M3.3 会议静默与对话隔离（#16）

`MeetingPolicy`（状态机同文件）：会议中（非 idle）**禁止普通对话上行、TTS、自动休眠、摸头、体感、自动扫视**；保留本地唤醒、麦克风与停止输入。退出（done/fault→idle）后恢复原策略。

---

## 4. M3.4 离线物理停止与防误触（#17）

`main/audio/touch_stop_detector.{h,cc}`：可配置触摸区（默认 zone 0）+ 长按阈值（默认 1500 ms）。短按、越界、抖动不触发；**每次长按只触发一次**；断网/会中识别时仍可停止；与语音停止同时触发由状态机保证只保存一次。

---

## 5. M3.5 不可覆盖的录音状态灯（#18）

`main/audio/meeting_light.{h,cc}`：`MeetingLightController` + `ILedDriver`。

| 状态 | 颜色（暂定） |
|---|---|
| idle | 灭 |
| command_recognizing | 蓝 |
| recording / recognizing_while_recording | **红** |
| saving | 黄 |
| done | **绿** |
| fault | 白 |

录音（含录音中识别）**锁定**：情绪灯/关灯/亮度请求返回 false 且不改色。打开失败→fault（白，非红）；保存失败→fault（白，非绿）。

---

## 6. M3.6 唤醒后语音启停接入（#19）

`RouteMeetingCommand` 把识别文本映射为 `kStartCommand/kStopCommand`，交给本地状态机；会议期间不进入普通对话、不向对话服务发送整场音频。端到端由状态机 + 假录音器回放验证（见测试）。

---

## 7. M3.7 实机验收（#20）—— 🚫 阻塞

**需要原装 K151**：≥20 轮语音启停（成功率/误停/延迟）、2 小时长测（穿插唤醒/无效词/重复开始/静音/休眠超时，确认不说话、灯常亮、无丢帧）、断网后继续录音 + 物理停止 + 导出校验 + 普通对话恢复。本机无设备，未执行。**#20 保持 OPEN。**

---

## 8. 测试（假录音器 / 假灯 / 模拟时钟）

```bash
clang++ -std=c++17 -Wall -Wextra -I main/audio \
    tests/meeting_mode_test.cc main/audio/meeting_state_machine.cc \
    main/audio/meeting_light.cc main/audio/touch_stop_detector.cc -o /tmp/meeting_mode_test
/tmp/meeting_mode_test
```

| 用例 | 断言 |
|---|---|
| 完整流程 | 唤醒→开始→打开→录音→再唤醒→停止→保存→完成→待机 |
| 幂等启停 | 重复开始不再打开；待机停止空操作；并发停止只保存一次 |
| 无效/超时 | 指令识别超时回待机；会中超时回录音 |
| 旧回调 | 令牌不匹配丢弃，不误报成功 |
| 故障 | 采集/存储/保存失败均进入 fault，不显示完成 |
| 策略 | 仅 idle 允许对话/TTS/休眠/摸头/体感/扫视 |
| 命令路由 | 中文/英文/全角空格/无效词 |
| 触摸停止 | 短按/越界/抖动不触发，长按只触发一次，重按再触发 |
| 状态灯 | 全状态色；录音锁定；打开/保存失败不亮红/绿 |

**结果**：`ALL TESTS PASSED (71 checks)`。

---

## 9. 固件构建结果

在干净构建目录（ESP-IDF v5.5.3 / esp32s3 / m5stack-core-s3）集成 `meeting_state_machine.cc`、`meeting_light.cc`、`touch_stop_detector.cc` 后编译：

| 项 | 结果 |
|---|---|
| 退出码 | **0** |
| error | **0** |
| 应用镜像 | **2,973,792 bytes**（较 M2 的 2,973,328 **+464 bytes**） |
| 应用分区剩余 | 171,936 bytes（**≈5.5%**） |

> 三个新组件均编译进入固件；目标板构建通过。**未上板**，实机行为待 #15/#20。

---

## 10. 已知限制与风险

| # | 项 | 说明 |
|---|---|---|
| 1 | **#15/#20 实机阻塞** | 本地唤醒模型、两小时长测、断网停止未验证，Issue 保持 OPEN |
| 2 | 命令词表 | 仅实现固定命令路由，模型识别能力待 M3.2 实机确认 |
| 3 | 灯光颜色 | 红录绿成为暂定，可配置 |
| 4 | 触摸区 | 指定区可配置，实机确认防误触 |
| 5 | 未接音频 | 状态机驱动假录音器；真实接入在 M3.6 后续/实机 |
