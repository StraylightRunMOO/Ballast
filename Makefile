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
example: $(BUILD)/stream
clean:
	rm -rf $(BUILD)

$(BUILD)/group: tests/test_group.c include/ballast.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -o $@
$(BUILD)/async: tests/test_async.c include/ballast.h include/ballast_async.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -pthread $< $(LDFLAGS) -o $@
test: $(BUILD)/group $(BUILD)/async
	$(BUILD)/test
	$(BUILD)/group
	$(BUILD)/async
$(BUILD)/file-bench: examples/file_bench.c include/ballast.h include/ballast_posix.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -D_POSIX_C_SOURCE=200809L -D_FILE_OFFSET_BITS=64 $< $(LDFLAGS) -o $@
.PHONY: file-bench
file-bench: $(BUILD)/file-bench

# Optional pinned Numberwang streaming example/test. The core stays C99.
NUMBERWANG_INCLUDE ?= ../numberwang.h/include
.PHONY: test-numberwang
$(BUILD)/numberwang: tests/test_numberwang.c include/ballast.h include/ballast_posix.h include/ballast_numberwang.h | $(BUILD)
	$(CC) $(CPPFLAGS) -I$(NUMBERWANG_INCLUDE) $(CFLAGS) -std=c11 -pedantic -Wall -Wextra -Werror $< $(LDFLAGS) -lm -o $@
test-numberwang: $(BUILD)/numberwang
	$(BUILD)/numberwang
