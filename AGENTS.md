# AGENTS.md — 專案開發與硬體安全約束

本文件定義所有 AI Agent 與開發者在本專案（`fun60pro_cfw`）中**必須嚴格遵守**的約束條款。

## 1. 專案目標與實機硬體事實

- **目標裝置**：MonsGeek FUN60 Pro（RongYuan RY5088 平台 / Artery **AT32F405RCT7**，Cortex-M4F 216 MHz，256 KB Flash，102 KB SRAM）
- **實機驗證資訊（`dev_id = 2304` / `0x0900`，原廠韌體 `v309`）**：
  - 原廠正常模式 USB：`3151:502D`（USB 2.0 High-Speed 480 Mbps，3 個介面，Vendor HID Usage Page `0xFFFF`）
  - 原廠 Bootloader 模式 USB：`3151:502A`（Vendor HID Usage Page `0xFF01`）
  - AT32 ROM-DFU 最後防線 USB：`2E3C:DF11`（需硬體 BOOT0）
  - 自定義韌體現行 USB 外觀：**`31E3:1321`**（Wooting 60HE+ Classic HID Gamepad，USB 2.0 HS 480 Mbps 真實 8000 Hz，5 個 HID 介面；因 60HE v2 `31E3:134x` 具 ECDSA 硬體金鑰強制驗簽，改以 60HE+ 外觀搭載完整 V5 ARM 功能直連 Wootility 與背景服務）
