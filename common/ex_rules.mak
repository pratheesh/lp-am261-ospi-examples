# Shared build rules of the am261-ospi-examples (SDK-style, derived from the MCU+ SDK 11.00 AM261x example makefile).
# An example makefile sets EX_NAME, EX_SRCS (its C files), optionally EX_SYSCFG_NAME / EX_EXTRA_* / EX_SRC_DIRS (more directories holding EX_SRCS) / EX_INCS (more -I flags) / EX_DEFINES, then includes this file.
#
# The ONLY inputs of a build (override on the command line or in the environment):
#   MCU_PLUS_SDK_PATH        default C:/ti/mcu_plus_sdk_am261x_11_00_00_29
#   CGT_TI_ARM_CLANG_PATH    default C:/ti/ti-cgt-armllvm_5.1.1.LTS
#   SYSCFG_PATH              default C:/ti/sysconfig_1.28.0  (SysConfig CLI, used by the SDK's syscfg step)
# plus a GNU make 4.x on PATH and python 3 (the SDK's own mcelf image generator is a python script).

EX_COMMON_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
_EX_SDK := $(or $(MCU_PLUS_SDK_PATH),C:/ti/mcu_plus_sdk_am261x_11_00_00_29)
_EX_CGT := $(or $(CGT_TI_ARM_CLANG_PATH),C:/ti/ti-cgt-armllvm_5.1.1.LTS)
_EX_SYSCFG := $(or $(SYSCFG_PATH),C:/ti/sysconfig_1.28.0)
export MCU_PLUS_SDK_PATH := $(_EX_SDK)
SYSCFG_PATH := $(_EX_SYSCFG)

include $(MCU_PLUS_SDK_PATH)/imports.mak
include $(MCU_PLUS_SDK_PATH)/devconfig/devconfig.mak

# imports.mak points CGT_TI_ARM_CLANG_PATH at the CCS install and its MKDIR/RM at CCS's cygwin; neither is needed here.
CGT_TI_ARM_CLANG_PATH := $(_EX_CGT)
ifeq ($(OS), Windows_NT)
	PYTHON=python
	MKDIR=$(PYTHON) -c "import os,sys; os.makedirs(sys.argv[1], exist_ok=True)"
	RMDIR=$(PYTHON) -c "import shutil,sys; shutil.rmtree(sys.argv[1], ignore_errors=True)"
	RM=$(PYTHON) -c "import os,sys; [os.remove(a) for a in sys.argv[1:] if os.path.exists(a)]"
else
	PYTHON=python3
endif

CG_TOOL_ROOT=$(CGT_TI_ARM_CLANG_PATH)
CC=$(CG_TOOL_ROOT)/bin/tiarmclang
LNK=$(CG_TOOL_ROOT)/bin/tiarmclang

PROFILE?=release
ConfigName:=$(PROFILE)

OUTNAME:=$(EX_NAME).$(PROFILE).out
BOOTIMAGE_NAME_MCELF:=$(EX_NAME).$(PROFILE).mcelf
BOOTIMAGE_CORE_ID_r5fss0-0 = 0
TARGETS := $(OUTNAME) $(BOOTIMAGE_NAME_MCELF)

FILES_common := $(EX_SRCS) \
	ti_drivers_config.c \
	ti_drivers_open_close.c \
	ti_board_config.c \
	ti_board_open_close.c \
	ti_dpl_config.c \
	ti_pinmux_config.c \
	ti_power_clock_config.c \

FILES_PATH_common = . generated $(EX_SRC_DIRS)

INCLUDES_common := \
	-I${CG_TOOL_ROOT}/include/c \
	-I${MCU_PLUS_SDK_PATH}/source \
	-I$(EX_COMMON_DIR) \
	-Igenerated \
	$(EX_INCS) \

DEFINES_common := -DSOC_AM261X -DOS_NORTOS $(EX_DEFINES)

CFLAGS_common := \
	-mcpu=cortex-r5 \
	-mfloat-abi=hard \
	-mfpu=vfpv3-d16 \
	-mthumb \
	-Wall \
	-Werror \
	-g \
	-Wno-gnu-variable-sized-type-not-at-end \
	-Wno-unused-function \

CFLAGS_debug := -D_DEBUG_=1
CFLAGS_release := -Os

# the user linker command file (extra placement rules) goes after the SysConfig generated one
LNK_FILES_common = generated/linker.cmd $(wildcard linker.cmd)

LIBS_PATH_common = \
	-Wl,-i${MCU_PLUS_SDK_PATH}/source/kernel/nortos/lib \
	-Wl,-i${MCU_PLUS_SDK_PATH}/source/drivers/lib \
	-Wl,-i${MCU_PLUS_SDK_PATH}/source/board/lib \
	-Wl,-i${MCU_PLUS_SDK_PATH}/source/board/pmic/lib \
	-Wl,-i${CG_TOOL_ROOT}/lib \

LIBS_common = \
	-lnortos.am261x.r5f.ti-arm-clang.${ConfigName}.lib \
	-ldrivers.am261x.r5f.ti-arm-clang.nortos.${ConfigName}.lib \
	-lboard.am261x.r5f.ti-arm-clang.nortos.${ConfigName}.lib \
	$(EX_EXTRA_LIBS) \
	-llibc.a \
	-llibsysbm.a \

LFLAGS_common = \
	-Wl,--diag_suppress=10063 \
	-Wl,--ram_model \
	-Wl,--reread_libs \
	-Wl,--gen_xml_func_hash \

