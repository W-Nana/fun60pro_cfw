# 韌體核心與目標平台建置設定

# 嚴格編譯警告旗標（所有 C 原始碼共用）
add_library(cfw_warnings INTERFACE)
target_compile_options(cfw_warnings INTERFACE
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wconversion
    -Wdouble-promotion
    -Werror=implicit-function-declaration
    -Werror=return-type
)

# 1. 硬體無關核心函式庫（可於主機原生測試，也可直接連結進 AT32F405 韌體）
if(CFW_BUILD_HOST_TESTS OR CFW_BUILD_FIRMWARE)
    add_library(cfw_core STATIC
        src/core/hall.c
        src/core/keymap.c
        src/core/rgb.c
        src/core/storage.c
        src/core/usb_desc.c
        src/core/wootility.c
    )

    add_dependencies(cfw_core cfw_generate_board)

    target_include_directories(cfw_core
        PUBLIC
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CFW_GENERATED_DIR}"
    )

    target_link_libraries(cfw_core PRIVATE cfw_warnings)
    if(CFW_BUILD_FIRMWARE)
        target_compile_options(cfw_core PRIVATE $<$<NOT:$<CONFIG:Debug>>:-O2>)
        # 實測 AT32F405 Flash 獨立 I-Code Bus + 128-bit I-Cache 遠勝 SRAM System Bus 執行，
        # 因此熱路徑原始檔保留於 Flash I-Cache 並於非 Debug 組態套用 -O3 最佳化
        set_source_files_properties(
            src/core/hall.c
            src/core/keymap.c
            PROPERTIES COMPILE_OPTIONS "$<$<NOT:$<CONFIG:Debug>>:-O3>"
        )
        if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
            target_include_directories(cfw_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/bsp/freestanding")
        endif()
    endif()
endif()

# 2. 主機端單元測試
if(CFW_BUILD_HOST_TESTS)
    add_subdirectory(tests)
endif()

# 2.5 AT32F405 最小 Auto-Fallback 安全寫入探針韌體（無外部 BSP 與 libc 相依）
if(CFW_BUILD_SAFE_PROBE)
    set(CFW_PROBE_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/src/bsp/linker/at32f405_app.ld")
    set(CFW_PROBE_ELF "fun60pro_safe_probe.elf")
    set(CFW_PROBE_BIN "${CMAKE_CURRENT_BINARY_DIR}/fun60pro_safe_probe.bin")

    add_executable(${CFW_PROBE_ELF}
        src/bsp/safe_probe.c
    )

    target_link_libraries(${CFW_PROBE_ELF} PRIVATE cfw_warnings)

    target_link_options(${CFW_PROBE_ELF} PRIVATE
        "-T${CFW_PROBE_LINKER_SCRIPT}"
        "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/fun60pro_safe_probe.map"
    )

    set_target_properties(${CFW_PROBE_ELF} PROPERTIES
        LINK_DEPENDS "${CFW_PROBE_LINKER_SCRIPT}"
    )

    add_custom_command(TARGET ${CFW_PROBE_ELF} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${CFW_PROBE_ELF}> "${CFW_PROBE_BIN}"
        COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${CFW_PROBE_ELF}>
        COMMENT "正在產生安全寫入探針二進位映像檔 ${CFW_PROBE_BIN}..."
        VERBATIM
    )
endif()

# 3. Artery AT32F405 ARM 韌體映像檔目標
if(CFW_BUILD_FIRMWARE)
    if(NOT EXISTS "${CFW_BSP_DIR}/libraries/cmsis/cm4")
        message(FATAL_ERROR
            "找不到 Artery AT32F402_405 官方 BSP：${CFW_BSP_DIR}\n"
            "請先執行 `uv run fun60pro fetch-bsp` 下載官方 BSP，或透過 -DCFW_BSP_DIR=<路徑> 指定位置。"
        )
    endif()

    set(CFW_LINKER_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/src/bsp/linker/at32f405_app.ld")
    set(CFW_ELF_TARGET "fun60pro_cfw_${CFW_BOARD}.elf")
    set(CFW_BIN_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/fun60pro_cfw_${CFW_BOARD}.bin")

    # Artery 官方 BSP 驅動與 USB OTG 裝置堆疊（單獨編譯為靜態庫以隔離第三方警告）
    add_library(at32_bsp STATIC
        "${CFW_BSP_DIR}/libraries/drivers/src/at32f402_405_adc.c"
        "${CFW_BSP_DIR}/libraries/drivers/src/at32f402_405_crm.c"
        "${CFW_BSP_DIR}/libraries/drivers/src/at32f402_405_dma.c"
        "${CFW_BSP_DIR}/libraries/drivers/src/at32f402_405_flash.c"
        "${CFW_BSP_DIR}/libraries/drivers/src/at32f402_405_gpio.c"
        "${CFW_BSP_DIR}/libraries/drivers/src/at32f402_405_misc.c"
        "${CFW_BSP_DIR}/libraries/drivers/src/at32f402_405_pwc.c"
        "${CFW_BSP_DIR}/libraries/drivers/src/at32f402_405_spi.c"
        "${CFW_BSP_DIR}/libraries/drivers/src/at32f402_405_usb.c"
        "${CFW_BSP_DIR}/middlewares/usb_drivers/src/usb_core.c"
        "${CFW_BSP_DIR}/middlewares/usb_drivers/src/usbd_core.c"
        "${CFW_BSP_DIR}/middlewares/usb_drivers/src/usbd_int.c"
        "${CFW_BSP_DIR}/middlewares/usb_drivers/src/usbd_sdr.c"
    )

    target_compile_definitions(at32_bsp PUBLIC
        AT32F405RCT7
        USE_STDPERIPH_DRIVER
        USB_OTG_HS
        USE_OTG_DEVICE_MODE
    )

    target_include_directories(at32_bsp PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/bsp"
        "${CFW_BSP_DIR}/libraries/cmsis/cm4/core_support"
        "${CFW_BSP_DIR}/libraries/cmsis/cm4/device_support"
        "${CFW_BSP_DIR}/libraries/drivers/inc"
        "${CFW_BSP_DIR}/middlewares/usb_drivers/inc"
    )

    target_compile_options(at32_bsp PRIVATE -w)

    add_executable(${CFW_ELF_TARGET}
        src/main.c
        src/bsp/startup.c
        src/bsp/bsp_system.c
        src/bsp/bsp_keyscan.c
        src/bsp/bsp_rgb.c
        src/bsp/bsp_usb.c
    )

    target_compile_definitions(${CFW_ELF_TARGET} PRIVATE
        CFW_TARGET_AT32F405=1
        CFW_AUTO_FALLBACK_TIMEOUT_MS=${CFW_AUTO_FALLBACK_TIMEOUT_MS}UL
    )
    set_source_files_properties(
        src/bsp/bsp_keyscan.c
        src/main.c
        PROPERTIES COMPILE_OPTIONS "$<$<NOT:$<CONFIG:Debug>>:-O3>"
    )

    target_include_directories(${CFW_ELF_TARGET} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
        target_include_directories(${CFW_ELF_TARGET} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/src/bsp/freestanding"
        )
    endif()

    target_link_libraries(${CFW_ELF_TARGET} PRIVATE
        cfw_core
        at32_bsp
        cfw_warnings
    )
    target_compile_options(${CFW_ELF_TARGET} PRIVATE $<$<NOT:$<CONFIG:Debug>>:-O2>)

    target_link_options(${CFW_ELF_TARGET} PRIVATE
        "-T${CFW_LINKER_SCRIPT}"
        "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/fun60pro_cfw_${CFW_BOARD}.map"
    )

    set_target_properties(${CFW_ELF_TARGET} PROPERTIES
        LINK_DEPENDS "${CFW_LINKER_SCRIPT}"
    )

    # 建置完成後輸出 .bin 並顯示記憶體使用量
    add_custom_command(TARGET ${CFW_ELF_TARGET} POST_BUILD
        COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:${CFW_ELF_TARGET}> "${CFW_BIN_OUTPUT}"
        COMMAND ${CMAKE_SIZE} $<TARGET_FILE:${CFW_ELF_TARGET}>
        COMMENT "正在產生二進位韌體映像檔 ${CFW_BIN_OUTPUT}..."
        VERBATIM
    )
endif()
