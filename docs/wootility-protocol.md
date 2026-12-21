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
- **Product ID**：模擬 60HE+ 對應產品族（`0x1320` / `0x1321` / `0x1322`，依類比手把模式決定）

## 2. 軟體分層實作規劃

所有 Wootility 封包解析皆置於 `firmware/src/core/wootility.c`，完全不依賴 USB 硬體暫存器：

1. **階段一（骨架已就緒）**：基礎魔術字檢核、指令分派框架與主機端單元測試。
2. **階段二（裝置辨識與握手）**：實作裝置版本、序號、板型資訊、Active Profile 與設定檔讀取指令，讓 Wootility 成功進入設定畫面而不強制要求重刷原廠韌體。
3. **階段三（核心設定項目同步）**：實作觸發點、Rapid Trigger、連續 RT、鍵位映射、RGB 燈效與 Flash 寫入指令。
4. **階段四（即時監控與進階功能）**：實作感測器即時數值回報、DKS、Mod-Tap、SOCD 與類比輸出曲線。

## 3. 注意事項

- 本專案為獨立開源專案，與 Wooting 或 MonsGeek 無任何官方隸屬關係。
- Wootility 線上版本可能隨更新調整協定驗證細節；建議針對每個支援的 Wootility 版本保留對應的封包回歸測試案例（置於 `firmware/tests/test_wootility.c`）。
