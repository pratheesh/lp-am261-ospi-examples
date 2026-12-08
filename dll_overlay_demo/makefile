# dll_overlay_demo (E4): SDK-style makefile. Build: gmake all   (see ../common/ex_rules.mak for the variables)
EX_NAME := dll_overlay_demo
EX_PY := $(if $(filter Windows_NT,$(OS)),python,python3)
# The PIC DLLs are built with tiarmclang 5.1.1.LTS (with 4.0.4.LTS the checks of build_dlls.py failed in our build); the base application builds with SDK 26.01's 4.0.4.LTS via ex_rules.mak
EX_DLL_CGT := C:/ti/ti-cgt-armllvm_5.1.1.LTS
# the two DLLs are built, checked (layout-identical, only ABS32/REL32) and embedded at make-parse time into generated/ (removed by `gmake clean`)
EX_GEN_OUT := $(shell $(EX_PY) build_dlls.py generated $(EX_DLL_CGT) 2>&1)
$(if $(findstring build_dlls: A,$(EX_GEN_OUT)),$(info $(EX_GEN_OUT)),$(error build_dlls.py failed: $(EX_GEN_OUT)))
EX_SRCS := main.c dll_gen.c dload.c

EX_INCS := -Idload -Igenerated
# PSRAM_DIV=N: re-program the OSPI baud divider after the SDK opened the PSRAM (default 0 = keep the divider the driver opened with, 8)
PSRAM_DIV ?= 0
EX_DEFINES := -DPSRAM_DIV=$(PSRAM_DIV)
EX_EXTRA_LIBS = -lpmic_derby.am261x.r5f.ti-arm-clang.nortos.${ConfigName}.lib
EX_EXTRA_LIBS_NAME = pmic_derby.am261x.r5f.ti-arm-clang.nortos.${ConfigName}.lib
EX_SRC_DIRS := dload
include ../common/ex_rules.mak
