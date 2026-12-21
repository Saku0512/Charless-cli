CC = gcc
CFLAGS = -Wall -Wextra -std=c11 -g

# --- Main Compiler ---
VM_SRCS = src/tokenizer.c src/vm.c src/run.c src/repl.c src/trace.c src/format.c src/overwrite.c src/utils.c
SRCS_COMPILER = src/compiler.c src/linker.c src/codegen/codegen.c src/codegen/asm_header.c $(VM_SRCS)
OBJS_COMPILER = $(SRCS_COMPILER:.c=.o)
TARGET_COMPILER = 63

# --- Test Configuration ---
# Add new test runners here
TEST_RUNNERS = tests/test_heap_runtime_runner tests/test_overwrite_runner tests/test_windows_replace_runner tests/test_tokenizer_runner tests/test_codegen_runner tests/test_vm_runner tests/test_listing_limit_runner tests/test_repl_interrupt_runner
TEST_OBJS = tests/test_heap_runtime.o tests/test_overwrite.o tests/test_windows_replace.o tests/test_tokenizer.o tests/test_codegen.o tests/test_vm.o tests/test_listing_limit.o tests/test_repl_interrupt.o
DEPS = $(OBJS_COMPILER:.o=.d) $(TEST_OBJS:.o=.d)

.PHONY: all clean test vm test-vm windows-setup FORCE test-version

all: $(TARGET_COMPILER)

vm: build/vm/63

# Re-evaluate metadata on every build, but keep the header timestamp when
# unchanged so ordinary incremental builds do not recompile unnecessarily.
build/cli-version.h: FORCE scripts/version.sh
	@mkdir -p build
	@set -e; tmp=$$(mktemp "$@.XXXXXX"); trap 'rm -f "$$tmp"' EXIT; \
	    bash scripts/version.sh --header > "$$tmp"; \
	    if ! cmp -s "$$tmp" "$@"; then mv -f "$$tmp" "$@"; fi

src/run.o tests/test_listing_limit.o: build/cli-version.h

build/vm/63: build/cli-version.h $(VM_SRCS) src/tokenizer.h src/vm.h src/diagnostic.h src/utils.h src/run.h src/input.h src/output_guard.h src/file_identity.h runtime/integer.c runtime/heap.h runtime/linux_input.h
	mkdir -p build/vm
	$(CC) $(CPPFLAGS) $(CFLAGS) -Ibuild -DCHARLESS_VM_ONLY -o $@ $(VM_SRCS)

test-vm: vm tests/test_heap_runtime_runner tests/test_tokenizer_runner tests/test_vm_runner tests/test_windows_replace_runner tests/test_overwrite_runner tests/test_listing_limit_runner tests/test_repl_interrupt_runner
	./tests/test_heap_runtime_runner
	./tests/test_overwrite_runner
	./tests/test_windows_replace_runner
	./tests/test_tokenizer_runner
	./tests/test_vm_runner
	sh tests/test_vm.sh "$(CURDIR)/build/vm/63"
	python3 tests/test_runtime_io.py "$(CURDIR)/build/vm/63"
	python3 tests/test_assembly.py "$(CURDIR)/build/vm/63"
	python3 tests/test_cli_info.py "$(CURDIR)/build/vm/63" --version "$$(bash scripts/version.sh)"
	python3 tests/test_acceptance.py "$(CURDIR)/build/vm/63"
	python3 tests/test_check.py "$(CURDIR)/build/vm/63"
	python3 tests/test_disassemble.py "$(CURDIR)/build/vm/63" --limit-failure-cli tests/test_listing_limit_runner
	python3 tests/test_format.py "$(CURDIR)/build/vm/63"
	python3 tests/test_repl.py "$(CURDIR)/build/vm/63" --interrupt-cli tests/test_repl_interrupt_runner
	python3 tests/test_trace.py "$(CURDIR)/build/vm/63"

test-version:
	bash tests/test_cli_versions.sh
	bash tests/test_cli_install_version.sh
	bash tests/test_cli_deb_version.sh

windows-setup:
	bash windows/build.sh

src/codegen/asm_header.o: src/codegen/integer.inc

src/codegen/integer.inc: runtime/integer.c runtime/native_diagnostic.h runtime/heap.h runtime/integer.ld runtime/build.sh src/diagnostic.h src/input.h runtime/linux_input.h
	sh runtime/build.sh $@

$(TARGET_COMPILER): $(OBJS_COMPILER)
	$(CC) $(CFLAGS) -o $@ $(OBJS_COMPILER)

# Generic rule for object files
%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -Ibuild -MMD -MP -c $< -o $@

# --- Test Targets ---
test: all $(TEST_RUNNERS)
	@echo "\n--- Running All Tests ---"
	@./tests/test_heap_runtime_runner
	@./tests/test_tokenizer_runner
	@./tests/test_vm_runner
	@./tests/test_overwrite_runner
	@./tests/test_windows_replace_runner
	@sh tests/test_vm.sh "$(CURDIR)/63"
	@python3 tests/test_runtime_io.py "$(CURDIR)/63" --native
	@python3 tests/test_assembly.py "$(CURDIR)/63" --native
	@python3 tests/test_cli_info.py "$(CURDIR)/63" --native --version "$$(bash scripts/version.sh)"
	@python3 tests/test_acceptance.py "$(CURDIR)/63" --native
	@python3 tests/test_check.py "$(CURDIR)/63" --native
	@python3 tests/test_disassemble.py "$(CURDIR)/63" --limit-failure-cli tests/test_listing_limit_runner
	@python3 tests/test_format.py "$(CURDIR)/63"
	@python3 tests/test_repl.py "$(CURDIR)/63" --interrupt-cli tests/test_repl_interrupt_runner
	@python3 tests/test_trace.py "$(CURDIR)/63"
	@echo ""
	@sh tests/test_files.sh
	@sh tests/test_input.sh
	@sh tests/test_integers.sh
	@sh tests/test_heap.sh
	@sh tests/test_errors.sh
	@echo "--- All Tests Finished ---\n"

tests/test_overwrite_runner: tests/test_overwrite.o $(filter-out src/overwrite.o,$(VM_SRCS:.c=.o))
	$(CC) $(CFLAGS) -o $@ $^

tests/test_repl_interrupt_runner: tests/test_repl_interrupt.o src/tokenizer.o src/vm.o src/utils.o
	$(CC) $(CFLAGS) -o $@ $^

tests/test_listing_limit_runner: tests/test_listing_limit.o $(filter-out src/run.o,$(VM_SRCS:.c=.o))
	$(CC) $(CFLAGS) -o $@ $^

tests/test_windows_replace_runner: tests/test_windows_replace.o
	$(CC) $(CFLAGS) -o $@ $<

tests/test_heap_runtime_runner: tests/test_heap_runtime.o
	$(CC) $(CFLAGS) -o $@ $<

# Rule for the tokenizer unit test runner
tests/test_tokenizer_runner: tests/test_tokenizer.o src/tokenizer.o
	$(CC) $(CFLAGS) -o $@ $^

tests/test_vm_runner: tests/test_vm.o src/tokenizer.o src/vm.o
	$(CC) $(CFLAGS) -o $@ $^

# Rule for the codegen E2E test runner
tests/test_codegen_runner: tests/test_codegen.o
	$(CC) $(CFLAGS) -o $@ $<

# --- Clean Target ---
clean:
	rm -f build/vm/63 build/cli-version.h src/codegen/integer.inc $(OBJS_COMPILER) $(TARGET_COMPILER) $(TEST_RUNNERS) $(TEST_OBJS) $(DEPS)

-include $(DEPS)
