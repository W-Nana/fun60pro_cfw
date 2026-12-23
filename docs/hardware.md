# MonsGeek FUN60 Pro 硬體規格、記憶體配置與實機驗證紀錄

本文件整合社群公開逆向資料（以 `dot-agi/ry5088-flasher` 為起點）與本專案於實機（`dev_id = 2304`，原廠 `v309`）之反組譯及實測驗證數據。針對其他 `dev_id` 硬體變體刷機前，仍須先以唯讀方式確認接腳與 `dev_id`。

## 1. 主控晶片（MCU）

- **行銷型號**：RongYuan RY5088
- **實際晶片**：Artery **AT32F405RCT7**（ARM Cortex-M4F，含硬體 FPU，最高 216 MHz，128-bit Flash I-Cache）
- **封裝與記憶體**：LQFP64、256 KB 內部 Flash（`0x08000000`–`0x0803FFFF`，每頁 2 KB）、102 KB SRAM（`0x20000000`–`0x200197FF`）
- **外部震盪器（HEXT）**：12 MHz（PLL：`VCO = 12 × 72 = 864 MHz`，`SYSCLK = 864 / 4 = 216 MHz`，`USB = 864 / 18 = 48 MHz`；AT32F405 內建 High-Speed USB PHY 亦以 12 MHz 為基準）
- **已知 FUN60 Pro `dev_id` 變體**：`2304`、`2305`、`2464`、`2600`、`2785`（相同 USB PID 下可能對應不同硬體版本，刷機前必須先以 `GET_INFOR (0x8F)` 驗證 `dev_id`）
- **本專案實機樣本（已驗證）**：原廠模式 `VID:PID = 3151:502D`（USB 2.0 HS 480 Mbps）、`dev_id = 2304`、原廠韌體 `v309`、Bootloader `3151:502A`；自定義韌體模式 `31E3:1321`（Wooting 60HE+ Classic HID Gamepad，480 Mbps 8000 Hz）

## 2. 內部 Flash 分區配置

本專案嚴格遵守 **App Slot 模式**，不覆寫原廠 Bootloader 與出廠磁軸校準區：

| 位址範圍 | 容量 | 用途 | 本韌體存取權限 |
| --- | --- | --- | --- |
| `0x08000000`–`0x08004FFF` | 20 KB | 原廠 RY DFU Bootloader（含 `0x08004800` Boot Mailbox） | **禁止覆寫**（僅於回退時寫入 Mailbox） |
| `0x08005000`–`0x080051FF` | 512 B | Chip-ID 標頭（`AT32F405 8KMKB`） | **唯讀保留** |
| `0x08005200`–`0x080257FF` | ~129.5 KB | **本自定義韌體 App Slot**（目前 Release 映像 ~109 KB） | 編譯連結與刷寫目標 |
| `0x08025800`–`0x08027FFF` | 10 KB | 原廠預留 Patch 區 | 保留不動 |
| `0x08028000`–`0x08031FFF` | 40 KB | 使用者設定頁（本韌體雙頁 CRC32 持久化儲存在此範圍內安全槽位） | 自定義韌體讀寫管理 |
| `0x08032000`–`0x080337FF` | 6 KB | 出廠磁軸 ADC 校準資料與行程曲線表 | **唯讀參考／嚴禁擦除** |
| `0x08033800`–`0x080377FF` | 16 KB | 原廠 4 組 Profile 每鍵磁軸參數（8 頁 × 2 KB） | 注意原廠 `0x7F` 會主動擦除 |

> **重要警告（反組譯 `2304_v309` 實證）**：
> - 原廠 Bootloader（`0x08000000`–`0x08004FFF`）進入 DFU 後僅自動擦除 `0x08005000`–`0x08027FFF`（70 頁 × 2 KB），**不會**擦除 `0x08028000` 之後的任何頁面。
> - **然而**，原廠 App（`v309`）在處理軟體指令 `0x7F 55AA55AA`（`ENTER_BOOTLOADER`）時，會先硬編碼擦除 `0x08028000`（主設定頁）與 `0x08033800`–`0x080377FF`（8 頁磁軸設定區），才寫入 `0x08004800 = 0x55AA55AA` 並重開進入 `3151:502A`。因此刷機前務必先執行 `uv run fun60pro backup-config` 備份。
> - 每次連結完成後請務必使用 `uv run fun60pro verify-image <bin>` 檢查映像檔大小、Initial SP 與 Reset Vector 是否落在合法範圍內。

