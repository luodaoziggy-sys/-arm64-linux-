CC = aarch64-linux-gnu-gcc
CFLAGS = -Wall -Wextra -O0 -g -MMD -MP
LDFLAGS = -static
SRC_DIR := labs/01_arm64/compile_process
OBJS = main.o add.o
DEPS = $(OBJS:.o=.d)

.PHONY: all run clean
all: main

main: $(OBJS)
	$(CC) $(LDFLAGS) $^ -o $@

%.o: $(SRC_DIR)/%.c
	$(CC) $(CFLAGS) -c $< -o $@

-include $(DEPS)

run: main
	qemu-aarch64 ./main

clean:
	rm -f main $(OBJS) $(DEPS)