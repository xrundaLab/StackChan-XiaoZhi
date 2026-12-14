# 代码审查修复记录（v2 整体审查）

| 项目 | 内容 |
|---|---|
| 范围 | `01d3cb6..main` 的整体代码审查（high 级别） |
| 发现 | 10 项：7 important + 3 nit |
| 状态 | 全部修复 + 回归测试；13 套宿主机测试通过；目标板编译通过 |

---

## Important（7）

### 1. 声道数不匹配导致录音损坏/越界读 — `local_recorder.cc`
`OnPcm` 忽略 `PcmFrame::channels`，把 `frames` 直接推入按 `WavFormat` 固定声道的环形缓冲。CoreS3 分流为 2 通道（麦 + AEC 参考），WavFormat 默认单声道 → 只拷贝一半；单声道源 + 双声道格式 → 越界读。
**修复**：`OnPcm` 按声道处理：
- 一致 → 直接入队；
- 2 → 1 → 抽取麦克风声道（通道 0，偶数索引）；
- 其它不匹配 → 丢弃并计入 `frames_channel_mismatch`，绝不越界读。

### 2. 上传期间入队导致悬垂引用 — `upload_queue.cc`
`Pump` 持 `tasks_.front()` 引用跨越阻塞的 `Upload()`，返回后 `++attempts`；期间 `Enqueue` 重分配使引用失效，且无锁。
**修复**：加 `std::mutex`；`Pump` 在锁内**拷贝**队首任务，**锁外**调用传输，再按幂等键重新定位更新。上传期间入队不阻塞、不悬垂。

### 3. 首次挂载失败后无法重挂 — `storage.cc`
`Mount` 初始化 SPI 总线后，`spi_mount` 失败直接返回，未释放总线；`Unmount` 在未挂载时早退 → 重试 `spi_bus_initialize` 报 `INVALID_STATE`。无卡启动后插卡永远挂不上。
**修复**：所有挂载失败路径 `spi_bus_free` 并清 `bus_initialized_`。

### 4. 并发停止会保存两次 — `meeting_state_machine.cc`
`state_`/`session_token_` 无同步，触摸与语音任务同时 `OnEvent(kStopCommand)` 可都触发 `on_close_`。
**修复**：`OnEvent` 用 `std::recursive_mutex` 序列化；后到者看到 `kSaving` 不再关闭。

### 5. 打开未完成时停止 → 录音器悬挂 — `meeting_state_machine.cc`
`kCommandRecognizing` 收到停止/超时直接回 `kIdle` 但不关闭录音器；迟到 `kRecordingOpened` 被忽略 → 录音器后台继续采集而灯/屏显示待机。
**修复**：新增 `open_requested_`/`cancel_pending_`：取消挂起的打开时调用 `on_close_`；迟到的 `kRecordingOpened` 在 `kIdle` 再次 `on_close_` 确保停止，且不进入录音。

### 6. `Exists()` 泄漏文件描述符 — `storage.cc`
`std::fopen(...) != nullptr` 从不 `fclose`；`max_files=4`，几次检查即耗尽。
**修复**：取指针、`fclose`、返回是否非空。

### 7. `std::stoi` 抛异常导致中止 — `session_result_store.cc`
反序列化无校验，损坏行抛异常未捕获 → `std::terminate` 重启循环。
**修复**：改用 `std::strtol` + 完整校验，非法/越界返回 `false`。

---

## Nit（3）

### 8. 未同步时钟会话 ID 跨重启冲突 — `wav_writer.cc`
`U` + 进程内计数（重启归零）+ `Open` 截断 → 重启后首个录音覆盖旧 `U000000.wav`。
**修复**：未同步 ID 加入**运行期随机盐**（ESP `esp_random` / 宿主 `random_device`），大幅降低跨重启重名概率。*彻底方案需持久化计数（待实机）。*

### 9. 滑出再滑回提前触发长按 — `touch_stop_detector.cc`
`zone != target` 且 `pressed=true` 时未重置计时。
**修复**：非目标区**无论是否按下**都重置跟踪，重新进入从新计时。

### 10. 写失败帧未计数 — `local_recorder.cc`
`WriteSamples` 失败仍返回 `got` 但未计入统计，破坏守恒。
**修复**：新增 `frames_write_failed`，失败帧计入丢失。

---

## 回归测试

| 套件 | 新增覆盖 |
|---|---|
| `local_recorder_test`（38→49） | 双声道→单声道抽取、单声道源+双声道拒绝、写失败计数 |
| `meeting_mode_test`（71→83） | 跨线程并发停止只保存一次、打开中取消、滑出再滑回 |
| `upload_queue_test`（39→42） | 上传回调内重入入队无悬垂 |
| `session_result_store_test`（20→24） | 损坏/非数值/越界反序列化返回 false 不中止 |
| `wav_writer_test`（51→52） | 未同步 ID 含随机盐 |

**全部结果**：13 套 / 约 **15,170** 断言通过；目标板编译通过（exit **0**，error 0，应用镜像 **2,975,024 bytes**，分区余 ≈5.4%）。

> #3/#6 为 ESP-only 代码，宿主机不可直接测试，已由目标板编译验证并通过代码审查；真实挂载/文件描述符行为待实机（见 `REAL-DEVICE-TEST-CHECKLIST.md`）。
