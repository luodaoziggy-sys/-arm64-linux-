CC := aarch64-linux-gnu-gcc

CFLAGS := -std=gnu11 -Wall -Wextra -g -O0
ASFLAGS := -g
LDFLAGS := -static

TARGET := main

C_SRCS := main.c c_func.c
ASM_SRCS := asm_func.S

OBJS := $(C_SRCS:.c=.o)
OBJS += $(ASM_SRCS:.S=.o)

.PHONY: all clean run disasm

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@

%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

%.o: %.S
	$(CC) $(ASFLAGS) -MMD -MP -c $< -o $@

-include $(OBJS:.o=.d)

run: $(TARGET)
	qemu-aarch64 ./$(TARGET)

disasm: $(TARGET)
	aarch64-linux-gnu-objdump -d $(TARGET) > main.dis

clean:
	rm -f $(TARGET) $(OBJS) $(OBJS:.o=.d) main_O2 main.dis