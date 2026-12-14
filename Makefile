CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -g

# --- Main Compiler ---
SRCS_COMPILER = src/compiler.c src/tokenizer.c src/vm.c src/linker.c src/utils.c src/codegen/codegen.c src/codegen/asm_header.c $(wildcard src/codegen/opecodes/ope*x/*.c)
OBJS_COMPILER = $(SRCS_COMPILER:.c=.o)
TARGET_COMPILER = 63

# --- Test Configuration ---
# Add new test runners here
TEST_RUNNERS = tests/test_tokenizer_runner tests/test_codegen_runner
TEST_OBJS = tests/test_tokenizer.o tests/test_codegen.o
DEPS = $(OBJS_COMPILER:.o=.d) $(TEST_OBJS:.o=.d)

.PHONY: all clean test windows-setup

all: $(TARGET_COMPILER)

windows-setup:
	bash windows/build.sh
	cd dist && sha256sum --check Charless-Setup.exe.sha256

src/codegen/asm_header.o: src/codegen/integer.inc

src/codegen/integer.inc: runtime/integer.c runtime/heap.h runtime/integer.ld runtime/build.sh src/diagnostic.h
	sh runtime/build.sh $@

$(TARGET_COMPILER): $(OBJS_COMPILER)
	$(CC) $(CFLAGS) -o $@ $(OBJS_COMPILER)

# Generic rule for object files
%.o: %.c
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

# --- Test Targets ---
test: all $(TEST_RUNNERS)
	@echo "\n--- Running All Tests ---"
	@./tests/test_tokenizer_runner
	@echo ""
	@sh tests/test_files.sh
	@sh tests/test_input.sh
	@sh tests/test_integers.sh
	@sh tests/test_heap.sh
	@sh tests/test_errors.sh
	@echo "--- All Tests Finished ---\n"

# Rule for the tokenizer unit test runner
tests/test_tokenizer_runner: tests/test_tokenizer.o src/tokenizer.o src/vm.o
	$(CC) $(CFLAGS) -o $@ $^

# Rule for the codegen E2E test runner
tests/test_codegen_runner: tests/test_codegen.o
	$(CC) $(CFLAGS) -o $@ $<

# --- Clean Target ---
clean:
	rm -f src/codegen/integer.inc $(OBJS_COMPILER) $(TARGET_COMPILER) $(TEST_RUNNERS) $(TEST_OBJS) $(DEPS)

-include $(DEPS)
