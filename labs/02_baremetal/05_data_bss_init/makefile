CROSS_COMPILE := aarch64-linux-gnu-

CC      := $(CROSS_COMPILE)gcc
LD      := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy
OBJDUMP := $(CROSS_COMPILE)objdump
READELF := $(CROSS_COMPILE)readelf
NM      := $(CROSS_COMPILE)nm

QEMU := qemu-system-aarch64

CFLAGS := \
	-Wall -Wextra \
	-g -O0 \
	-ffreestanding \
	-fno-pie \
	-fno-stack-protector \
	-fno-unwind-tables \
	-fno-asynchronous-unwind-tables \
	-fno-common \
	-fno-omit-frame-pointer \
	-mgeneral-regs-only

ASFLAGS := -g

OBJS := start.o kernel.o

QEMU_FLAGS := \
	-machine virt,gic-version=2,secure=off,virtualization=off \
	-cpu cortex-a57 \
	-smp 1 \
	-m 128M \
	-display none \
	-serial none \
	-monitor stdio

DEBUG_FLAGS := \
	-S -gdb tcp:127.0.0.1:1234

.PHONY: all clean debug debug-split debug-split-elf elf symbols disasm

all: boot.elf boot.bin boot_split.elf boot_split.bin

%.o: %.S
	$(CC) $(ASFLAGS) -c $< -o $@

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

boot.elf: $(OBJS) linker.ld
	$(LD) -T linker.ld -Map=boot.map \
		$(OBJS) -o $@

boot_split.elf: $(OBJS) linker_split.ld
	$(LD) -T linker_split.ld -Map=boot_split.map \
		$(OBJS) -o $@

%.bin: %.elf
	$(OBJCOPY) -O binary $< $@

debug: boot.elf
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=boot.elf,cpu-num=0 \
		$(DEBUG_FLAGS)

debug-split: boot_split.bin
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=boot_split.bin,addr=0x40080000,cpu-num=0,force-raw=on \
		$(DEBUG_FLAGS)

debug-split-elf: boot_split.elf
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=boot_split.elf,cpu-num=0 \
		$(DEBUG_FLAGS)

elf: boot.elf boot_split.elf
	$(READELF) -lW boot.elf
	$(OBJDUMP) -h boot.elf
	$(READELF) -lW boot_split.elf
	$(OBJDUMP) -h boot_split.elf

symbols: boot.elf boot_split.elf
	$(NM) -n boot.elf
	$(NM) -n boot_split.elf

disasm: boot.elf boot_split.elf
	$(OBJDUMP) -d boot.elf > boot.dis
	$(OBJDUMP) -d boot_split.elf > boot_split.dis

clean:
	rm -f $(OBJS)
	rm -f boot.elf boot.bin boot.map boot.dis
	rm -f boot_split.elf boot_split.bin
	rm -f boot_split.map boot_split.dis