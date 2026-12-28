CC ?= cc
STD ?= c11
CFLAGS ?= -O2
BUILD ?= build
WARN = -std=$(STD) -pedantic -Wall -Wextra -Werror
CPPFLAGS += -Iinclude
.PHONY: all test example clean
all: test example
$(BUILD):
	mkdir -p $@
$(BUILD)/test: tests/test_ballast.c include/ballast.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -o $@
$(BUILD)/stream: examples/stream.c include/ballast.h include/ballast_posix.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 $< $(LDFLAGS) -o $@
test: $(BUILD)/test
	$(BUILD)/test
example: $(BUILD)/stream
clean:
	rm -rf $(BUILD)
