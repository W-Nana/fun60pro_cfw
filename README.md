# fun60pro_cfw

**MonsGeek FUN60 Pro（RongYuan RY5088 / Artery AT32F405）低延遲高效能自定義開源韌體**，核心目標為**壓榨極致低延遲與效能**，並提供原生 **[Wootility](https://wootility.io/)**（WebHID / 桌面版與背景服務）完整設定體驗與 Wooting 60HE+ / 60HE v2 級別磁軸進階功能。

> **目前開發與實機驗證狀態**：已完成完整磁軸引擎（含三層雙向溫壓補償）、進階鍵位狀態機、Per-Key RGB、Flash 雙頁 CRC32 持久化、Wooting 60HE+ 五介面 USB 2.0 HS 複合裝置（`31E3:1321`，8000 Hz Classic HID Gamepad）與 Wootility V5 ARM 協定相容層。於實機（`dev_id=2304`, 原廠 `v309`）已通過 **`woot-verify` 46/46 全數 PASS**、**真實全鍵掃描 `181 µs`（`~5,525 Hz`）**、**全盤 61 鍵靜止 RMS 雜訊 `0.871 LSB`（`0.0033 mm`）** 與 **原廠零差異安全回退** 閉環驗證。
>
> **安全提醒**：刷機前務必先透過 `uv run fun60pro probe` 確認手邊鍵盤 `dev_id`，並備妥同型號原廠韌體與 `backup-config` 備份檔。

## 核心設計亮點

- **極致低延遲、實測大幅領先原廠**：
  - **USB 2.0 High-Speed 真實 8000 Hz（125 µs 微幀）**回報率，關閉無用 SOF 中斷消除微幀干擾，並支援 1k / 2k / 4k / 8k 切換與 **Tachyon Mode**（極速競技模式）。
  - **按鍵級 ADC/CPU 真管線重疊掃描**：單鍵 `ADC1`（27 MHz / `7.5 cyc`）轉換與 14 欄穩壓空檔同步消化磁軸運算，搭配 Dirty-Driven 零拷貝報表引擎與 Flash 128-bit I-Cache（`-O3`），實測單幀 **`181 µs`（`~5,525 Hz`）**，其中鍵位／手把／USB 後段軟體僅 **`1 µs`**。
  - **對比原廠 `2304_v309` 實證降低約 `1.0–1.4 ms` 延遲**：原廠韌體使用逐鍵重推移位暫存器、`28.5 cyc` ADC 採樣並強制套用 8 幀滑動平均 + 2 幀 IIR（約 4.5 幀相位延遲）；本韌體以自適應大位移直通濾波達成近零相位延遲，同時保有 **`0.0033 mm`** 等級靜止精度。
- **完整 Wootility V5 ARM 生態相容（免驗證直連）**：
  - 列舉為 **Wooting 60HE+ Classic HID Gamepad（`31E3:1321`）**（說明：60HE v2 `31E3:134x` 在 Wootility 端具 ECDSA 硬體金鑰強制驗簽阻斷，採 60HE+ 外觀搭配 V5 ARM 完整能力可免驗證穩定直連 Wootility Web、桌面版與 Wooting Background Service，並回報 `v2.13.0` 避免觸發強制韌體更新提示）。
  - 完整支援 **49 種磁軸庫**（含 Lekker / Gateron Jade / GEON RAW / TTC KOM 等與自訂墊片行程）、**App-Linked Profiles**（6 組應用程式連動設定檔 + `0xEE` 非同步事件推送）、每鍵 0.01 mm 觸發點、Rapid Trigger / 連續 RT、4 點分段線性 **Analog Response Curve**（含自訂與限幅曲線）、Classic 12B 手把與 64B Analog V2。
  - 完整進階按鍵：**Rappy Snappy**（含 SOCD 協同）、**SOCD / Snappy Tappy**（Last Input / Neutral / First Input / Absolute Priority + 壓底雙輸出）、**4 點 DKS 動態鍵程**、**Mod-Tap**（釋放觸發與 Permissive Hold）、**Toggle Key**、4 層 Fn、4 組 Default + 6 組 Linked Profile、多媒體／滑鼠／系統控制鍵（IF3）與 Per-Key RGB（含待機自動熄燈）。
- **磁軸三層雙向溫壓補償**：
  - **全盤共模中位數零點追蹤**（每 250 ms 雙向 ±1 LSB 平滑補償 PCB 溫升／冷卻漂移，且對多鍵同時按壓免疫）。
  - **單鍵穩態慢追蹤**（連續 4 秒紋絲不動才微調 1 LSB，解決靠近 MCU/LDO 局部發熱偏移，手指微晃絕不誤追）。
  - **MCU 內建溫度（CH16）與 VREFINT（CH17）跨度補償**：以 AT32F405 規格合規採樣（`ADC_DIV_16` / `17.74 µs`）每秒追蹤晶片溫度與 `VDDA`，動態補償釹鐵硼熱退磁（`-0.12%/°C`）與供電電壓變動，並保留使用者壓底實測擴展極值。
- **安全不刷磚（App Slot 連結 + 雙重安全退路）**：
  - 嚴格保留原廠 `0x08000000`–`0x08004FFF` Bootloader、`0x08005000` Chip-ID 標頭與 `0x08032000` 出廠磁軸校準區；本韌體連結於 `0x08005200` App Slot。
  - 隨時可透過軟體指令（`fun60pro flash-stock --arm` / Wootility `EnterUpdateMode`）或開機按住 `Esc` 鍵直接退回原廠 `3151:502A` Bootloader。

## 專案目錄結構

```text
fun60pro_cfw/
├── boards/                 # 鍵盤板級設定檔（TOML）
├── cmake/toolchains/       # ARM Cortex-M4F 交叉編譯設定（Clang+LLD / GNU GCC）
├── docs/                   # 架構、硬體規格、Wootility 協定、實機紀錄與參考專案
├── firmware/
│   ├── include/cfw/        # 核心模組公開標頭檔
│   ├── src/core/           # 100% 硬體無關核心引擎（Hall / Keymap / RGB / Storage / Wootility / USB Desc）
│   ├── src/bsp/            # Artery AT32F405 驅動、啟動碼、freestanding 標頭與 Linker Script
│   └── tests/              # 主機端原生 C11 單元測試（ctest）
├── tools/                  # Python (uv) 開發、刷機、協議驗證與基準診斷工具鏈
└── vendor/                 # 第三方官方 BSP 下載目錄（不納入 Git 版控）
```

## 快速開始

### 1. 建立 Python 工具環境（使用 `uv`）

```bash
uv sync --dev
uv run fun60pro check-env
```

### 2. 執行主機端建置與測試（不需 ARM 工具鏈）

```bash
# C 核心函式庫與單元測試（5 套測試套件）
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-debug --output-on-failure

# Python 工具鏈測試與 Lint
uv run pytest
uv run ruff check

# C 程式碼風格檢查
clang-format --dry-run --Werror \
  firmware/include/cfw/*.h firmware/src/core/*.c \
  firmware/src/main.c firmware/src/bsp/*.c firmware/src/bsp/bsp.h \
  firmware/tests/*.c firmware/tests/*.h
```

### 3. 建置 AT32F405 ARM 韌體映像檔

本專案同時支援 **Clang + LLD**（推薦，免安裝 `arm-none-eabi-gcc` 即可編譯）與 **ARM GNU Toolchain**：

```bash
uv run fun60pro fetch-bsp

# 使用本機 Clang + LLD 建置正式 Release 韌體（推薦）
cmake --preset arm-fun60pro-clang-release
cmake --build --preset arm-fun60pro-clang-release
uv run fun60pro verify-image build/arm-fun60pro-clang-release/firmware/fun60pro_cfw_fun60pro.bin

# 或使用 arm-none-eabi-gcc 建置
cmake --preset arm-fun60pro-release
cmake --build --preset arm-fun60pro-release
uv run fun60pro verify-image build/arm-fun60pro-release/firmware/fun60pro_cfw_fun60pro.bin
```

### 4. 實機探測、備份、刷入與基準驗證 CLI

```bash
# 1) 原廠韌體狀態下：純唯讀探測與完整備份板載設定（必做）
uv run fun60pro probe
uv run fun60pro backup-config

# 2) 刷入自定義韌體至 App Slot（預設 dry-run，加上 --arm 實際刷寫）
uv run fun60pro flash-cfw \
  --stock-image backups/<stock_fw>.bin \
  --firmware-bin build/arm-fun60pro-clang-release/firmware/fun60pro_cfw_fun60pro.bin \
  --arm

# 3) 自定義韌體運行中：協議驗證、效能/雜訊/溫壓基準診斷與指令紀錄（純唯讀）
uv run fun60pro woot-verify                          # 完整 Wootility V5 協議 46 項自動化驗證
uv run fun60pro bench                                # 掃描頻率、微秒直方圖、61 鍵 RMS 雜訊與溫壓遙測
uv run fun60pro bench --crosstalk-sec 4              # 附加單鍵按壓串擾量測
uv run fun60pro bench --sweep --json-out bench.json  # RAM-Only 時序拐點掃描（不寫 Flash，自動還原）
uv run fun60pro woot-log                             # 讀取鍵盤端最近 48 筆 Wootility 指令歷史

# 4) 隨時一鍵退回原廠韌體並零差異還原板載配置
uv run fun60pro flash-stock backups/<stock_fw>.bin \
  --restore-backup backups/<backup>.json --arm
```

## 技術文件

- [AGENTS.md（開發規範與硬體安全紅線）](AGENTS.md)
- [系統架構設計與低延遲效能剖析](docs/architecture.md)
- [FUN60 Pro / AT32F405 硬體規格、記憶體配置與實機驗證紀錄](docs/hardware.md)
- [Wootility V5 協定相容層與自定義診斷指令規格](docs/wootility-protocol.md)
- [參考專案與授權邊界說明](docs/references.md)
- [貢獻指南](CONTRIBUTING.md)

## 授權條款

本專案採用 [MIT License](LICENSE)。第三方官方 BSP（Artery AT32F402_405 Firmware Library）由使用者另行下載至 `vendor/`，並遵循其原始授權條款。
