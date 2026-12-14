# v2.0.0

> 版本说明占位目录。PRD 及本版本相关设计文档放在此目录下。

- **上一版本**：v0.0.6
- **本版本定位**：新功能开发（版本号 0.0.6 → 2.0.0，大版本跃迁）
- **状态**：规划中

## 文档索引

| 文档 | 说明 |
| --- | --- |
| [PROGRESS.md](PROGRESS.md) | **开发进度总览**：里程碑/组件/测试/构建/阻塞项 |
| [REAL-DEVICE-TEST-CHECKLIST.md](REAL-DEVICE-TEST-CHECKLIST.md) | **实机测试执行清单**：设备到位后按依赖顺序逐项打勾（Issue #5–#35 阻塞项） |
| [CODE-REVIEW-FIXES.md](CODE-REVIEW-FIXES.md) | **代码审查修复记录**：10 项发现（7 important + 3 nit）与回归测试 |
| [StackChan-Meeting-Agent-PRD.md](StackChan-Meeting-Agent-PRD.md) | 会议录音机器人 PRD（v0.1，2026-12-14，待技术验证） |
| [M1.1-baseline-verification.md](M1.1-baseline-verification.md) | M1.1 基线核对：上游版本、构建配置与许可（Issue #1） |
| [M1-build-guide.md](M1-build-guide.md) | M1 实机构建、烧录与验收清单 |
| [M1.2-audio-chain-audit.md](M1.2-audio-chain-audit.md) | M1.2 音频采集、唤醒与对话链路审计（Issue #2） |
| [M1.3-k151-hardware-compatibility.md](M1.3-k151-hardware-compatibility.md) | M1.3 K151 硬件接口核对与实机测试计划（Issue #3） |
| [M1.4-clean-build.md](M1.4-clean-build.md) | M1.4 复现 ESP-IDF 目标板干净构建（Issue #4） |
| [M1.5-firmware-recovery.md](M1.5-firmware-recovery.md) | M1.5 实机批次与原固件恢复路径（Issue #5，🚫 硬件阻塞） |
| [M2.1-pcm-tap.md](M2.1-pcm-tap.md) | M2.1 音频分流接口 PcmTap（Issue #7） |
| [M2.2-pcm-ring-buffer.md](M2.2-pcm-ring-buffer.md) | M2.2 有界录音队列与丢帧计数（Issue #8） |
| [M2.3-wav-writer.md](M2.3-wav-writer.md) | M2.3 可校验 WAV 写入与会话元数据（Issue #9） |
| [M2.4-M2.7-local-recording.md](M2.4-M2.7-local-recording.md) | M2.4–M2.7 本地连续录音：存储/临时文件/集成/验收（Issue #10–#13） |
| [M3-meeting-mode.md](M3-meeting-mode.md) | M3 会议模式：状态机/静默/触摸停止/状态灯/命令接入/验收（Issue #14–#20） |
| [M4-feedback.md](M4-feedback.md) | M4 表情与状态反馈：静默表情/屏幕提示/验收（Issue #21–#23） |
| [M5-tracking.md](M5-tracking.md) | M5 发言人追踪可行性：方向估算/稳定转向/双麦验证/验收（Issue #24–#27） |
| [M6-quality-stability.md](M6-quality-stability.md) | M6 音质与稳定性：远场/故障恢复/真实会议验收（Issue #28–#30，实机阻塞） |
| [M7-harness.md](M7-harness.md) | M7 Harness 对接：异步上传/幂等重试/会话关联/契约与端到端验收（Issue #31–#35） |
