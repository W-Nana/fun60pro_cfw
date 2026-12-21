# ARM Cortex-M4F（Artery AT32F405）交叉編譯 Toolchain 設定檔

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

set(TOOLCHAIN_PREFIX arm-none-eabi-)

find_program(CMAKE_C_COMPILER ${TOOLCHAIN_PREFIX}gcc)
find_program(CMAKE_ASM_COMPILER ${TOOLCHAIN_PREFIX}gcc)
find_program(CMAKE_OBJCOPY ${TOOLCHAIN_PREFIX}objcopy)
find_program(CMAKE_OBJDUMP ${TOOLCHAIN_PREFIX}objdump)
find_program(CMAKE_SIZE ${TOOLCHAIN_PREFIX}size)

if(NOT CMAKE_C_COMPILER)
    message(FATAL_ERROR
        "找不到 ${TOOLCHAIN_PREFIX}gcc。請安裝 ARM GNU Toolchain（arm-none-eabi-gcc），"
        "或執行 `cmake --preset host-debug` 進行主機端核心測試。"
    )
endif()

# 交叉編譯時僅測試靜態函式庫連結，避免無 startup/syscalls 導致 try_compile 失敗
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CFW_CPU_FLAGS "-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard")
set(CMAKE_C_FLAGS_INIT "${CFW_CPU_FLAGS} -ffunction-sections -fdata-sections")
set(CMAKE_ASM_FLAGS_INIT "${CFW_CPU_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${CFW_CPU_FLAGS} -specs=nano.specs -specs=nosys.specs -Wl,--gc-sections")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
