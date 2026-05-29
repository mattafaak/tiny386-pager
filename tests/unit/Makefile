CC = gcc
CFLAGS = -O0 -g -std=c99 -Wall -I../../core -DHOST_BUILD -DTEST_BUILD -D_GNU_SOURCE
CORE_DIR = ../../core

# Only compile core files needed for CPU tests (not VGA, IDE, etc.)
CORE_SRCS = $(CORE_DIR)/i386.c
TEST_SRCS = test_cpu.c
OBJS = $(CORE_DIR)/i386.o test_cpu.o

TARGET = test_runner

all: $(TARGET)
	./$(TARGET)

$(TARGET): $(OBJS)
	$(CC) -o $@ $^ -lm

$(CORE_DIR)/i386.o: $(CORE_DIR)/i386.c
	$(CC) $(CFLAGS) -c -o $@ $<

test_cpu.o: test_cpu.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
