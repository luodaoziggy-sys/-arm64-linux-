CROSS_COMPILE := aarch64-linux-gnu-

CC      := $(CROSS_COMPILE)gcc
LD      := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy
OBJDUMP := $(CROSS_COMPILE)objdump
READELF := $(CROSS_COMPILE)readelf

QEMU := qemu-system-aarch64

LOAD_ADDR := 0x40080000

ASFLAGS := -g

QEMU_FLAGS := \
	-machine virt,gic-version=2,secure=off,virtualization=off \
	-cpu cortex-a57 \
	-smp 1 \
	-m 128M \
	-display none \
	-serial none \
	-monitor stdio

.PHONY: all clean run debug debug-bin elf disasm

all: boot.elf boot.bin boot.dis

start.o: start.S
	$(CC) $(ASFLAGS) -c $< -o $@

boot.elf: start.o
	$(LD) -Ttext=$(LOAD_ADDR) -e _start $< -o $@

boot.bin: boot.elf
	$(OBJCOPY) -O binary $< $@

boot.dis: boot.elf
	$(OBJDUMP) -d $< > $@

run: boot.elf
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=boot.elf,cpu-num=0

debug: boot.elf
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=boot.elf,cpu-num=0 \
		-S -gdb tcp:127.0.0.1:1234

debug-bin: boot.bin
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=boot.bin,addr=$(LOAD_ADDR),cpu-num=0,force-raw=on \
		-S -gdb tcp:127.0.0.1:1234

elf: boot.elf
	$(READELF) -h -lW -SW $<

disasm: boot.dis
	cat boot.dis

clean:
	rm -f start.o boot.elf boot.bin boot.dis