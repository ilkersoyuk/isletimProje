CC = gcc
CPPFLAGS += -D_POSIX_C_SOURCE=200809L
CFLAGS += -std=c11 -O2 -Wall -Wextra -Wpedantic -fexec-charset=UTF-8 -pthread
LDLIBS += -pthread
SOURCES = src/main.c src/config.c src/buffer.c src/monitor.c src/worker.c src/producer.c src/consumer.c src/common/utils.c
ifeq ($(OS),Windows_NT)
TARGET = simulator.exe
LDFLAGS += -static
LDLIBS += -lwinmm
else
TARGET = simulator
endif

.PHONY: all clean
all: $(TARGET)

$(TARGET): $(SOURCES) src/sim.h src/common/utils.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(SOURCES) $(LDLIBS)

clean:
	$(RM) simulator simulator.exe
