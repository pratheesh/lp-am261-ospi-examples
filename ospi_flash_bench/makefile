# ospi_flash_bench (E1): SDK-style makefile. Build: gmake all   (see ../common/ex_rules.mak for the variables)
EX_NAME := ospi_flash_bench
EX_SRCS := main.c
# E1_ENABLE_FLASH_WRITE=1 compiles the scratch-sector erase/program + code-XIP leg (default OFF, see README)
E1_ENABLE_FLASH_WRITE ?= 0
EX_DEFINES := -DE1_ENABLE_FLASH_WRITE=$(E1_ENABLE_FLASH_WRITE)
include ../common/ex_rules.mak
