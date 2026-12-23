# 參考專案與授權邊界說明

本專案在硬體分析、協定研究與演算法設計過程中參考了以下開源／社群逆向專案與官方晶片驅動庫。為維持本專案 **MIT 授權** 的清晰與合規性，特此整理各參考專案之定位與使用邊界。

| 參考專案 | 授權 | 在本專案中的參考用途 | 合規邊界 |
| --- | --- | --- | --- |
| [dot-agi/ry5088-flasher](https://github.com/dot-agi/ry5088-flasher) | MIT | RY5088 / AT32F405 硬體規格、Flash 分區、App Slot 連結腳本、FUN60 Pro `dev_id` 清單、WS2812/ADC/EFC 驅動設計與安全刷機流程 | MIT 相容；引用或借鑑程式碼時保留授權聲明 |
| [Mewski/openwoot](https://github.com/Mewski/openwoot) | MIT | Wooting 60HE+ USB 複合介面規格（USB Face）、Wootility 辨識與控制請求行為、硬體無關分層設計 | MIT 相容；原專案為 Rust，本專案以 C 重新實作 |
| [OpenMouse-Project/keyboard-protocol](https://github.com/OpenMouse-Project/keyboard-protocol) | 開源參考 | Wootility V5 ARM 協議指令編號、Protobuf 欄位結構與回應狀態碼對照查證 | 僅供公開協議結構查證，本專案以獨立 C11 實作 |
| [peppapighs/libhmk](https://github.com/peppapighs/libhmk) | **GPL-3.0** | 磁軸演算法設計概念參考（Rapid Trigger、進階按鍵狀態機、Flash 磨損均衡思路） | **嚴禁直接複製或改寫原始碼**（避免 GPL 授權傳染），僅作架構與概念研究 |
| [echtzeit-solutions/monsgeek-akko-linux](https://github.com/echtzeit-solutions/monsgeek-akko-linux) | 未標示 | Linux 端 MonsGeek/Akko HID 通訊除錯、udev 規則與原廠裝置行為驗證參考 | 僅供研究與除錯參考，不複製原始碼 |
| [noaione/rongyuan-software](https://github.com/noaione/rongyuan-software) | 未標示 | 瓏遠（RongYuan）原廠軟體裝置清單、雲端韌體識別結構研究 | 僅供裝置 ID 與規格查證 |
| [RieGan/rongyuan-kb-software](https://github.com/RieGan/rongyuan-kb-software) | 未標示 | Akko / MonsGeek 雲端驅動協定與功能對應研究 | 僅供協定查證，不收錄任何原廠二進位檔 |
| [ArteryTek/AT32F402_405_Firmware_Library](https://github.com/ArteryTek/AT32F402_405_Firmware_Library) | Artery 官方授權 | AT32F405 CMSIS、ADC/CRM/DMA/EFC/GPIO/SPI 與 USB OTGHS 官方 BSP 驅動庫 | 透過 `uv run fun60pro fetch-bsp` 下載至 `vendor/`，**不提交至 Git 版控** |
