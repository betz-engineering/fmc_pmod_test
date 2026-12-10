BUILD_DIR?=build
include $(BUILD_DIR)/software/include/generated/variables.mak
include $(SOC_DIRECTORY)/software/common.mak

# Specify which .c files to compile
# litex bios and $(OLED)/lib (using vpath)
OBJECTS = crt0.o readline.o complete.o helpers.o boot.o cmd_boot.o boot-helper.o cmd_bios.o cmd_i2c.o main.o

all: main.bin memusage

%.bin: %.elf
	$(OBJCOPY) -O binary $< $@
	chmod -x $@

# Generate Flash Boot Image File with attached CRC32
%.fbi: %.bin
	python -m litex.soc.software.crcfbigen $< -o $@ --fbi --little

vpath %.a $(PACKAGES:%=../%)

# Use linker_main_ram.ld for loading .bin over litex bios and running from DRAM (development mode)
# Use linker_rom.ld for replacing litex bios and running from block-ram (--integrated-rom-init=main.bin)
main.elf: $(OBJECTS)
	$(CC) $(LDFLAGS) \
		-T linker_main_ram.ld \
		-N -o $@ \
		$(OBJECTS) \
		$(PACKAGES:%=-L$(BUILD_DIR)/software/%) \
		-Wl,--whole-archive \
		-Wl,--gc-sections \
		-Wl,-Map,$@.map \
		$(LIBS:lib%=-l%)

# pull in dependency info for *existing* .o files
-include $(OBJECTS:.o=.d)

VPATH = $(BIOS_DIRECTORY):$(BIOS_DIRECTORY)/cmds:$(CPU_DIRECTORY)

%.o: %.cpp
	$(compilexx)

%.o: %.c
	$(compile)

%.o: %.S
	$(assemble)

%.asm: %.elf
	riscv64-unknown-elf-objdump -S $< > $@

memusage:
	python3 -m litex.soc.software.memusage main.elf ${BUILD_DIR}/software/include/generated/regions.ld riscv64-unknown-elf

# Type `serialboot` in the bios
term: main.bin
	litex_term /dev/ttyUSB0 --speed 921600 --csr-csv ../csr.csv --kernel $<

clean:
	$(RM) $(OBJECTS) main.elf* main.bin main.fbi main.asm *.d $(LIB)/*.d .*~ *~

.PHONY: all clean term memusage
