# 貢獻指南

歡迎一同完善 MonsGeek FUN60 Pro 自定義韌體！提交 Pull Request 前請遵循以下規範。

## 開發環境要求

- **C / 建置**：`cmake >= 3.25`、`ninja`、`gcc` 或 `clang`、`clang-format`
- **ARM 韌體建置（選用，擇一即可）**：
  - **推薦**：`clang` + `ld.lld`（搭配 `arm-fun60pro-clang-release` preset，並需 `arm-none-eabi-objcopy` / `llvm-objcopy`）
  - **傳統 GNU**：`arm-none-eabi-gcc`（搭配 `arm-fun60pro-release` preset）
  - 最後防線救磚：`dfu-util`（AT32 ROM-DFU 用）
- **Python 工具鏈**：一律使用 `uv` 建立 `.venv`，切勿直接修改系統或全域 Python 環境

```bash
uv sync --dev
uv run fun60pro check-env
```

## 程式碼風格與品質檢查

送出變更前請確認以下檢查全數通過：

```bash
# 1. 主機端 C11 單元測試
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-debug --output-on-failure

# 2. C 程式碼格式檢查
clang-format --dry-run --Werror \
  firmware/include/cfw/*.h firmware/src/core/*.c \
  firmware/src/main.c firmware/src/bsp/*.c firmware/src/bsp/bsp.h \
  firmware/tests/*.c firmware/tests/*.h

# 3. Python 測試與 Lint
uv run ruff check
uv run pytest

# 4. 若修改了韌體或 BSP：驗證 ARM 交叉編譯（無 64-bit 軟除法與警告）與 App Slot 安全檢查
cmake --build --preset arm-fun60pro-clang-release
uv run fun60pro verify-image build/arm-fun60pro-clang-release/firmware/fun60pro_cfw_fun60pro.bin
```

## 語言與文件規範

- 程式碼符號（函式名稱、變數、巨集）使用英文。
- 註解、文件（`README.md`、`AGENTS.md`、`docs/`）與 Git Commit 訊息一律使用**繁體中文（台灣用語）**。
- Commit 採用 Conventional Commits 前綴，例如：`feat: 實作磁軸雙向溫壓補償`、`fix: 修正自訂類比曲線尾點覆寫`、`docs: 更新實機基準與協定文件`。
- 詳見 [`AGENTS.md`](AGENTS.md) 中的硬體安全紅線與提交紀律。

## 授權合規提醒

本專案為 **MIT 授權**。請勿直接複製任何 GPL 授權專案（如 `libhmk`）或原廠專有二進位／反編譯原始碼至本倉庫；參考公開硬體規格與演算法概念時，應以獨立清室方式重新實作並附註測試。
