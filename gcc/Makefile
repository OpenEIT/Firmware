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
#   make BOOTLOADER=1          -> build_app/openeit.hex, linked at 0x4000 to run
#                                 under the Spectra UART bootloader
#   make BOOTLOADER=1 upload PORT=COM5   -> build and send it over serial
#   (see ../bootloader/README.md)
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
BOOTLOADER ?= 0
PORT     ?=

ifeq ($(BOOTLOADER),1)
BUILD    := build_app
LDSCRIPT := $(ROOT)/bootloader/app_0x4000.ld
else
BUILD    := build
LDSCRIPT := ADuCM350.ld
endif

APP_SRC  := $(ROOT)/Source/Spectra.c \
            $(ROOT)/Source/PinMux.c \
            $(ROOT)/Source/test_common.c \
            $(ROOT)/bootloader/bl_entry.c

SDK_SRC  := $(addprefix $(ROOT)/sdk/src/, \
            startup.c system.c afe.c afe_lib.c dma.c gpio.c uart.c wdt.c)

DSP_SRC  := $(wildcard cmsis/DSP/Source/*.c)

SYS_SRC  := syscalls.c

SRC      := $(APP_SRC) $(SDK_SRC) $(DSP_SRC) $(SYS_SRC)
OBJ      := $(addprefix $(BUILD)/,$(notdir $(SRC:.c=.o)))
vpath %.c $(sort $(dir $(SRC)))

INC      := -I$(BUILD) -I$(ROOT)/Source -I$(ROOT)/bootloader -I$(ROOT)/sdk/inc -I$(ROOT)/sdk/inc/config \
            -Icmsis/Core/Include -Icmsis/DSP/Include -Icmsis/DSP/PrivateInclude

# Same defines as the IAR Debug configuration.
DEFS     := -DADI_SYSTEM_CLOCK_TRANSITION -DADI_DEBUG -DARM_MATH_CM3 -DSPECTRA_BL_SUPPORT

CPU      := -mcpu=cortex-m3 -mthumb -mfloat-abi=soft
OPT      ?= -Os -g3
CFLAGS   := $(CPU) $(OPT) $(DEFS) $(INC) -std=gnu99 \
            -ffunction-sections -fdata-sections -fno-common \
            -Wall -Wno-unused-variable -Wno-unused-but-set-variable \
            -Wno-unused-function -Wno-missing-braces -Wno-pointer-sign \
            -MMD -MP

LDFLAGS  := $(CPU) -T $(LDSCRIPT) -nostartfiles \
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

# The drivers on the imaging path without ADI_DEBUG (fw 2.3.1+): in debug
# builds every AFE call recomputes the clock frequency as a parameter check,
# which cost about 240 us per adi_AFE_RunSequence, and each GPIO call checks its
# arguments. These drivers keep their device structures private, so mixing is
# safe. uart.c keeps ADI_DEBUG: uart.h declares debug-only types.
NODEBUG_OBJ := afe.o afe_lib.o dma.o gpio.o system.o
$(addprefix $(BUILD)/,$(NODEBUG_OBJ)): CFLAGS := $(filter-out -DADI_DEBUG,$(CFLAGS))

$(BUILD)/%.o: %.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/$(PROJECT).elf: $(OBJ) $(LDSCRIPT)
	$(CC) $(LDFLAGS) $(OBJ) $(LDLIBS) -o $@

$(BUILD)/$(PROJECT).hex: $(BUILD)/$(PROJECT).elf
	$(OBJCOPY) -O ihex $< $@

# --gap-fill 0xFF so the unused rest of page 0 reads as erased flash.
$(BUILD)/$(PROJECT).bin: $(BUILD)/$(PROJECT).elf
	$(OBJCOPY) -O binary --gap-fill 0xFF $< $@

ifeq ($(BOOTLOADER),1)
check: $(BUILD)/$(PROJECT).hex
	$(PYTHON) $(ROOT)/bootloader/spectra_flash.py check $<

flash:
	@echo "BOOTLOADER=1 images go over serial: make BOOTLOADER=1 upload PORT=COMx" && false

upload: $(BUILD)/$(PROJECT).hex
	$(PYTHON) $(ROOT)/bootloader/spectra_flash.py flash $(PORT) $<
else
check: $(BUILD)/$(PROJECT).hex
	$(PYTHON) check_image.py $<

flash: $(BUILD)/$(PROJECT).hex
	"$(JLINK)" -device ADuCM350 -if SWD -speed 4000 -autoconnect 1 -CommandFile flash.jlink

upload:
	@echo "upload needs an app built for the bootloader: make BOOTLOADER=1 upload PORT=COMx" && false
endif

clean:
	rm -rf build build_app

-include $(OBJ:.o=.d)

.PHONY: all clean flash check upload FORCE
FORCE:
