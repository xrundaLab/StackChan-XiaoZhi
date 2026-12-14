# M1 实机构建与烧录说明

| 项目 | 内容 |
|---|---|
| 里程碑 | M1 基座验证（PRD v0.1 · 2026-12-14） |
| 基准提交 | `01d3cb6`（v0.0.6）→ 本分支 M1.1 |
| 目标硬件 | M5Stack StackChan K151（ESP32-S3 / 16MB Flash / 8MB PSRAM） |
| 文档状态 | 操作指南 · **未在本机执行**（无 ESP-IDF、无实机），见「已知限制」 |

> 本文给出从零到实机跑通 M1 Gate 的完整步骤与证据记录模板。所有命令以仓库实际配置为准；未验证项在 §9 如实标注，**不得以编译成功冒充硬件验证**。

---

## 1. M1 Gate 定义

M1 通过标准（PRD §6）：

> 实机正常启动、配网、唤醒对话、表情、灯光、舵机；提交构建说明及日志。

逐项验收见 §7 清单。未全部打勾前不进入 M2。

---

## 2. 前置清单

### 2.1 硬件

| 项 | 要求 |
|---|---|
| 设备 | M5Stack StackChan K151（确认 ESP32-S3 批次） |
| 数据线 | USB-C **数据线**（非纯充电线） |
| 主机 | macOS / Linux / Windows |
| 存储 | 设备侧 microSD（M2 录音用，M1 非必需） |

### 2.2 软件

| 项 | 版本 | 说明 |
|---|---|---|
| ESP-IDF | `>=5.5.2`（5.5.x） | `main/idf_component.yml` 声明 |
| Python | 3.12（随 IDF 工具链） |  |
| Git | 任意较新版本 |  |
| 串口驱动 | CP210x / CH34x（按板载芯片） | 识别不到串口时安装 |

---

## 3. 安装 ESP-IDF 5.5.x

### 3.1 Windows

