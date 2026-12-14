// One Wasm instance per run. Its worker owns all memory and is discarded
// on stop, so even one long-running VM instruction can be interrupted.
#include "vm.h"
#include <string.h>

static Program program;
static VM *machine;
static Diagnostic diagnostic;
static unsigned char *input;
static size_t remaining;
static unsigned char output[1024 * 1024];
static size_t written;
static int overflow;

#define EXPORT(name) __attribute__((export_name(#name)))
EXPORT(allocate) void *allocate(size_t bytes) { return malloc(bytes); }
EXPORT(release) void release(void *ptr) { free(ptr); }

static int read_byte(void) {
    if (!remaining) return EOF;
    --remaining;
    return *input++;
}

static int write_byte(int c) {
    if (written == sizeof output) {
        overflow = 1;
        return EOF;
    }
    output[written++] = (unsigned char)c;
    return c;
}

EXPORT(start) void start(char *source, size_t length) {
    char *nul = memchr(source, 0, length);
    if (nul) {
        diagnostic = (Diagnostic){ERR_DIGIT, 0, (size_t)(nul - source) + 1};
        return;
    }
    diagnostic = parse_program(&program, source);
    if (!diagnostic.code) {
        machine = vm_create(&program, read_byte, write_byte);
        if (!machine) diagnostic.code = ERR_MEMORY;
    }
}

EXPORT(feed) void feed(unsigned char *data, size_t size) {
    input = data;
    remaining = size;
}

// Stop before the next input instruction when no token is available.
// An invalid token still goes through the VM and produces 6101.
enum Result { MORE, DONE, ERROR, INPUT, OUTPUT_LIMIT };
EXPORT(advance) int advance(void) {
    if (diagnostic.code) return ERROR;
    for (int i = 0; i < 4096; ++i) {
        diagnostic = vm_location(machine);
        if (diagnostic.opcode >= 100 && diagnostic.opcode <= 102) {
            while (remaining && (*input == ' ' || (*input >= '\t' && *input <= '\r')))
                read_byte();
            if (!remaining) return INPUT;
        }
        VMStatus status = vm_step(machine);
        if (overflow) return OUTPUT_LIMIT;
        if (status == VM_HALTED) return DONE;
        if (status == VM_ERROR) {
            diagnostic = vm_location(machine);
            return ERROR;
        }
    }
    return MORE;
}

EXPORT(buffer) unsigned char *buffer(void) { return output; }
EXPORT(length) size_t length(void) { return written; }
EXPORT(code) int code(void) { return diagnostic.code; }
EXPORT(opcode) int opcode(void) { return diagnostic.opcode; }
EXPORT(position) size_t position(void) { return diagnostic.position; }
