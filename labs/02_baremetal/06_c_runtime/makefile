CROSS_COMPILE := aarch64-linux-gnu-

CC      := $(CROSS_COMPILE)gcc
LD      := $(CROSS_COMPILE)ld
OBJCOPY := $(CROSS_COMPILE)objcopy
OBJDUMP := $(CROSS_COMPILE)objdump
READELF := $(CROSS_COMPILE)readelf
NM      := $(CROSS_COMPILE)nm
SIZE    := $(CROSS_COMPILE)size

QEMU := qemu-system-aarch64

OPT ?= -O0

BUILD := build/$(subst -,,$(OPT))

TARGET := $(BUILD)/boot

CFLAGS := \
	-std=gnu11 \
	-Wall -Wextra \
	-g $(OPT) \
	-ffreestanding \
	-fno-pie \
	-fno-stack-protector \
	-fno-common \
	-fno-unwind-tables \
	-fno-asynchronous-unwind-tables \
	-fno-omit-frame-pointer \
	-mgeneral-regs-only \
	-Iinclude \
	-MMD -MP

ASFLAGS := -g -MMD -MP

C_SRCS := \
	kernel/main.c \
	lib/memory.c \
	lib/string.c

ASM_SRCS := \
	boot/start.S

OBJS := \
	$(addprefix $(BUILD)/,$(C_SRCS:.c=.o)) \
	$(addprefix $(BUILD)/,$(ASM_SRCS:.S=.o))

DEPS := $(OBJS:.o=.d)

LDFLAGS := \
	-T linker.ld \
	-Map=$(TARGET).map

QEMU_FLAGS := \
	-machine virt,gic-version=2,secure=off,virtualization=off \
	-cpu cortex-a57 \
	-smp 1 \
	-m 128M \
	-display none \
	-serial none \
	-monitor stdio


.PHONY: all clean run debug elf symbols disasm size undefined


all: $(TARGET).elf \
     $(TARGET).bin \
     $(TARGET).dis


# 普通 C 文件

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@


# 基础运行库使用额外优化限制

$(BUILD)/lib/memory.o \
$(BUILD)/lib/string.o: CFLAGS += \
	-fno-tree-loop-distribute-patterns


# 汇编文件

$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -c $< -o $@


# 链接

$(TARGET).elf: $(OBJS) linker.ld
	$(LD) $(LDFLAGS) $(OBJS) -o $@


# BIN

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@


# 反汇编

$(TARGET).dis: $(TARGET).elf
	$(OBJDUMP) -d $< > $@


run: $(TARGET).elf
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=$<,cpu-num=0


debug: $(TARGET).elf
	$(QEMU) $(QEMU_FLAGS) \
		-device loader,file=$<,cpu-num=0 \
		-S -gdb tcp:127.0.0.1:1234


elf: $(TARGET).elf
	$(READELF) -h -SW -lW $<


symbols: $(TARGET).elf
	$(NM) -n $<


size: $(TARGET).elf
	$(SIZE) $<
	$(SIZE) -A $<


undefined: $(TARGET).elf
	$(NM) -u $<


disasm: $(TARGET).dis
	cat $<


clean:
	rm -rf build


-include $(DEPS)