1. 下载 [ESP-IDF v5.5.x 离线安装器](https://dl.espressif.com/dl/esp-idf/)
2. 勾选 **ESP32-S3** 芯片支持，一路下一步
3. 开始菜单打开 **「ESP-IDF 5.5 CMD」**（后续命令都在该终端执行）

### 3.2 macOS / Linux

```bash
# 1) 克隆 ESP-IDF（按需替换为实际 5.5.x 版本）
git clone -b v5.5.2 --recursive https://github.com/espressif/esp-idf.git ~/esp/esp-idf
cd ~/esp/esp-idf

# 2) 只安装 esp32s3 工具链
./install.sh esp32s3

# 3) 每次新开终端需导出环境
. ./export.sh

# 4) 确认版本（记录到证据）
idf.py --version
```

> `idf.py --version` 的实际输出是 M1.1 遗留的「精确 patch 版本未锁定」项的补全证据，务必记录。

---

## 4. 获取源码

```bash
# 克隆 fork（仅向此仓库提交）
git clone https://github.com/xrundaLab/StackChan-XiaoZhi.git
cd StackChan-XiaoZhi

# 切到 M1 开发分支（PR 合入后为 main）
git checkout m1.1-baseline-verification   # 或 PR 合入后的 main
git log -1 --format='%H %s'
```

确认基线：

```bash
git rev-parse HEAD          # 期望基于 01d3cb6
grep PROJECT_VER CMakeLists.txt   # 期望 "2.0.0"
```

---

## 5. 编译

### 5.1 首次编译（源码方式）

```bash
# 首次必须设目标；CMakeLists 会硬校验 esp32s3
idf.py set-target esp32s3
idf.py fullclean
idf.py build
```

> - `set-target` 会清空 `sdkconfig` 并重新生成；**首次必须执行**。
> - 若报 `Detected IDF_TARGET = 'esp32'` 或 `CONFIG_BOARD_TYPE_M5STACK_CORE_S3 must be set`，按报错提示执行：
>   ```bash
>   rm -f sdkconfig sdkconfig.old
>   idf.py set-target esp32s3
>   idf.py reconfigure
>   ```
> - 首次编译会联网下载 `managed_components`（esp-sr、lvgl、esp_codec_dev 等），需可访问组件仓库。
> - 低配机器防 OOM：`idf.py build -- -j1`

### 5.2 发布包方式（可选）

```bash
python ./scripts/release.py m5stack-core-s3
# 产物：releases/v2.0.0_m5stack-core-s3.zip
```

> 该脚本内部执行 `set-target esp32s3` → `build` → `merge-bin`，产出 `merged-binary.bin`。

### 5.3 编译产物

| 文件 | 来源 | 烧录偏移 |
|---|---|---|
| `bootloader.bin` | `build/bootloader/` | `0x0` |
| `partition-table.bin` | `build/` | `0x8000` |
| `ota_data_initial.bin` | `build/` | `0xd000` |
| `xiaozhi.bin` | `build/`（应用） | `0x410000` |
| `model.bin` | 唤醒词模型 | `0x10000` |
| `assets.bin` | 资源包 | `0xA10000` |

分区来源：`partitions/v1/16m_stackchan.csv`（见 M1.1 文档 §4.3）。

---

## 6. 烧录

### 6.1 进入下载模式

长按复位键约 **3 秒**，直至内部指示灯亮绿色，松开。

### 6.2 源码烧录（推荐）

```bash
# 列出串口，确认设备端口
idf.py -p /dev/cu.usbmodemXXXX flash monitor
# Windows: idf.py -p COM4 flash monitor
```

> 首次烧录建议先 `idf.py -p <PORT> erase-flash` 清空旧配置。
> `monitor` 可看启动日志，`Ctrl+]` 退出。

### 6.3 发布包烧录

解压 `releases/v2.0.0_m5stack-core-s3.zip` 后，在 **ESP-IDF 5.5 CMD** 中：

```bat
esptool.py --chip esp32s3 -p COM4 -b 460800 --before default_reset --after hard_reset ^
  write_flash --flash_mode dio --flash_size 16MB --flash_freq 80m ^
  0x0 bootloader.bin ^
  0x8000 partition-table.bin ^
  0xd000 ota_data_initial.bin ^
  0x410000 xiaozhi.bin ^
  0x10000 model.bin ^
  0xA10000 assets.bin
```

---

## 7. M1 验收清单

| # | 验收项 | 通过标准 | 结果 |
|---|---|---|---|
| 1 | 正常启动 | 上电自检通过，屏幕点亮，无 panic 重启 | ☐ |
| 2 | 配网 | 首次进入 192.168.4.1 配网页，可连接 WiFi | ☐ |
| 3 | 唤醒对话 | 说「你好小智」唤醒，正常对话 | ☐ |
| 4 | 表情 | 19 种表情可切换（MCP `self.face.expression`） | ☐ |
| 5 | 灯光 | 12 颗 RGB 灯环正常 | ☐ |
| 6 | 舵机 | 双轴舵机可动，非阻塞实现无卡顿 | ☐ |
| 7 | 触摸 | 头顶 SI12T / 屏幕 FT6336 手势正常 | ☐ |
| 8 | 构建日志 | `idf.py --version` + 完整编译日志归档 | ☐ |

> 全部通过后，将证据提交到 Issue，方可申领 M2。

---

## 8. 证据记录模板

```markdown
### M1 实机验证记录
- 日期：YYYY-MM-DD
- 设备：M5Stack StackChan K151 / SN: ______
- 主机：macOS __ / Linux __ / Windows __
- 提交：<git rev-parse HEAD>
- ESP-IDF：<idf.py --version 输出>

| 验收项 | 结果 | 证据 |
|---|---|---|
| 启动 | ✅/❌ | 串口日志 / 视频 |
| 配网 | ✅/❌ | 截图 |
| 唤醒对话 | ✅/❌ | 视频 |
| 表情 | ✅/❌ | 视频 |
| 灯光 | ✅/❌ | 视频 |
| 舵机 | ✅/❌ | 视频 |
| 触摸 | ✅/❌ | 视频 |

- 已知问题：
- 失败项与阻塞：
```

> 录屏 / 截图请勿包含真实会议音频、Wi-Fi 密码、密钥等敏感信息。

---

## 9. 已知限制与风险

| # | 项 | 状态 |
|---|---|---|
| 1 | 本机未安装 ESP-IDF，本文命令**未实际执行** | 待实机验证 |
| 2 | 精确 IDF patch 版本（`>=5.5.2`）未锁定 | 实机时记录 `idf.py --version` |
| 3 | K151 批次与固件兼容性未确认 | M1 实机确认 |
| 4 | 首次联网下载 `managed_components` 可能受网络影响 | 需可访问组件仓库 |
| 5 | microSD / 持续录音未验证 | M2 范围 |

---

## 10. 常见问题排查

| 现象 | 原因 | 处理 |
|---|---|---|
| `This chip is ESP32-S3, not ESP32` | `sdkconfig` 残留 `esp32` | `rm -f sdkconfig*` → `idf.py set-target esp32s3` |
| 找不到串口 | 驱动 / 数据线问题 | 装 CP210x/CH34x 驱动，换数据线 |
| 组件下载失败 | 网络 | 配置代理 / 镜像后重试 `idf.py reconfigure` |
| 烧录后不启动 | 分区偏移或 Flash 参数错 | 用 §6.3 完整命令；先 `erase_flash` |
| 编译 OOM | 并行过高 | `idf.py build -- -j1` |
| 唤醒词不灵 | 灵敏度 | `sdkconfig.defaults` 调 `CONFIG_WAKE_WORD_SENSITIVITY_*` |

---

## 11. 原固件备份与恢复

**烧录前**建议备份原厂固件，便于回滚：

```bash
# 读取整片 16MB Flash（需先进入下载模式）
esptool.py --chip esp32s3 -p <PORT> -b 460800 read_flash 0x0 0x1000000 backup_16mb.bin

# 恢复
esptool.py --chip esp32s3 -p <PORT> -b 460800 write_flash 0x0 backup_16mb.bin
```

> 备份文件含设备凭据，**不得提交到仓库**（`.gitignore` 已忽略 `*.bin`）。
