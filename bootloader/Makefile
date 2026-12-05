# Spectra UART bootloader (ADuCM350). Run from this bootloader/ directory.
#
#   make                 -> build/spectra_bl.hex  (bootloader only, 0x0000-0x3FFF)
#   make full            -> build/spectra_full.hex (bootloader + app; builds the
#                           app with BOOTLOADER=1 in ../gcc first)
#   make flash           -> one-time install of the bootloader with a J-Link
#                           (leaves the app area alone)
#   make flash-full      -> J-Link: bootloader + app in one go
#   make upload PORT=COM5          -> build the app and send it over serial
#   make upload-rom PORT=COM5      -> V4 ROM loader (hold BOOT, tap RESET first)

CROSS    ?= arm-none-eabi-
CC       := $(CROSS)gcc
OBJCOPY  := $(CROSS)objcopy
SIZE     := $(CROSS)size
JLINK    ?= JLinkExe
PYTHON   ?= python3
PORT     ?=

BUILD    := build
APP_DIR  := ../gcc
APP_HEX  := $(APP_DIR)/build_app/openeit.hex

INC      := -I. -I../sdk/inc -I../sdk/inc/config -I$(APP_DIR)/cmsis/Core/Include
CPU      := -mcpu=cortex-m3 -mthumb -mfloat-abi=soft
CFLAGS   := $(CPU) -Os -g3 -std=gnu99 -ffreestanding -fno-common \
            -ffunction-sections -fdata-sections -fno-tree-loop-distribute-patterns \
            -Wall -Wextra -Wno-unused-parameter $(INC)
LDFLAGS  := $(CPU) -T bootloader.ld -nostartfiles -nostdlib \
            -Wl,--gc-sections -Wl,-Map=$(BUILD)/spectra_bl.map \
            -Wl,--print-memory-usage -Wl,--no-warn-rwx-segments

all: $(BUILD)/spectra_bl.hex $(BUILD)/spectra_bl.bin
	@$(SIZE) $(BUILD)/spectra_bl.elf

$(BUILD):
	@mkdir -p $@

$(BUILD)/bootloader.o: bootloader.c bl_shared.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/spectra_bl.elf: $(BUILD)/bootloader.o bootloader.ld
	$(CC) $(LDFLAGS) $(BUILD)/bootloader.o -lgcc -o $@

# Padded with 0xFF to the full 16 KB so a J-Link load also clears any old
# code left between the bootloader and the app area.
$(BUILD)/spectra_bl.hex: $(BUILD)/spectra_bl.elf
	$(OBJCOPY) -O ihex --gap-fill 0xFF --pad-to 0x4000 $< $@
	$(PYTHON) spectra_flash.py check --bootloader $@

$(BUILD)/spectra_bl.bin: $(BUILD)/spectra_bl.elf
	$(OBJCOPY) -O binary --gap-fill 0xFF --pad-to 0x4000 $< $@

app:
	$(MAKE) -C $(APP_DIR) BOOTLOADER=1

full: $(BUILD)/spectra_bl.hex app
	$(PYTHON) spectra_flash.py merge $(BUILD)/spectra_bl.hex $(APP_HEX) \
	    -o $(BUILD)/spectra_full.hex -b $(BUILD)/spectra_full.bin

flash: $(BUILD)/spectra_bl.hex $(BUILD)/spectra_bl.bin
	"$(JLINK)" -device ADuCM350 -if SWD -speed 4000 -autoconnect 1 -CommandFile flash_bl.jlink

flash-full: full
	"$(JLINK)" -device ADuCM350 -if SWD -speed 4000 -autoconnect 1 -CommandFile flash_full.jlink

upload: app
	$(PYTHON) spectra_flash.py flash $(PORT) $(APP_HEX)

upload-rom: full
	$(PYTHON) spectra_flash.py flash --rom $(PORT) $(BUILD)/spectra_full.hex

clean:
	rm -rf $(BUILD)

.PHONY: all app full flash flash-full upload upload-rom clean