- **目標功能與現行實測水準**：
  - **極致低延遲、高效能**：真實 8000 Hz USB HS 回報率（關閉無用 SOF 中斷）、按鍵級 ADC/CPU 真管線重疊掃描（實測單幀 **`181 µs / ~5,525 Hz`**，軟體後段 **`1 µs`**，全盤 61 鍵靜止 RMS **`0.871 LSB = 0.0033 mm`**，較原廠 `2304_v309` 降低約 `1.0–1.4 ms` 延遲）。
  - **完整磁軸與 Wootility V5 功能**：三層雙向溫壓補償（共模零點 + 單鍵 4s 穩態 + CH16 溫度 / CH17 VREFINT 跨度補償）、Tachyon Mode、Rapid Trigger / 連續 RT、Rappy Snappy、SOCD / Snappy Tappy（4 模式 + 壓底雙輸出）、4 點 DKS、Mod-Tap、Toggle Key、4 點 Analog Response Curve（含自訂與限幅曲線）、4 層 Fn、4 組 Default + 6 組 App-Linked Profile（支援 `0xEE` 非同步事件與 Wooting Background Service 自動切換）、49 種磁軸庫、Classic 12B 手把 + 64B Analog V2、Per-Key RGB（含待機自動熄燈）與 [Wootility](https://wootility.io/) 協定完整相容（`woot-verify` 46/46 PASS）。

---

## 2. 硬體與刷機安全鐵律（紅線，絕不可違反）

1. **嚴禁覆寫原廠 Bootloader 與 Chip-ID 標頭**
   - `0x08000000`–`0x08004FFF`（20 KB 原廠 RY Bootloader）與 `0x08005000`–`0x080051FF`（Chip-ID 標頭 `AT32F405 8KMKB`）為救磚生命線，除非使用者明確指示以 SWD／ROM-DFU 進行全片接管，否則**嚴禁覆寫**。
   - 自定義韌體一律連結於 App Slot **`0x08005200`**，大小不可超過 **`0x20600`**（保留 `0x08025800` 以上區段）。

2. **嚴禁在未確認退路前執行任何 Flash 寫入**
   - 任何刷寫動作前，必須先完成：
     1. 以唯讀 `GET_INFOR (0x8F)` 確認目標鍵盤 `dev_id`（不可只看 USB PID）。
     2. 確認本機已備齊且通過雜湊與 Chip-ID 驗證的**同型號同版本原廠韌體**（例如 `2304_v309`）。
     3. 編譯出的自定義映像檔已通過 `uv run fun60pro verify-image <bin>` 檢查（大小、Initial SP、Thumb Reset Vector）。

3. **嚴禁未經授權清除板載配置與出廠校準**
   - 實測反組譯原廠 `2304_v309` 證實：原廠 App 收到 `0x7F 55AA55AA`（`ENTER_BOOTLOADER`）時，會在重開機進入 `3151:502A` 前**主動擦除** `0x08028000`（主設定頁）與 `0x08033800`–`0x080377FF`（8 頁磁軸設定區）；而原廠 Bootloader 本身僅擦除 `0x08005000`–`0x08027FFF`，不會動到 `0x08028000` 以上區域。
   - 因此，**嚴禁未經使用者明確確認、且未先完成板載設定備份（或走 BOOT0 全片備份），就對原廠韌體發送 `0xC5 0x3A` / `0x7F 55AA55AA`**。
   - 出廠磁軸校準區 `0x08032000`–`0x080337FF` 視為**唯讀資產**，自定義韌體絕不可擦除或覆寫。

4. **所有實機測試韌體必須內建「無條件安全回退機制」**
   - 凡欲刷入實機測試的自定義韌體（特別是早期 Bring-up 階段），**必須內建自動回退保護（Auto-Fallback）或硬體開機回退鍵（按住 Esc）**：
     - 觸發回退時，韌體須主動寫入 Boot Mailbox `0x08004800 = 0x55AA55AA`（**絕不擦除任何使用者設定區**）並執行 `NVIC_SystemReset()`，自動退回原廠 `3151:502A` Bootloader。
     - 正常運行時亦須保留明確的軟體指令（`EnterUpdateMode cmd=2`）可即時跳回 `3151:502A` Bootloader。

5. **未經使用者當輪明確授權，不可對實體鍵盤執行任何寫入／刷機／改寫設定動作**
   - 唯讀偵測（`lsusb`、`hidraw` 查詢、`GET_*`、`woot-verify`、未帶 `--sweep` 之 `bench`）不影響裝置狀態；任何 `SET_*`、`ENTER_BOOTLOADER`、`--sweep`、`flash-cfw`、`flash-stock` 或 `dfu-util -D` 操作前，皆須取得使用者當輪明確授權並確認退路。

---

## 3. 技術棧與環境約束

- **韌體開發**：C11 + `CMake` + `Ninja` + Artery AT32F402_405 官方 BSP（存放於 `vendor/`，不提交至 Git）。
  - 同時支援 **Clang + LLD**（`arm-fun60pro-clang-release`，`-nostdlib` freestanding）與 **ARM GNU Toolchain**（`arm-fun60pro-release`）。
  - **重要**：ARM Clang `-nostdlib` 建置不含 `libgcc`/`compiler-rt`，C 程式碼中**嚴禁引入 64-bit 整數除法／取餘**（避免連結期找不到 `__aeabi_uldivmod` / `__aeabi_ldivmod`），熱路徑與換算公式應採 32-bit 定點 Q16 或商餘拆解。
- **Python 工具鏈**：一律使用 **`uv`** 與專案獨立 `.venv`（透過 `uv sync` / `uv run ...`），**嚴禁使用系統 base Python 或單獨執行 `pip install`**。
- **架構分層**：
  - `firmware/src/core/` 必須保持 100% 硬體無關，不可 `#include` 任何 MCU 暫存器或 BSP 標頭檔。
  - 所有板級參數集中於 `boards/*.toml`，由 `uv run fun60pro gen-board` 自動產生標頭檔。
  - 硬體相關介面（Flash、ADC、USB、RGB）採依賴注入或 HAL 邊界封裝，確保核心演算法可於主機原生編譯並由 `ctest` 驗證。

---

## 4. 授權合規與檔案納管約束

- **本專案授權**：MIT License。
- **嚴禁複製 GPL 程式碼**：參考 `peppapighs/libhmk`（GPL-3.0）時，**僅限概念與架構研究，嚴禁複製、翻譯或改寫其原始碼**。
- **嚴禁提交專有二進位檔**：原廠韌體（如 `2304_v309`）、雲端下載快取、裝置個人配置備份檔（`backups/`）與第三方官方 BSP（`vendor/AT32F402_405_Firmware_Library`）皆**不可提交至 Git 倉庫**。

---

## 5. 語言、格式與驗證要求

- **語言規範**：
  - 程式碼本體識別字使用英文。
  - 所有自然語言回覆、程式碼註解、文件（`README.md`、`docs/`）與 Git Commit 訊息一律使用**繁體中文（台灣用語）**。
- **提交前必跑驗證**：
  ```bash
  cmake --preset host-debug
  cmake --build --preset host-debug
  ctest --preset host-debug --output-on-failure
  uv run ruff check
  uv run pytest
  clang-format --dry-run --Werror \
    firmware/include/cfw/*.h firmware/src/core/*.c \
    firmware/src/main.c firmware/src/bsp/*.c firmware/src/bsp/bsp.h \
    firmware/tests/*.c firmware/tests/*.h
  ```
- **修改韌體或 BSP 原始碼時必加跑 ARM 建置與映像安全驗證**：
  ```bash
  cmake --build --preset arm-fun60pro-clang-release
  uv run fun60pro verify-image build/arm-fun60pro-clang-release/firmware/fun60pro_cfw_fun60pro.bin
  ```
- **禁止跳過檢查**：不可使用 `--no-verify` 或弱化編譯警告（`-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wdouble-promotion`）來掩蓋問題。

---

## 6. Git Commit 紀律約束

- **每步必提交（Atomic Step Commits）**：
  - 每完成一個獨立、可驗證的開發或除錯步驟（例如：新增規範、實作一個工具子命令、完成一個韌體模組、修復一個明確問題、完成一項實機驗證記錄），**必須在驗證通過後立即建立一筆獨立的 Git Commit**，不可累積大量未提交變更。
  - 若該步驟涉及多項不相關的修改，應拆分為多個乾淨的 Commit。
- **Commit 訊息格式**：
  - 一律使用**繁體中文（台灣用語）**，並採用清楚的 Conventional Commits 類型前綴（如 `feat:`、`fix:`、`docs:`、`refactor:`、`test:`、`chore:`）。
  - 內文條列說明本步變更動機、關鍵實作與驗證結果。
- **提交前檢查**：
  - 每次 `git commit` 前必須先檢查 `git status`，確認不包含 `backups/`、原廠韌體二進位檔、`vendor/` BSP 或建置暫存檔，且通過第 5 節所列全部自動化檢查。
