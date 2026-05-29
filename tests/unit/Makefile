CC = gcc
CFLAGS = -O0 -g -std=c99 -Wall -I../../core -DHOST_BUILD -DTEST_BUILD -D_GNU_SOURCE
CORE_DIR = ../../core

# Only compile core files needed for CPU tests (not VGA, IDE, etc.)
CORE_SRCS = $(CORE_DIR)/i386.c
TEST_SRCS = test_cpu.c
OBJS = $(CORE_DIR)/i386.o test_cpu.o

TARGET = test_runner

# Audio test — standalone binary (no i386.o dependency)
AUDIO_OBJS = test_audio.o
AUDIO_TARGET = test_audio

# Keyboard scancode mapping test — standalone, needs esp/main/ for keymap.h
KBD_TARGET = test_keyboard

# Power management logic test — standalone, no I2C / i386.o dependency
PWR_TARGET = test_power

all: $(TARGET) $(AUDIO_TARGET) $(KBD_TARGET) $(PWR_TARGET)
	./$(TARGET)
	./$(AUDIO_TARGET)
	./$(KBD_TARGET)
	./$(PWR_TARGET)

$(TARGET): $(OBJS)
	$(CC) -o $@ $^ -lm

$(AUDIO_TARGET): $(AUDIO_OBJS)
	$(CC) -o $@ $^ -lm

$(KBD_TARGET): test_keyboard.c
	$(CC) $(CFLAGS) -I../../esp/main -o $@ $<

$(PWR_TARGET): test_power.c
	$(CC) $(CFLAGS) -o $@ $<

$(CORE_DIR)/i386.o: $(CORE_DIR)/i386.c
	$(CC) $(CFLAGS) -c -o $@ $<

test_cpu.o: test_cpu.c
	$(CC) $(CFLAGS) -c -o $@ $<

test_audio.o: test_audio.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS) $(AUDIO_OBJS) $(TARGET) $(AUDIO_TARGET) $(KBD_TARGET) $(PWR_TARGET)

.PHONY: all clean
