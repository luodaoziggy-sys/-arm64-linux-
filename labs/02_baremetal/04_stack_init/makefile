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

LDFLAGS := -T linker.ld -Map=boot.map

OBJS := start.o stack_test.o kernel.o

QEMU_FLAGS := \
	-machine virt,gic-version=2,secure=off,virtualization=off \
	-cpu cortex-a57 \
	-smp 1 \
	-m 128M \
	-display none \
	-serial none \
	-monitor stdio

.PHONY: all run debug clean elf symbols disasm frames

all: boot.elf boot.bin boot.dis

%.o: %.S
	$(CC) $(ASFLAGS) -c $< -o $@

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

boot.elf: $(OBJS) linker.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@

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

elf: boot.elf
	$(READELF) -h -SW -lW $<

symbols: boot.elf
	$(NM) -n $<

disasm: boot.dis
	cat boot.dis

frames: boot.elf
	$(READELF) --debug-dump=frames-interp $<

clean:
	rm -f $(OBJS)
	rm -f boot.elf boot.bin boot.dis boot.map