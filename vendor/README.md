# 第三方相依套件目錄（vendor）

本目錄用於存放不直接提交進 Git 倉庫的第三方官方韌體函式庫（例如 Artery 官方 BSP），
以避免授權條款混雜並保持倉庫輕量化。

## 取得 Artery AT32F402_405 官方 BSP

在專案根目錄執行：

```bash
uv run fun60pro fetch-bsp
```

或手動下載：

```bash
git clone --depth 1 https://github.com/ArteryTek/AT32F402_405_Firmware_Library.git \
  vendor/AT32F402_405_Firmware_Library
```
