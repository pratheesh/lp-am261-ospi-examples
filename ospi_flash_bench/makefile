# ospi_flash_bench (E1): SDK-style makefile. Build: gmake all   (see ../common/ex_rules.mak for the variables)
EX_NAME := ospi_flash_bench
EX_SRCS := main.c
# E1_ENABLE_FLASH_WRITE=1 compiles the scratch-sector erase/program + code-XIP leg (default OFF, see README)
E1_ENABLE_FLASH_WRITE ?= 0
EX_DEFINES := -DE1_ENABLE_FLASH_WRITE=$(E1_ENABLE_FLASH_WRITE)
# E1 is not ported to SDK 26.01 (main.c does not compile there), so it keeps the SDK 11.00 tools; command line and environment still override
MCU_PLUS_SDK_PATH ?= C:/ti/mcu_plus_sdk_am261x_11_00_00_29
CGT_TI_ARM_CLANG_PATH ?= C:/ti/ti-cgt-armllvm_5.1.1.LTS
SYSCFG_PATH ?= C:/ti/sysconfig_1.28.0
include ../common/ex_rules.mak
