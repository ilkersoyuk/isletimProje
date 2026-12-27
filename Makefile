CC = gcc
CPPFLAGS += -D_POSIX_C_SOURCE=200809L
CFLAGS += -std=c11 -O2 -Wall -Wextra -Wpedantic -fexec-charset=UTF-8 -pthread
LDLIBS += -pthread
PYTHON ?= python3
SOURCES = src/main.c src/config.c src/buffer.c src/monitor.c src/worker.c src/producer.c src/consumer.c src/common/utils.c
ifeq ($(OS),Windows_NT)
TARGET = simulator.exe
LDFLAGS += -static
LDLIBS += -lwinmm
else
TARGET = simulator
endif

.PHONY: all test clean
all: $(TARGET)

$(TARGET): $(SOURCES) src/sim.h src/common/utils.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(SOURCES) $(LDLIBS)

# Testler yalnız GitHub deposunda bulunur; teslim arşivinde bu hedef bilgi verip geçer.
test: $(TARGET)
ifneq ($(wildcard tests/test_system.py),)
	$(PYTHON) tests/test_system.py
else
	@echo Testler bu arsivde yok, GitHub deposundadir.
endif

clean:
	$(RM) simulator simulator.exe
