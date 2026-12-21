# MonsGeek FUN60 Pro 硬體規格與記憶體配置

本文件整理自社群公開逆向資料（以 `dot-agi/ry5088-flasher` 為主要依據），實機 Bring-up 階段仍須針對特定 `dev_id` 變體再次以邏輯分析儀／實測確認接腳與時序。

## 1. 主控晶片（MCU）

- **行銷型號**：RongYuan RY5088
- **實際晶片**：Artery **AT32F405**（ARM Cortex-M4F，含硬體 FPU，最高 216 MHz）
- **封裝與記憶體**：LQFP64、256 KB 內部 Flash（`0x08000000`–`0x0803FFFF`，每頁 2 KB）、102 KB SRAM（`0x20000000`–`0x200197FF`）
- **外部震盪器（HEXT）**：12 MHz（PLL：`VCO = 12 × 72 = 864 MHz`，`SYSCLK = 864 / 4 = 216 MHz`，`USB = 864 / 18 = 48 MHz`；AT32F405 內建 High-Speed USB PHY 亦以 12 MHz 為基準）
- **已知 FUN60 Pro `dev_id` 變體**：`2304`、`2305`、`2464`、`2600`、`2785`（相同 USB PID 下可能對應多個不同硬體版本，刷機前必須先驗證 `dev_id`）
- **本專案實機樣本（已唯讀驗證）**：`VID:PID = 3151:502D`、USB 2.0 High-Speed **480 Mbps**、`dev_id = 2304`、原廠韌體版本 `v309`（Bootloader PID `3151:502A`）

## 2. 內部 Flash 分區配置

本專案嚴格遵守 **App Slot 模式**，不覆寫原廠 Bootloader 與出廠磁軸校準區：

| 位址範圍 | 容量 | 用途 | 本韌體存取權限 |
| --- | --- | --- | --- |
| `0x08000000`–`0x08004FFF` | 20 KB | 原廠 RY DFU Bootloader | **禁止覆寫** |
| `0x08005000`–`0x080051FF` | 512 B | Chip-ID 標頭（`AT32F405 8KMKB`） | **唯讀保留** |
| `0x08005200`–`0x080257FF` | ~129.5 KB | **本自定義韌體 App Slot** | 編譯連結與刷寫目標 |
| `0x08025800`–`0x08027FFF` | 10 KB | 原廠預留 Patch 區 | 保留不動 |
| `0x08028000`–`0x08031FFF` | 40 KB | 主設定頁（`0x08028000`）、鍵位、Fn、巨集與 UserPic | 僅於自定義韌體設計後管理 |
| `0x08032000`–`0x080337FF` | 6 KB | 出廠磁軸 ADC 校準資料與行程曲線表 | **唯讀參考／嚴禁擦除** |
| `0x08033800`–`0x080377FF` | 16 KB | 原廠 4 組 Profile 每鍵磁軸參數（8 頁 × 2 KB） | 注意原廠 `0x7F` 會主動擦除 |

> **重要警告（反組譯 `2304_v309` 實證）**：
> - 原廠 Bootloader（`0x08000000`–`0x08004FFF`）進入 DFU 後僅自動擦除 `0x08005000`–`0x08027FFF`（70 頁 × 2 KB），**不會**擦除 `0x08028000` 之後的任何頁面。
> - **然而**，原廠 App（`v309`）在處理軟體指令 `0x7F 55AA55AA`（`ENTER_BOOTLOADER`）時，會先硬編碼擦除 `0x08028000`（主設定頁）與 `0x08033800`–`0x080377FF`（8 頁磁軸設定區），才寫入 `0x08004800 = 0x55AA55AA` 並重開進入 `3151:502A`。若需保留既有板載配置，必須先備份設定或改由硬體 BOOT0 進入 AT32 ROM-DFU（`2E3C:DF11`）。
> - 每次連結完成後請務必使用 `uv run fun60pro verify-image <bin>` 檢查映像檔大小、Initial SP 與 Reset Vector 是否落在合法範圍內。

## 3. 類比磁軸矩陣與 RGB 介面（`dev_id = 2304` 實機反組譯與實測驗證）

