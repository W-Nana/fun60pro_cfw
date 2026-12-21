# 系統架構設計

本專案採用嚴格分層架構，將**硬體無關的核心邏輯**與**Artery AT32F405 硬體相依層**完全隔離，核心設計以**極致低延遲、高效能**與**完全對齊 Wooting 60HE (v2)** 為最高準則。

## 效能與延遲預算（216 MHz Cortex-M4F + USB 2.0 HS）

- **USB 回報率**：真實 **8000 Hz**（USB 2.0 High-Speed `bInterval = 1` = 125 µs 微幀），支援 1k / 2k / 4k / 8k 切換與 **Tachyon Mode**。
- **全鍵掃描目標**：**< 100 µs（> 10 kHz 真實全矩陣掃描率）**：
  - 循序推進欄計數器（全幀僅 1 次 Reset + 14 次單步 Clock）
  - 依 `CFW_BOARD_COL_ROW_MASK[14]` 跳過 23 個無鍵空位，僅採樣 61 顆有效磁軸
  - ADC1 @ 27 MHz（`ADC_DIV_8`，符合 AT32F405 28 MHz 規格上限）+ `ADC_SAMPLETIME_7_5`（0.74 µs/鍵）
  - 零除法 Q16 定點磁軸換算與查表式 WS2812 編碼
  - DWT `CYCCNT` 1 µs 週期計數器即時追蹤每幀掃描耗時與峰值延遲

## 分層架構總覽

```text
+-------------------------------------------------------------------+
|                   主機設定端：Wootility (WebHID)                   |
+-------------------------------------------------------------------+
                                 | USB 2.0 HS 8000 Hz (5-IF HID)
+--------------------------------v----------------------------------+
|                  協定與應用層（firmware/src/core）                  |
|  - Wootility 60HE v2 HID 協定與效能遙測 (wootility.c)              |
|  - 60HE v2 進階按鍵引擎：4 層 Fn / DKS / Rappy Snappy /            |
|    SOCD (4 模式) / Mod-Tap / Toggle / Consumer (keymap.c)          |
|  - 零除法 Q16 磁軸、低延遲濾波、Rapid Trigger 與 Analog Curve (hall.c) |
|  - RGB 燈效、Tachyon 覆寫與 Flash CRC32 持久化 (rgb.c, storage.c)   |
+-------------------------------------------------------------------+
                                 | 抽象介面（firmware/include/cfw/*.h）
+--------------------------------v----------------------------------+
|               硬體抽象與 BSP 層（firmware/src/bsp）                 |
|  - AT32F405 216 MHz 時脈樹 + DWT 1 µs 週期計數器 + SysTick         |
|  - USB OTGHS 480 Mbps 8 kHz（Boot/NKRO 自動切換 + IF3 Controls）    |
|  - ADC1 27 MHz 循序欄推進跳空極速掃描                               |
|  - SPI2 + DMA1 WS2812 RGB 非阻塞輸出                                |
|  - EFC 內部 Flash 讀寫與安全紅線保護                                |
+-------------------------------------------------------------------+
```

## 模組邊界原則

1. **`firmware/src/core/` 不可包含任何 BSP 或暫存器標頭檔**
   所有演算法、狀態機、封包解析必須能在 Linux x86_64/arm64 主機端直接編譯並通過 `ctest`。
2. **板級差異集中於 `boards/*.toml`**
   透過 `uv run fun60pro gen-board` 自動產生建置期標頭 `cfw/board_config.h`，避免原始碼中散落硬編碼常數。
3. **硬體操作全面使用介面注入**
   例如 `cfw_flash_ops_t` 允許在主機端以記憶體緩衝區測試設定檔讀寫、CRC 檢核與掉電容錯。

## 開發里程碑規劃

| 階段 | 目標 | 驗證方式 |
| --- | --- | --- |
| M0（已完成） | Git 倉庫、CMake/Ninja、uv 工具鏈、CI、核心骨架與文件 | Host CTest + Pytest + CI 全綠 |
| M1 | AT32F405 最小 Bring-up（時脈、VTOR、USB 列舉、安全映像驗證） | 實機列舉 USB + `verify-image` 通過 |
| M2 | ADC 磁軸矩陣掃描、校準與 Rapid Trigger 實機鍵盤輸入 | 鍵盤可正常打字與 1kHz/8kHz 回報 |
| M3 | Wootility 裝置辨識、設定檔讀寫與即時間距監控 | Wootility 成功連線並調整觸發點／RT |
| M4 | WS2812 RGB 燈效、進階按鍵（DKS/SOCD/Mod-Tap）與 Flash 持久化 | 斷電重插後設定完整保留 |
