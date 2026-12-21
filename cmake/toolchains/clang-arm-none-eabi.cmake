# Clang + LLD 裸機 ARM Cortex-M4F（AT32F405）交叉編譯 Toolchain 設定檔
# 適用於無 libc 相依之最小 Bring-up / Safe Probe 映像檔建置

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)

find_program(CMAKE_C_COMPILER clang)
find_program(CMAKE_ASM_COMPILER clang)
find_program(CMAKE_OBJCOPY llvm-objcopy)
find_program(CMAKE_SIZE llvm-size)
find_program(CFW_LLD ld.lld)

if(NOT CMAKE_C_COMPILER OR NOT CFW_LLD)
    message(FATAL_ERROR "找不到 clang 或 ld.lld，無法使用 Clang 裸機 ARM Toolchain。")
endif()

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

set(CFW_CPU_FLAGS "--target=thumbv7em-none-eabihf -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard")
set(CMAKE_C_FLAGS_INIT "${CFW_CPU_FLAGS} -ffreestanding -fno-builtin -ffunction-sections -fdata-sections")
set(CMAKE_ASM_FLAGS_INIT "${CFW_CPU_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${CFW_CPU_FLAGS} -fuse-ld=lld -nostdlib -Wl,--gc-sections")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
