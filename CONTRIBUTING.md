# 貢獻指南

歡迎一同完善 MonsGeek FUN60 Pro 自定義韌體！提交 Pull Request 前請遵循以下規範。

## 開發環境要求

- **C / 建置**：`cmake >= 3.25`、`ninja`、`gcc` 或 `clang`、`clang-format`
- **ARM 韌體建置（選用）**：`arm-none-eabi-gcc`、`dfu-util`
- **Python 工具鏈**：一律使用 `uv` 建立 `.venv`，切勿直接修改系統或全域 Python 環境

```bash
uv sync --dev
```

## 程式碼風格與品質檢查

送出變更前請確認以下檢查全數通過：

```bash
# 1. C 單元測試
cmake --preset host-debug
cmake --build --preset host-debug
ctest --preset host-debug --output-on-failure

# 2. C 格式檢查（若本機已安裝 clang-format）
clang-format --dry-run --Werror firmware/include/cfw/*.h firmware/src/core/*.c firmware/tests/*.c firmware/tests/*.h

# 3. Python 測試與 Lint
uv run ruff check
uv run pytest
```

## 語言與文件規範

- 程式碼符號（函式名稱、變數、巨集）使用英文。
- 註解、文件（`README.md`、`docs/`）與 Git Commit 訊息一律使用**繁體中文（台灣用語）**。
- Commit 建議採用清楚的動作前綴，例如：`feat: 實作 Wootility 版本查詢指令`、`fix: 修正 Rapid Trigger 釋放遲滯邊界`、`docs: 補充 AT32F405 時脈樹說明`。

## 授權合規提醒

本專案為 **MIT 授權**。請勿直接複製任何 GPL 授權專案（如 `libhmk`）或原廠專有二進位／反編譯原始碼至本倉庫；參考公開硬體規格與演算法概念時，應以獨立清室方式重新實作並附註測試。
