# Wootility 協定相容層設計

本專案核心目標之一，是讓 MonsGeek FUN60 Pro 能直接透過 **[Wootility](https://wootility.io/)**（WebHID 或桌面版）進行即時設定、檢視磁軸行程與切換設定檔。

## 1. USB 裝置外觀規劃（USB Face）

參考 `Mewski/openwoot` 對 Wooting 60HE+ 的 USB 介面整理，本韌體規劃提供標準多介面複合裝置：

| Interface | 用途 | 說明 |
| --- | --- | --- |
| Interface 0 | Gamepad / XInput / Placeholder | 視設定模式提供類比手把或佔位 HID 介面 |
| Interface 1 | 鍵盤主介面 | 支援 NKRO（全鍵無衝）與 Boot 6-Key 切換 |
| Interface 2 | **Wootility 設定通道** | 64-byte HID Feature / IN / OUT 報表，負責設定檔讀寫與即時資料串流 |
| Interface 3 | 多媒體與系統控制鍵 | Consumer Control / System Control / 滑鼠模擬 |
| Interface 4 | Analog SDK 按鍵深度串流 | 供遊戲與 Wooting Analog SDK 讀取每鍵類比深度 |

- **Vendor ID**：`0x31E3`（Wooting）
- **Product ID**：對齊 **Wooting 60HE v2** 產品族（`0x1340` Xbox / `0x1341` Classic / `0x1342` NoGamepad；預設 `0x1342`，支援 USB 2.0 High-Speed 真實 **8000 Hz**）

## 2. 軟體分層實作規劃與現況

所有 Wootility 封包解析與五介面複合 USB 描述子皆置於硬體無關核心層（`firmware/src/core/wootility.c`、`firmware/src/core/usb_desc.c`），並透過主機端 `test_wootility` 完整驗證：

1. **USB 五介面複合外觀（`0x31E3:0x1342`，8000 Hz HS）**：Placeholder (`0xFF00`)、NKRO/Boot Keyboard (`bInterval=1` 125 µs)、Wootility Config Channel (`0xFF55`，Report ID 1–6 多尺寸報表 + 7B Feature Report)、Controls (IF3 多媒體與系統鍵)、Analog SDK Key States (`0xFF53`)。
2. **基礎握手與主機控制（Magic `0xD1 0xDA`）**：`Ping (0)`、`GetVersion (1)`、`EnterUpdateMode (2)`（安全退回原廠 `3151:502A` Bootloader，不擦除設定區）、`GetSerial (3)`（4 種 Selector）、`GetDeviceSettings (19)`、`Disable/EnableKeyReports (21/22)`、`Set/ResetKeyColor (30/31)`、`Enter/LeaveHostControl (32/33)`、`GamepadDetection (45/46)`。
3. **Wooting 60HE (v2) 全功能調參與效能遙測**：
   - Profile 切換（4 組）、每鍵磁軸觸發點／RT／連續 RT／死區／類比曲線讀寫
   - Tachyon Mode 開關與 1k/2k/4k/8k 回報率設定
   - DKS 4 點動態鍵程、Rappy Snappy 雙鍵深度優先、SOCD 4 模式（含 Absolute Priority）、Mod-Tap、Toggle Key 與 4 層 Fn 綁定
   - RGB 燈效設定、Flash 持久化與 64-byte Analog SDK 即時深度報表、即時 DWT 掃描延遲遙測（`GetPerfStats`）

## 3. 注意事項

- 本專案為獨立開源專案，與 Wooting 或 MonsGeek 無任何官方隸屬關係。
- Wootility 線上版本可能隨更新調整協定驗證細節；建議針對每個支援的 Wootility 版本保留對應的封包回歸測試案例（置於 `firmware/tests/test_wootility.c`）。