## 3. 類比磁軸矩陣、內建感測器與 RGB 介面（`dev_id = 2304` 實證）

- **矩陣掃描拓撲**：單一 ADC 通道（`ADC1 CH2 / PA2`，27 MHz `ADC_DIV_8`）搭配外部欄移位暫存器（`PA4` Data/Reset、`PA5` Clock、`PA6` Strobe）與 3-bit 列多工器（`PC6`/`PC7`/`PC8`），共 `14 × 6 = 84` 個掃描點，對應 60% ANSI 實體 61 鍵（跳過 23 個空位）。
- **板級電源與使能腳位（`2304_v309` 反組譯與實機 ADC 驗證）**：
  - `PA7`、`PC4`、`PC5`、`PC14`：推挽拉高（霍爾矩陣／類比開關與基準電源使能）。
  - `PF7`：推挽拉低（Active-Low 多工致能；誤拉高將導致全鍵 ADC 浮空掉壓至 ~345）。
  - `PB13`：推挽拉高（WS2812 RGB 5V MOSFET 供電開關）。
- **現行實測最佳穩壓時序與 ADC 特性**：
  - 欄供電開啟（`PA6=LOW`）穩壓 **`5.0 µs`**（1080 cycles @ 216 MHz），列多工切換穩壓 **`0.5 µs`**（108 cycles，經 Phase 2 正交掃描實證零劣化），Clock 脈寬 ~28 ns，`ADC1` 採樣週期 **`7.5 cyc`**（0.74 µs）。
  - 實機靜止霍爾基準約 **`2155–2180 / 4095`**，全盤 61 鍵平均雜訊 RMS 僅 **`0.871 LSB`（`0.0033 mm`）**；按下時 ADC 數值下降（`travel = baseline - raw`）。
  - 對照原廠 `2304_v309` 反組譯結果：原廠採 `ADC_DIV_8` + `ADC_SAMPLETIME_28_5`、逐鍵重推移位暫存器（每鍵 `5 µs + 1 µs`）並強制 8 幀滑動平均 + 2 幀 IIR 濾波。
- **AT32F405 內建溫壓感測器採樣（`bsp_keyscan_read_mcu_sensors`）**：
  - 每秒於非熱路徑採樣一次 `ADC1 CH17`（內部參考電壓 `VREFINT = 1.20 V`）與 `ADC1 CH16`（晶片溫度感測器）。
  - 採樣期間暫切 `ADC_DIV_16`（13.5 MHz）並使用 `ADC_SAMPLETIME_239_5`（`17.74 µs`，滿足官方 `>= 17.1 µs` 採樣時間規格），切通道各丟棄 1 次啞轉換，並以純 32-bit 商餘拆解換算微伏電壓與 0.1°C 溫度，異常區間（`-40..+125°C` 外或逾時）直接捨棄不污染 EMA；結束後無條件切回 `ADC_DIV_8` 與 `CH2` 並清空採樣電容。
- **逐鍵 RGB（WS2812）**：透過 `SPI2`（108 MHz APB1 / 16 = 6.75 MHz）搭配 `DMA1` 與 `PA10 (AF5)` 輸出蛇形排列之 GRB 位元串流（需先拉高 `PB13` 供電）。

## 4. 實機寫入與安全回退驗證紀錄（2026-12-21）

已於實機（`3151:502D`、`dev_id = 2304`、`v309`）完成免拆殼安全寫入回退閉環實測：

