# Wootility V5 協定相容層與自定義診斷指令規格

本專案核心目標之一，是讓 MonsGeek FUN60 Pro 能直接透過 **[Wootility](https://wootility.io/)**（WebHID、桌面版與 Wooting Background Service）進行零障礙即時設定、檢視磁軸行程與應用程式連動自動切檔，同時提供純唯讀與 RAM-Only 的高效能基準診斷介面。

## 1. USB 五介面複合外觀（USB Face）

本韌體列舉為 **Wooting 60HE+ Classic HID Gamepad**（USB 2.0 High-Speed **480 Mbps**，真實 **8000 Hz** `bInterval = 1`）：

| Interface | 端點 | 用途 | 說明 |
| --- | --- | --- | --- |
| Interface 0 | `EP1 IN` (16B) | **Classic HID Gamepad** | 標準 12-byte USB HID 手把報表（左/右類比搖桿、板機與 16 鍵，支援手把角度／死區／類比映射） |
| Interface 1 | `EP2 IN` (28B) | **鍵盤主介面（NKRO / Boot）** | 支援 20-byte 全鍵無衝（NKRO）與 8-byte Boot 6-Key 自動切換（`bInterval = 1` / `125 µs`） |
| Interface 2 | `EP3 IN/OUT` (64B) | **Wootility 設定通道 (`0xFF55`)** | 7-byte Feature Request、多尺寸 Report ID 1–6 Input/Output 報表與 `0xEE` 非同步事件推送 |
| Interface 3 | `EP4 IN` (8B) | **多媒體與系統控制鍵** | Report ID 1 Consumer Control、ID 2 滑鼠 5 鍵、ID 3 System Power/Sleep |
| Interface 4 | `EP5 IN` (64B) | **Analog SDK V2 (`0xFF53`)** | 每鍵 4-byte 10-bit 歸一化按鍵深度與觸發旗標串流 |

- **Vendor ID / Product ID**：`0x31E3:0x1321`（Wooting 60HE+ Classic HID Gamepad）
- **為何採用 60HE+ (`0x1321`) 而非 60HE v2 (`0x134x`)**：
  - Wootility 針對 60HE v2 系列啟用 ECDSA 硬體私鑰強制真偽驗簽（初始化階段未通過即阻斷連線）；60HE+ 則允許免簽章直連使用全部 Wootility V5 ARM 功能與背景服務。
  - 本韌體於 `GetVersion (cmd=1)` 回報 **`v2.14.2`**，與現行 Wootility 目標版本對齊，避免彈出強制更新阻擋。

## 2. Wootility V5 ARM 協定指令空間

所有封包解析與組裝位於硬體無關核心層 [`wootility.c`](../firmware/src/core/wootility.c) 與 [`usb_desc.c`](../firmware/src/core/usb_desc.c)。

### 2.1 Feature Request 指令集（Magic `0xD1 0xDA`，官方區 `0..87`）
- **線路格式**：Feature Request 7 bytes `[0xD1, 0xDA, cmd, a0, a1, a2, a3]`；回應透過 `EP3 IN`（Report ID 1–6，尺寸 33 / 63 / 255 / 511 / 1023 / 2047 bytes）回傳 `[rid, 0xD1, 0xDA, cmd, status, len_lo, len_hi, payload...]`（成功狀態碼 `0x88`）。
- **核心與系統控制**：
  - `0 (Ping)`、`1 (GetVersion -> v2.14.2)`、`2 (EnterUpdateMode -> 寫 Mailbox 退回 3151:502A)`、`3 (GetSerial：支援 Legacy / 12B MCU UID / Protobuf)`、`19 (GetDeviceSettings)`、`21/22 (Disable/EnableKeyReports)`、`25 (SoftReset)`、`43 (ResetSettings)`、`51 (GetGlobalSettings)`、`56 (GetFlashConnected)`、`73 (GetHeartbeatStatus)`、`79 (InitStatus)`、`81 (GetHighSpeed)`。
- **Profile 與 App-Linked Profiles（4 組 Default + 6 組 Linked）**：
  - `11 (GetCurrentProfile -> [idx, ns])`、`23 (ActivateProfile)`、`38 (ReloadProfile)`、`39 (GetKbProfileBase)`、`42 (SaveKbProfile)`、`55 (GetProfileMetadata)`、`62 (GetProfileCount)`、`63 (DeleteProfile)`、`64 (CreateProfile)`、`72 (GetSaveTracker)`。
  - `76 (EventSubscription)`、`84 (SetLinkedProfile：供 Wooting Background Service 依前景程式即時覆寫，傳 `0xFF, 0xFF` 即還原手動 Default Profile)`、`85 (GetLinkedProfileId)`、`86 (GetLinkedAppCount)`、`87 (GetLinkedAppProfiles)`。
- **磁軸、軸體庫、進階按鍵、手把與 RGB**：
  - `20 (GetAnalogValues)`、`44 (SetRawScanning)`、`48 (GetKeymapLayer)`、`49 (GetPerKeyActuation)`、`52/53 (Get/SaveAkcProfile：DKS / Rappy / SOCD / Mod-Tap / Toggle)`、`54 (GetLegacyRtProfile)`、`61 (GetFullRtProfile)`。
  - `82 (GetSensorConfigProfile)`、`83 (GetSupportedSwitches：完整回報 **49 種磁軸庫**與行程參數)`。
  - `40/41 (GetGamepadMapping/Profile)`、`45/46 (Start/StopGamepadDetection)`。
  - `8 (SaveRgbProfile)`、`30/31/32/33 (Host RGB Control)`、`35/36 (GetRgbColors)`、`50 (GetRgbProfileCore)`、`57 (GetRgbLayer)`、`59 (GetRgbBins)`、`66/67/68/70/71 (Ledbar)`、`74 (GetKeyboardColors)`。

### 2.2 Output Report 寫入指令與 `0xEE` 非同步事件
- Wootility 透過 `EP3 OUT`（Report ID 1–6）寫入大型 Protobuf 設定（包含裝置設定 `0x07`、鍵位層 `0x14`、觸發點 `0x15`、RGB `0x16`、全域設定 `0x17`、RT `0x1D`、AKC 進階按鍵、手把映射、SensorConfig `0x28`、Linked App 規則 `0x2C` 等）。
- 所有修改透過 `write_seq` 序號觸發主迴圈快取重建（曲線 LUT、Profile 特徵遮罩）並合併連續寫入為單次 Flash 批次落盤；落盤完成後透過 `EP3 IN` 推送 33-byte `0xEE` Event Report（`ProfileChangedEvent` 與 `LinkedAppChangedEvent`）即時同步 Wootility UI 與背景服務。

### 2.3 本韌體自定義擴充與基準診斷指令區（`0xA0..0xB7`）
完全避開 Wootility 官方指令區（`0..88`），供 CLI 工具 `fun60pro bench` / `woot-log` / 進階調試使用：

| Cmd | 名稱 | 說明 |
| --- | --- | --- |
| `0xA0` / `0xA1` | `GET/ACTIVATE_PROFILE` | 讀寫目前手動 Default Profile (0..3) |
| `0xA2` | `SAVE_CONFIG` | 請求將設定檔持久化寫入 Flash |
| `0xA3` / `0xA4` | `GET/SET_KEY_HALL` | 讀寫單鍵觸發點、RT、連續 RT、死區與曲線 ID |
| `0xA5` / `0xA6` | `GET/SET_KEY_BINDING` | 讀寫單鍵基礎鍵碼、Fn 鍵碼與模式 |
| `0xA7` | `SET_RGB_PROFILE` | 設定目前 Profile RGB 燈效、亮度、速度與主色 |
| `0xA8` | `SET_SOCD_PAIR` | 設定 SOCD 配對與 4 種解析模式 |
| `0xA9` / `0xAA` | `GET/SET_TACHYON` | 讀寫 Tachyon Mode 極速競技模式 |
| `0xAB` / `0xAC` | `GET/SET_POLLING_RATE` | 讀寫 USB 回報率（1k/2k/4k/8k）與濾波移位參數 |
| `0xAD` | `SET_RAPPY_PAIR` | 設定 Rappy Snappy 雙鍵深度優先配對 |
| `0xAE` | `SET_DKS_SLOT` | 設定 4 點 DKS 動態鍵程槽位 |
| `0xAF` | `GET_PERF_STATS` | 回傳 23B 基礎效能統計（last/peak/avg µs、總幀數、kb_tx、polling_hz、tachyon） |
| `0xB0` | `SET_ANALOG_CURVE` | 自訂 4 點分段線性類比曲線（支援 `curves[0..3]` 與限幅／起點非零曲線） |
| `0xB1` | `SET_KEY_LAYERS` | 設定單鍵 Fn2 / Fn3 鍵碼與 DKS 槽位 |
| `0xB2` | `GET_KEY_RAW_ADC` | 讀取單鍵即時 `raw_adc`、`baseline`、`bottom`、`travel_cmm` 與 `pressed` |
| `0xB3` | `GET_CMD_LOG` | 分頁讀取鍵盤端最近 48 筆官方區指令與回應狀態（`a0=1` 清除） |
| `0xB4` | `GET_BENCH_STATS` | 讀取 56B 視窗耗時統計（min/max/avg/hw_avg/sw_avg/frames + 8 區間 µs 直方圖；`a0=1` 重置視窗與視窗 EMA） |
| `0xB5` | `GET_ALL_RAW_ADC` | 單次快照回傳全盤 61 鍵 16-bit 陣列（122B；`a0=0` raw / `1` baseline / `2` travel / `3` bottom） |
| `0xB6` | `SCAN_TIMING` | `a0=0` 讀 24B 掃描參數與 4 段 DWT 微秒拆解；`a0=1` 套用純 RAM 時序（絕不寫 Flash，`a1=a2=0` 恢復預設） |
| `0xB7` | `GET_THERMAL_INFO` | 讀取 16B 磁軸溫壓補償遙測（晶片溫度、基準溫度、VDDA、基準 VDDA、共模零點偏移、跨度千分比係數與累計週期） |

## 3. 注意事項

- 本專案為獨立開源專案，與 Wooting 或 MonsGeek 無任何官方隸屬關係。
- Wootility 線上版本可能隨更新調整協定驗證細節；本專案透過 [`firmware/tests/test_wootility.c`](../firmware/tests/test_wootility.c) 與實機端到端工具 `uv run fun60pro woot-verify` 持續維護回歸驗證。
