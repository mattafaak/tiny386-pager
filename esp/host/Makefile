CC      = gcc
CFLAGS  = -O2 -std=c99 -Wall -I../../core \
           $(shell sdl-config --cflags) \
           -DUSE_SDL -DHOST_BUILD
LDFLAGS = $(shell sdl-config --libs) -lm

CORE_DIR  = ../../core
CORE_SRCS = $(wildcard $(CORE_DIR)/*.c)

HOST_SRCS = main.c
ALL_SRCS  = $(CORE_SRCS) $(HOST_SRCS)

# Build all .o in the current directory, stripped of path
CORE_OBJS = $(patsubst $(CORE_DIR)/%.c,%.o,$(CORE_SRCS))
HOST_OBJS = $(patsubst %.c,%.o,$(HOST_SRCS))
OBJS      = $(CORE_OBJS) $(HOST_OBJS)

TARGET = ../../tiny386-host

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) -o $@ $^ $(LDFLAGS)

# Rule for core sources
%.o: $(CORE_DIR)/%.c
	$(CC) $(CFLAGS) -c -o $@ $<

# Rule for host sources
%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJS) $(TARGET)
