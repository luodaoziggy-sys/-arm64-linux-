CC := aarch64-linux-gnu-gcc

CFLAGS := -Wall -Wextra -g -O0
LDFLAGS := -static

TARGET := main
OBJS := main.o bitops.o

.PHONY := clean

all:$(TARGET)

$(TARGET):$(OBJS)
	$(CC) $(OBJS) $(LDFLAGS) -o $@

%.o: %.c bitops.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJS) main_O2