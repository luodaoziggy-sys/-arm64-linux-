CC := aarch64-linux-gnu-gcc

OBJDUMP := aarch64-linux-gnu-objdump
READELF := aarch64-linux-gnu-readelf

CFLAGS := -std=gnu11 -Wall -Wextra -g -O0
ASFLAGS := -g
LDFLAGS := -static

TARGET := main

C_SRCS := main.c sensor.c
ASM_SRCS := sensor_asm.S

HEADERS := sensor.h sensor_asm.h bitops.h

OBJS := $(C_SRCS:.c=.o)
OBJS += $(ASM_SRCS:.S=.o)

.PHONY: all run clean disasm elf

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@

%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

%.o: %.S
	$(CC) $(ASFLAGS) -MMD -MP -c $< -o $@

-include $(OBJS:.o=.d)

main_O2: $(C_SRCS) $(ASM_SRCS) $(HEADERS)
	$(CC) -std=gnu11 -Wall -Wextra -g -O2 \
		$(C_SRCS) $(ASM_SRCS) $(LDFLAGS) -o $@

run: $(TARGET)
	qemu-aarch64 ./$(TARGET)

disasm: $(TARGET)
	$(OBJDUMP) -d $(TARGET) > main.dis

elf: $(TARGET)
	$(READELF) -h -S -l $(TARGET)

clean:
	rm -f $(TARGET) main_O2
	rm -f $(OBJS) $(OBJS:.o=.d) main.dis