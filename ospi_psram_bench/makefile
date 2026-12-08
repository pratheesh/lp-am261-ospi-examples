# ospi_psram_bench (E2): SDK-style makefile. Build: gmake all   (see ../common/ex_rules.mak for the variables)
EX_NAME := ospi_psram_bench
EX_SRCS := main.c
# PSRAM_SOAK_SECONDS=N appends a soak of N seconds of PMU time: writes with the PHY off, reads through the 125 MHz PHY by INDAC queued only (default 0 = off, see README)
PSRAM_SOAK_SECONDS ?= 0
# PSRAM_DIAG=1 builds the diagnostic legs (bench1-10) instead of the shipped flow; PSRAM_PHY_LEG has no effect on the shipped flow
PSRAM_DIAG ?= 0
PSRAM_PHY_LEG ?= 0
EX_DEFINES := -DPSRAM_SOAK_SECONDS=$(PSRAM_SOAK_SECONDS) -DPSRAM_DIAG=$(PSRAM_DIAG) -DPSRAM_PHY_LEG=$(PSRAM_PHY_LEG)
# the LP-AM261 PMIC (TPS65036xx, "derby") driver
EX_EXTRA_LIBS = -lpmic_derby.am261x.r5f.ti-arm-clang.nortos.${ConfigName}.lib
EX_EXTRA_LIBS_NAME = pmic_derby.am261x.r5f.ti-arm-clang.nortos.${ConfigName}.lib
include ../common/ex_rules.mak
