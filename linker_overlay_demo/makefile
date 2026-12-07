# linker_overlay_demo (E3): SDK-style makefile. Build: gmake all   (see ../common/ex_rules.mak for the variables)
EX_NAME := linker_overlay_demo
EX_PY := $(if $(filter Windows_NT,$(OS)),python,python3)
# the synthetic payload (table + cold functions + their expected values) is generated at make-parse time into generated/ (removed by `gmake clean`)
OV_NFUNCS ?= 190
EX_GEN_OUT := $(shell $(EX_PY) gen_ov.py generated $(OV_NFUNCS) 2>&1)
$(if $(findstring gen_ov:,$(EX_GEN_OUT)),$(info $(EX_GEN_OUT)),$(error gen_ov.py failed: $(EX_GEN_OUT)))
EX_SRCS := main.c ov_gen.c
# number of overlay swaps (table / code alternate in the shared region)
OV_SWAPS ?= 8
EX_DEFINES := -DOV_SWAPS=$(OV_SWAPS)
# PSRAM_DIV=N: re-program the OSPI baud divider after the SDK opened the PSRAM (default 0 = keep the divider the driver opened with, 4)
PSRAM_DIV ?= 0
EX_DEFINES += -DPSRAM_DIV=$(PSRAM_DIV)
EX_EXTRA_LIBS = -lpmic_derby.am261x.r5f.ti-arm-clang.nortos.${ConfigName}.lib
EX_EXTRA_LIBS_NAME = pmic_derby.am261x.r5f.ti-arm-clang.nortos.${ConfigName}.lib
include ../common/ex_rules.mak
