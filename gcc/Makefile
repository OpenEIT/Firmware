# Open-toolchain build for the OpenEIT / Spectra ADuCM350 firmware.
#
# Needs only arm-none-eabi-gcc (Arm GNU Toolchain, newlib-nano) and make.
#   macOS:  brew install --cask gcc-arm-embedded
#   Ubuntu: apt install gcc-arm-none-eabi libnewlib-arm-none-eabi
#
#   make            -> build/openeit.elf / .hex / .bin
#   make flash      -> program with SEGGER J-Link (JLinkExe on PATH)
#   make check      -> sanity-check the image against ADuCM350 boot rules
#
# Run from this gcc/ directory.

PROJECT  := openeit
CROSS    ?= arm-none-eabi-
CC       := $(CROSS)gcc
OBJCOPY  := $(CROSS)objcopy
SIZE     := $(CROSS)size
JLINK    ?= JLinkExe
PYTHON   ?= python3

ROOT     := ..
BUILD    := build

APP_SRC  := $(ROOT)/Source/Spectra.c \
            $(ROOT)/Source/PinMux.c \
            $(ROOT)/Source/test_common.c

SDK_SRC  := $(addprefix $(ROOT)/sdk/src/, \
            startup.c system.c afe.c afe_lib.c dma.c gpio.c uart.c wdt.c)

DSP_SRC  := $(wildcard cmsis/DSP/Source/*.c)

SYS_SRC  := syscalls.c

SRC      := $(APP_SRC) $(SDK_SRC) $(DSP_SRC) $(SYS_SRC)
OBJ      := $(addprefix $(BUILD)/,$(notdir $(SRC:.c=.o)))
vpath %.c $(sort $(dir $(SRC)))

INC      := -I$(BUILD) -I$(ROOT)/Source -I$(ROOT)/sdk/inc -I$(ROOT)/sdk/inc/config \
            -Icmsis/Core/Include -Icmsis/DSP/Include -Icmsis/DSP/PrivateInclude

# Same defines as the IAR Debug configuration.
DEFS     := -DADI_SYSTEM_CLOCK_TRANSITION -DADI_DEBUG -DARM_MATH_CM3

CPU      := -mcpu=cortex-m3 -mthumb -mfloat-abi=soft
OPT      ?= -Os -g3
CFLAGS   := $(CPU) $(OPT) $(DEFS) $(INC) -std=gnu99 \
            -ffunction-sections -fdata-sections -fno-common \
            -Wall -Wno-unused-variable -Wno-unused-but-set-variable \
            -Wno-unused-function -Wno-missing-braces -Wno-pointer-sign \
            -MMD -MP

LDFLAGS  := $(CPU) -T ADuCM350.ld -nostartfiles \
            --specs=nano.specs \
            -Wl,--gc-sections -Wl,-Map=$(BUILD)/$(PROJECT).map \
            -Wl,--print-memory-usage -Wl,--no-warn-rwx-segments
LDLIBS   := -Wl,--start-group -lc_nano -lm -lgcc -Wl,--end-group

all: $(BUILD)/$(PROJECT).hex $(BUILD)/$(PROJECT).bin
	@$(SIZE) $(BUILD)/$(PROJECT).elf

$(BUILD):
	@mkdir -p $@

# Firmware git id for the "#OpenEIT fw=... git=..." status line.
# build/fw_git.h is rewritten only when the id changes, so Spectra.c rebuilds
# exactly when it needs to.
FW_GIT   := $(shell git describe --always --dirty 2>/dev/null || echo unknown)

$(BUILD)/fw_git.h: FORCE | $(BUILD)
	@echo '#define FW_GIT "$(FW_GIT)"' > $@.tmp
	@cmp -s $@.tmp $@ || cp $@.tmp $@
	@rm -f $@.tmp

$(BUILD)/Spectra.o: $(BUILD)/fw_git.h

$(BUILD)/%.o: %.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/$(PROJECT).elf: $(OBJ) ADuCM350.ld
	$(CC) $(LDFLAGS) $(OBJ) $(LDLIBS) -o $@

$(BUILD)/$(PROJECT).hex: $(BUILD)/$(PROJECT).elf
	$(OBJCOPY) -O ihex $< $@

# --gap-fill 0xFF so the unused rest of page 0 reads as erased flash.
$(BUILD)/$(PROJECT).bin: $(BUILD)/$(PROJECT).elf
	$(OBJCOPY) -O binary --gap-fill 0xFF $< $@

check: $(BUILD)/$(PROJECT).hex
	$(PYTHON) check_image.py $<

flash: $(BUILD)/$(PROJECT).hex
	"$(JLINK)" -device ADuCM350 -if SWD -speed 4000 -autoconnect 1 -CommandFile flash.jlink

clean:
	rm -rf $(BUILD)

-include $(OBJ:.o=.d)

.PHONY: all clean flash check FORCE
FORCE:
