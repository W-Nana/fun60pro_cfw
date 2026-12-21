# fun60pro_cfw

**MonsGeek FUN60 Pro（RongYuan RY5088 / Artery AT32F405）低延遲高效能自定義開源韌體**，核心目標為**壓榨極致低延遲與效能**，並**完全對齊 Wooting 60HE (v2)** 的完整功能與 **[Wootility](https://wootility.io/)** 生態設定體驗。

> **開發狀態**：已完成核心磁軸/鍵位/RGB/持久化引擎、Wooting 60HE v2 五介面 USB 2.0 HS 描述子（`31E3:1342`，8000 Hz）與 Wootility 協定相容層，並於實機（`dev_id=2304`, `v309`）通過 **USB 2.0 High-Speed 480 Mbps 列舉**、**Wootility 協定握手**與 **原廠零差異安全回退** 閉環驗證。請勿在未確認手邊板子 `dev_id` 與備份原廠韌體及板載配置前任意刷寫實機。

## 核心設計目標

- **極致低延遲、高效能**：
  - USB 2.0 High-Speed **真實 8000 Hz（125 µs 微幀）**回報率，搭配 **Tachyon Mode**（極速競技模式，關閉高開銷燈效刷幀鎖定最低延遲）。
  - 循序欄推進 + `CFW_BOARD_COL_ROW_MASK` 僅掃 61 有效鍵 + 27 MHz ADC 7.5 週期採樣 + 零除法 Q16 磁軸引擎，全鍵掃描突破 **>10 kHz（< 100 µs）**並內建 DWT 1 µs 效能遙測。
- **完全對齊 Wooting 60HE (v2) 功能**：
  - 每鍵 0.01 mm 觸發點、Rapid Trigger / 連續 RT、4 點分段線性 **Analog Response Curve**、Wooting Analog SDK。
  - 完整進階按鍵：**Rappy Snappy**、**SOCD / Snappy Tappy**（Last Input / Neutral / First Input / Absolute Priority）、**DKS（4 觸發點動態鍵程）**、**Mod Tap**（釋放觸發與 Permissive Hold）、**Toggle Key**、4 層 Fn、4 組板載 Profile、多媒體控制鍵（IF3）與 Per-Key RGB。
- **安全不刷磚（App Slot 連結）**：保留原廠 `0x08000000`–`0x08004FFF` Bootloader 與 `0x08005000` Chip-ID 標頭，本韌體連結於 `0x08005200` App Slot，隨時可透過 DFU 還原原廠韌體。
- **硬體無關核心 + 主機端高覆蓋測試**：磁軸行程換算、Rapid Trigger、DKS、Rappy Snappy、SOCD、Wootility 協定解析與 Flash 持久化皆以純 C11 實作，透過 `ctest` 秒級驗證。

## 專案目錄結構

```text
fun60pro_cfw/
├── boards/                 # 鍵盤板級設定檔（TOML）
├── cmake/toolchains/       # ARM Cortex-M4F 交叉編譯設定
├── docs/                   # 架構、硬體規格、Wootility 協定與參考專案文件
├── firmware/
│   ├── include/cfw/        # 核心模組公開標頭檔
│   ├── src/core/           # 硬體無關核心引擎（Hall / Wootility 等）
│   ├── src/bsp/            # Artery AT32F405 驅動、啟動碼與 Linker Script
│   └── tests/              # 主機端原生 C 單元測試
├── tools/                  # Python (uv) 開發與驗證工具鏈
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
# C 核心函式庫與單元測試
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-debug --output-on-failure

# Python 工具鏈測試與風格檢查
uv run pytest
uv run ruff check
```

### 3. 建置 AT32F405 ARM 韌體映像檔

本專案同時支援 **Clang + LLD**（免安裝 `arm-none-eabi-gcc`）與 **ARM GNU Toolchain**：

```bash
uv run fun60pro fetch-bsp

# 使用本機 Clang + LLD 建置完整韌體
cmake --preset arm-fun60pro-clang-release
cmake --build --preset arm-fun60pro-clang-release
uv run fun60pro verify-image build/arm-fun60pro-clang-release/firmware/fun60pro_cfw_fun60pro.bin

# 或使用 arm-none-eabi-gcc 建置
cmake --preset arm-fun60pro-release
cmake --build --preset arm-fun60pro-release
uv run fun60pro verify-image build/arm-fun60pro-release/firmware/fun60pro_cfw_fun60pro.bin
```

### 4. 實機探測、純唯讀備份與還原

```bash
uv run fun60pro probe                                  # 純唯讀探測鍵盤 dev_id 與韌體版本
uv run fun60pro backup-config                          # 純唯讀備份所有板載配置至 backups/
uv run fun60pro restore-config backups/<file>.json --arm  # 還原配置並自動比對 0 差異
```

## 技術文件

- [AGENTS.md（開發與硬體安全約束）](AGENTS.md)
- [系統架構設計](docs/architecture.md)
- [FUN60 Pro / AT32F405 硬體規格與記憶體配置](docs/hardware.md)
- [Wootility 協定相容層設計](docs/wootility-protocol.md)
- [參考專案與授權邊界說明](docs/references.md)
- [貢獻指南](CONTRIBUTING.md)

## 授權條款

本專案採用 [MIT License](LICENSE)。第三方官方 BSP（Artery AT32F402_405 Firmware Library）由使用者另行下載至 `vendor/`，並遵循其原始授權條款。