LIBS_NAME = \
	nortos.am261x.r5f.ti-arm-clang.${ConfigName}.lib \
	drivers.am261x.r5f.ti-arm-clang.nortos.${ConfigName}.lib \
	board.am261x.r5f.ti-arm-clang.nortos.${ConfigName}.lib \
	$(EX_EXTRA_LIBS_NAME) \
	libc.a \
	libsysbm.a \

LIBS_PATH_NAME = \
	${MCU_PLUS_SDK_PATH}/source/kernel/nortos/lib \
	${MCU_PLUS_SDK_PATH}/source/drivers/lib \
	${MCU_PLUS_SDK_PATH}/source/board/lib \
	${MCU_PLUS_SDK_PATH}/source/board/pmic/lib \
	${CG_TOOL_ROOT}/lib \

FILES := $(FILES_common) $(FILES_$(PROFILE))
FILES_PATH := $(FILES_PATH_common) $(FILES_PATH_$(PROFILE))
CFLAGS := $(CFLAGS_common) $(CFLAGS_$(PROFILE))
DEFINES := $(DEFINES_common) $(DEFINES_$(PROFILE))
INCLUDES := $(INCLUDES_common) $(INCLUDE_$(PROFILE))
LIBS := $(LIBS_common) $(LIBS_$(PROFILE))
LIBS_PATH := $(LIBS_PATH_common) $(LIBS_PATH_$(PROFILE))
LFLAGS := $(LFLAGS_common) $(LFLAGS_$(PROFILE))
LNK_FILES := $(LNK_FILES_common) $(LNK_FILES_$(PROFILE))

OBJDIR := obj/$(PROFILE)/
OBJS := $(FILES:%.c=%.obj)
DEPS := $(FILES:%.c=%.d)

vpath %.obj $(OBJDIR)
vpath %.c $(FILES_PATH)
vpath %.lib $(LIBS_PATH_NAME)
vpath %.a $(LIBS_PATH_NAME)

$(OBJDIR)/%.obj %.obj: %.c
	@echo  Compiling: am261x:r5fss0-0:nortos:ti-arm-clang $(OUTNAME): $<
	$(CC) -c $(CFLAGS) $(INCLUDES) $(DEFINES) -MMD -o $(OBJDIR)/$@ $<

all: $(TARGETS)

SYSCFG_GEN_FILES=generated/ti_drivers_config.c generated/ti_drivers_config.h
SYSCFG_GEN_FILES+=generated/ti_drivers_open_close.c generated/ti_drivers_open_close.h
SYSCFG_GEN_FILES+=generated/ti_dpl_config.c generated/ti_dpl_config.h
SYSCFG_GEN_FILES+=generated/ti_pinmux_config.c generated/ti_power_clock_config.c
SYSCFG_GEN_FILES+=generated/ti_board_config.c generated/ti_board_config.h
SYSCFG_GEN_FILES+=generated/ti_board_open_close.c generated/ti_board_open_close.h

$(OUTNAME): syscfg $(OBJS) $(LNK_FILES) $(LIBS_NAME)
	@echo  .
	@echo  Linking: am261x:r5fss0-0:nortos:ti-arm-clang $@ ...
	$(LNK) $(LFLAGS) $(LIBS_PATH) -Wl,-m=$(basename $@).map -o $@ $(addprefix $(OBJDIR), $(OBJS)) $(LIBS) $(LNK_FILES) -Wl,--xml_link_info=$(basename $@).lnkxml
	@echo  Linking: am261x:r5fss0-0:nortos:ti-arm-clang $@ Done !!!
	@echo  .

# multicore ELF boot image of the SDK 11.00 (what the SBL / the bench loader consume)
MCELF_IMAGE_GEN = $(MCU_PLUS_SDK_PATH)/tools/boot/multicore-elf/genimage.py
$(BOOTIMAGE_NAME_MCELF): $(OUTNAME)
	@echo  Boot MulticoreELF image: $(BOOTIMAGE_NAME_MCELF) ...
	$(PYTHON) $(MCELF_IMAGE_GEN) --core-img=$(BOOTIMAGE_CORE_ID_r5fss0-0):$(OUTNAME) --output=$(BOOTIMAGE_NAME_MCELF) --merge-segments=$(MCELF_MERGE_SEGMENTS_FLAG) --tolerance-limit=$(MCELF_MERGE_SEGMENTS_TOLERANCE_LIMIT) --ignore-context=$(MCELF_IGNORE_CONTEXT_FLAG) --xip=$(MCELF_XIP_RANGE) --xlat=$(MCELF_ADDR_TRANSLATION_PATH) --max-segment-size=$(MCELF_MAX_SEGMENT_SIZE) --otfaConfigFile=None
	@echo  Boot MulticoreELF image: $(BOOTIMAGE_NAME_MCELF) Done !!!

clean:
	@echo  Cleaning: $(OUTNAME) ...
	$(RMDIR) $(OBJDIR)
	$(RM) $(OUTNAME) $(BOOTIMAGE_NAME_MCELF) $(basename $(OUTNAME)).map $(basename $(OUTNAME)).lnkxml
	$(RMDIR) generated

scrub: clean
	$(RMDIR) obj

$(OBJS): | $(OBJDIR) generated_ready

$(OBJDIR):
	$(MKDIR) $@

.NOTPARALLEL:
.PHONY: all clean scrub syscfg generated_ready

# SysConfig generation (always re-run: cheap, and it keeps generated/ in step with example.syscfg)
syscfg: example.syscfg
	@echo Generating SysConfig files ...
	$(SYSCFG_NODE) $(SYSCFG_CLI_PATH)/dist/cli.js --product $(SYSCFG_SDKPRODUCT) --context r5fss0-0 --part AM2612 --package ZFG --output generated/ example.syscfg

generated_ready: syscfg

-include $(addprefix $(OBJDIR)/, $(DEPS))