- **自定義韌體寫入與執行驗證**：透過原廠 `3151:502A` Bootloader 將 400 bytes 最小探針韌體 `fun60pro_safe_probe.bin`（含 512B Chip-ID 標頭切片共 912 bytes，校驗和 `0x00CCC5`）寫入 App Slot `0x08005200`，Bootloader 回傳 `0x55 OK` 並自動清除 Mailbox 跳轉執行。
- **Auto-Fallback 實測**：主機端觀測到 `3151:502A` 於刷完後 `0.46 s` 離線，並於 `4.08 s` 後由自定義韌體寫回 `0x08004800 = 0x55AA55AA` 復位自動重返 `3151:502A`。
- **實測關鍵刷寫參數**：
  - `3151:502A` Bootloader 串流大型映像（104 KB / 1,628 chunks）時，每塊 64B 間隔 **5 ms** 可穩定一次通過。
  - 原廠 `v309` 還原 `SET_MULTI_MAGNETISM`（`commit=1`）、`SET_KEYMATRIX (0x0A)`、`SET_FN (0x10)` 皆需約 **350 ms** Flash 落盤等待；補齊還原後逐項比對與刷機前備份 100% 零差異一致。

## 5. 完整自定義韌體早期 Bring-up 驗證紀錄（2026-12-21）

已透過 `uv run fun60pro bringup-test` 完成全自動實機閉環測試，確認 AT32F405 `OTGHS`（`CRM_OTGHSPHY_PERIPH_CLOCK` + `HEXT 12 MHz`）480 Mbps 5-IF 列舉、Wootility 通道握手、晶片 12-byte UID 讀取、`EnterUpdateMode` 軟體退回 `3151:502A` 與原廠零差異還原。關鍵排錯要點：
1. `OTGHS` 必須顯式啟用 `CRM_OTGHSPHY_PERIPH_CLOCK` 並設定 `crm_usb_phy12_clock_select(CRM_USB_PHY12_CLOCK_HEXT_DIV_1)`。
2. `Reset_Handler` 進入 `main()` 前須執行 `cpsie i` 清除 Bootloader 可能殘留的 `PRIMASK` 遮罩。
3. 實測 `dev_id = 2304` 必須拉高 `PA7`/`PB13`/`PC4`/`PC5`/`PC14` 並將 `PF7` 設為低電位。

## 6. 初期管線化與 8000 Hz 驗證紀錄（2026-12-21）

- 初期 14 欄批次管線化版本（`5.0 µs col / 1.0 µs mux`，`0xAF` 舊版 `GetPerfStats` 遙測）：實機連續掃描 6,565 幀，`avg = 250 µs`（`~4,000 Hz`），確認 `Esc / W / Space` 靜止基準 `2155–2179`、零幽靈按鍵。

## 7. Phase 0–4 極致低延遲與雙向溫壓補償實機驗證紀錄（2026-12-23）

以 `arm-fun60pro-clang-release`（Clang + LLD，`-O3` Flash I-Cache，按鍵級 ADC/CPU 真管線重疊、Dirty-Driven 報表引擎、關閉 SOF 中斷、三層雙向溫壓補償、Wooting 60HE+ Classic HID Gamepad `31E3:1321`）刷入實機驗證：

- **Wootility V5 協定端到端驗證（`uv run fun60pro woot-verify`）**：**46 / 46 項全數 PASS**（含 49 軸查詢、SensorConfig、App-Linked Profiles、DKS / Rappy / SOCD / Mod-Tap / RGB / Gamepad 與事件訂閱）。
- **實機掃描速度與耗時拆解（`uv run fun60pro bench`）**：
  - 整幀平均耗時：**`181 µs`（`~5,525 Hz` 實測掃描率）**，較初期管線版（`250 µs`）再提速 **38%**。
  - 硬體掃描 + 61 鍵按鍵級磁軸運算：**`179 µs`**；後段鍵位／手把／USB 報表：**`1 µs`**。
  - Phase 2 RAM-Only 正交掃描實證：`col = 5.0 µs` 為霍爾元件上電穩壓物理下限（縮至 `<= 3.5 µs` 會產生明顯 DC 漂移）；`mux` 由 `1.0 µs` 縮至 **`0.5 µs`** 時雜訊與漂移完全零劣化。
- **全盤 61 鍵靜止雜訊實測（`0xB5` 120 幀快照）**：
  - 全盤平均 RMS：**`0.871 LSB`（`0.0033 mm`）**，全盤靜止零誤觸。
- **雙向溫壓補償實機遙測（`0xB7`）**：
  - 實機即時讀取 AT32F405 晶片溫度 **`49.4°C`** 與供電 **`VDDA = 3312 mV`**，共模零點補償與跨度縮放係數穩定運作。