- **掃描方式**：單一 ADC 通道（`ADC1 CH2 / PA2`，27 MHz `ADC_DIV_8`）搭配外部欄移位暫存器（`PA4` Data/Reset、`PA5` Clock、`PA6` Strobe）與 3-bit 列多工器（`PC6`/`PC7`/`PC8`），共 `14 × 6 = 84` 個掃描點，對應 60% ANSI 實體 61 鍵。
- **板級電源與使能腳位（`2304_v309` 反組譯與實機 ADC 驗證）**：
  - `PA7`、`PC4`、`PC5`、`PC14`：推挽拉高（霍爾矩陣／類比開關與基準電源使能）。
  - `PF7`：推挽拉低（Active-Low 多工致能；誤拉高將導致全鍵 ADC 浮空掉壓至 ~345）。
  - `PB13`：推挽拉高（WS2812 RGB 5V MOSFET 供電開關）。
- **實測穩壓時序與 ADC 特性**：
  - 欄供電開啟（`PA6=LOW`）穩壓 `5.0 µs`（1080 cycles @ 216 MHz），列多工切換穩壓 `1.0 µs`（216 cycles），Clock 脈寬 ~28 ns。
  - 實機靜止霍爾基準約 **`2155–2180 / 4095`**，雜訊僅 **`±3–4 LSB`（< 0.1% 滿量程）**；按下時 ADC 數值下降（`travel = baseline - raw`）。
- **逐鍵 RGB（WS2812）**：透過 `SPI2`（108 MHz APB1 / 16 = 6.75 MHz）搭配 `DMA1` 與 `PA10 (AF5)` 輸出蛇形排列之 GRB 位元串流（需先拉高 `PB13` 供電）。

## 4. 實機寫入與安全回退驗證紀錄（2026-12-21）

已於實機（`3151:502D`、`dev_id = 2304`、`v309`）完成免拆殼安全寫入回退閉環實測：

- **自定義韌體寫入與執行驗證**：透過原廠 `3151:502A` Bootloader 將 400 bytes 最小探針韌體 `fun60pro_safe_probe.bin`（含 512B Chip-ID 標頭切片共 912 bytes，校驗和 `0x00CCC5`）寫入 App Slot `0x08005200`，Bootloader 回傳 `0x55 OK` 並自動清除 Mailbox 跳轉執行。
- **Auto-Fallback 實測**：主機端觀測到 `3151:502A` 於刷完後 `0.46 s` 離線（確認進入自定義程式碼），並於 `4.08 s` 後由自定義韌體透過 AT32F405 EFC 寫回 `0x08004800 = 0x55AA55AA` 復位自動重返 `3151:502A`。
- **實測關鍵時序參數**：
  - `3151:502A` Bootloader 串流大型映像（104 KB / 1,628 chunks）時，每塊 64B 間隔 **5 ms** 可穩定一次通過（2 ms 過快會觸發缺塊並由 Bootloader 2 秒看門狗自動復位重擦 70 頁）。
  - 原廠 `v309` 於 `0x08028000` 被清空後首次開機會將 Keymatrix 與 Fn 層重置為出廠預設，且 `SET_MULTI_MAGNETISM`（`commit=1`）、`SET_KEYMATRIX (0x0A)`、`SET_FN (0x10)` 皆需約 **350 ms** Flash 落盤等待；補齊還原後經唯讀逐項比對與刷機前備份 100% 零差異一致。

## 5. 完整自定義韌體實機 Bring-up 驗證紀錄（2026-12-21）

已使用 `arm-fun60pro-bringup`（內建 20 秒 SysTick 中斷級自動回退保護）透過 `uv run fun60pro bringup-test` 完成全自動實機閉環測試：

