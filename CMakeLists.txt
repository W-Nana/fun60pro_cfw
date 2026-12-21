cmake_minimum_required(VERSION 3.25)

project(fun60pro_cfw
    VERSION 0.1.0
    DESCRIPTION "MonsGeek FUN60 Pro 自定義韌體（支援 Wootility 設定）"
    LANGUAGES C ASM
)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 建置選項
option(CFW_BUILD_HOST_TESTS "建置主機端原生 C 單元測試（不需要 ARM 工具鏈與 BSP）" ON)
option(CFW_BUILD_FIRMWARE "建置 AT32F405 ARM 韌體映像檔" OFF)
option(CFW_BUILD_SAFE_PROBE "建置 AT32F405 最小 Auto-Fallback 安全寫入探針映像檔（免 BSP）" OFF)
set(CFW_BOARD "fun60pro" CACHE STRING "目標鍵盤板級設定名稱（對應 boards/<name>.toml）")
set(CFW_BSP_DIR "${CMAKE_SOURCE_DIR}/vendor/AT32F402_405_Firmware_Library" CACHE PATH "Artery AT32F402_405 官方 BSP 路徑")
set(CFW_AUTO_FALLBACK_TIMEOUT_MS "0" CACHE STRING "開機自動回退 Bootloader 逾時毫秒數（0 為停用，Bring-up 建議設 30000）")

# 檢查板級設定檔是否存在
set(CFW_BOARD_TOML "${CMAKE_SOURCE_DIR}/boards/${CFW_BOARD}.toml")
if(NOT EXISTS "${CFW_BOARD_TOML}")
    message(FATAL_ERROR "找不到板級設定檔：${CFW_BOARD_TOML}")
endif()

# 產生板級標頭檔至建置目錄（優先使用 uv 虛擬環境中的工具）
set(CFW_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
set(CFW_BOARD_HEADER "${CFW_GENERATED_DIR}/cfw/board_config.h")
set(CFW_BOARD_TABLES_HEADER "${CFW_GENERATED_DIR}/cfw/board_tables.h")

find_program(UV_EXECUTABLE uv)
if(UV_EXECUTABLE)
    set(CFW_GEN_CMD ${UV_EXECUTABLE} run --project "${CMAKE_SOURCE_DIR}" fun60pro gen-board
        --board "${CFW_BOARD_TOML}"
        --output-dir "${CFW_GENERATED_DIR}"
    )
else()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(CFW_GEN_CMD ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/src/fun60pro_tools/gen_board.py"
        --board "${CFW_BOARD_TOML}"
        --output-dir "${CFW_GENERATED_DIR}"
    )
endif()

add_custom_command(
    OUTPUT "${CFW_BOARD_HEADER}" "${CFW_BOARD_TABLES_HEADER}"
    COMMAND ${CFW_GEN_CMD}
    DEPENDS
        "${CFW_BOARD_TOML}"
        "${CMAKE_SOURCE_DIR}/tools/src/fun60pro_tools/gen_board.py"
    COMMENT "正在由 boards/${CFW_BOARD}.toml 產生板級標頭檔與查找表..."
    VERBATIM
)

add_custom_target(cfw_generate_board DEPENDS "${CFW_BOARD_HEADER}" "${CFW_BOARD_TABLES_HEADER}")

if(CFW_BUILD_HOST_TESTS)
    include(CTest)
    enable_testing()
endif()

add_subdirectory(firmware)