- **映像檔規格**：`fun60pro_cfw_fun60pro.bin`（19,072 bytes；含 512 B Chip-ID 標頭切片共 19,584 bytes，校驗和 `0x1DAF9E`），刷入 `0x08005200` 後 Bootloader 回傳 `0x55 OK`。
- **USB 2.0 High-Speed 列舉**：成功透過 AT32F405 `OTGHS`（`CRM_OTGHSPHY_PERIPH_CLOCK` + `HEXT 12 MHz`）以 **480 Mbps** 列舉為 Wooting 60HE+（`VID:PID = 31E3:1322`），完整呈現 **5 個 HID 介面**（產品名稱 `Wooting 60HE+ (FUN60 Pro CFW)`）。
- **Wootility 協定通道（Usage Page `0xFF55`）7 項實機握手全數 PASS**：
  - `Ping(0x5A)` → `0xA5`（`status=0x88`）
  - `GetVersion` → `v2.10.0`（`02 0a 00`）
  - `GetSerial(MCU_UID)` → 讀取到 AT32F405 12-byte 實體晶片 UID（`1d f2 31 00 00 00 68 05 05 87 10 13`）
  - `GetSerial(String)` → `A02B2401W001H00001`
  - `GetDeviceSettings` → `04 00 11 00 00 00 00`
  - `GetActiveProfile` → `0`
  - `GetKeyHall(W=16)` → `10 c8 00 96 00 32 00 32 00 0a 14 00 00`
- **安全軟體退回與原廠零差異還原**：發送 Wootility `EnterUpdateMode (cmd=2)` 後，韌體寫入 Mailbox `0x08004800 = 0x55AA55AA` 並安全重返 `3151:502A` Bootloader；隨後自動刷回原廠 `2304_v309`（104,188 bytes，校驗和 `0x88C2C6`）並寫回 575 筆板載設定，達成 **100% 零差異還原**。
- **Bring-up 關鍵排錯紀要**：
  1. AT32F405 `OTGHS` 必須顯式啟用 `CRM_OTGHSPHY_PERIPH_CLOCK`（為 `enum` 非巨集）並設定 `crm_usb_phy12_clock_select(CRM_USB_PHY12_CLOCK_HEXT_DIV_1)`。
  2. `Reset_Handler` 進入 `main()` 前須執行 `cpsie i` 清除 Bootloader 跳轉可能殘留的 `PRIMASK` 中斷遮罩。
  3. 實測 `dev_id = 2304` 必須拉高 `PA7`/`PB13`/`PC4`/`PC5`/`PC14` 並將 `PF7` 設為低電位，且滿足 `5.0 µs` 欄穩壓與 `1.0 µs` 列多工穩壓。

## 6. Wooting 60HE (v2) 低延遲高效能版實機驗證紀錄（2026-12-21）

已使用管線化重疊掃描 + `-O2` + 零除法 Q16 磁軸 + 完整 60HE v2 引擎（`31,784 B` Bring-up 映像，cks `0x3332F6`）完成實機安全閉環實測：

- **USB 2.0 HS 8000 Hz 列舉**：成功於 **480 Mbps** 列舉為 **Wooting 60HE v2 (`VID:PID = 31E3:1342`)**，5 個 HID 介面完整就緒，產品名稱 `Wooting 60HE v2 (FUN60 Pro CFW)`。
- **13 / 13 項協定與診斷握手全數 PASS**：
  - `GetVersion` → `v2.11.0` (`02 0b 00`)
  - `GetDeviceSettings` → `04 00 11 40 1f 01 ff`（8000 Hz、NoGamepad、60HE v2 全功能旗標）
  - `GetActiveProfile` → `0`、`GetTachyon` → `0`、`GetPollingRate` → `8000 Hz`（`filter_shift=1`）
  - 實機原始 ADC 讀值驗證（零幽靈按鍵）：
    - `Esc (key 0)`：`raw=2162`, `base=2166`, `travel=0.00 mm`, `pressed=False`
    - `W (key 16)`：`raw=2175`, `base=2179`, `travel=0.00 mm`, `pressed=False`
    - `Space (key 56)`：`raw=2155`, `base=2158`, `travel=0.00 mm`, `pressed=False`
- **DWT 硬體週期實機效能遙測（`GetPerfStats 0x3F`）**：
  - 連續掃描 **6,565 幀**：`avg = 250 µs`（`~4,000 Hz`）、`last = 244 µs`（`~4,100 Hz`）、`peak = 307 µs`、`kb_tx = 0`（零誤觸發）。
- **安全軟體退回與原廠還原**：發送 `EnterUpdateMode (cmd=2)` 後立即重返 `3151:502A`，自動刷回原廠 `2304_v309` 並還原 575 筆板載配置，逐項比對 **100% 零差異**。



