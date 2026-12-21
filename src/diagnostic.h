#ifndef DIAGNOSTIC_H
#define DIAGNOSTIC_H

#include <stdio.h>
#include <stdlib.h>

// Public numbers are documented in docs/errors.md.
enum ErrorCode {
    ERR_NO_INPUT = 1001,
    ERR_MULTIPLE_INPUTS = 1002,
    ERR_MISSING_OUTPUT = 1003,
    ERR_ASM_MODE = 1004,
    ERR_RUN_MODE = 1005,
    ERR_EXTENSION = 1063,
    ERR_OPEN_INPUT = 2001,
    ERR_OPEN_OUTPUT = 2002,
    ERR_RENAME = 2003,
    ERR_READ = 2004,
    ERR_WRITE = 2005,
    ERR_SAME_FILE = 2006,
    ERR_UNSAFE_REPLACE = 2007,
    ERR_BACKUP_CLEANUP = 2008,
    ERR_DIGIT = 3001,
    ERR_CHAR_LENGTH = 3002,
    ERR_OPCODE_LENGTH = 3003,
    ERR_LITERAL_LENGTH = 3063,
    ERR_LITERAL_RANGE = 3064,
    ERR_SEPARATOR = 3200,
    ERR_COMMENT = 3900,
    ERR_UNCLOSED_COMMENT = 3901,
    ERR_PREFIX = 3990,
    ERR_UNKNOWN_OPCODE = 4000,
    ERR_JUMP_TARGET = 4700,
    ERR_FORMAT_TARGET = 4701,
    ERR_STACK_OVERFLOW = 5001,
    ERR_STACK_UNDERFLOW = 5002,
    ERR_HEAP_SIZE = 5200,
    ERR_HEAP_ADDRESS = 5201,
    ERR_HEAP_BOUNDS = 5202,
    ERR_HEAP_FREED = 5203,
    ERR_HEAP_BASE = 5204,
    ERR_HEAP_BYTE = 5205,
    ERR_VARIABLE_ID = 5256,
    ERR_INPUT = 6101,
    ERR_INTERRUPTED = 6102,
    ERR_TERMINAL_LINE = 6103,
    ERR_DIV_ZERO = 6603,
    ERR_MOD_ZERO = 6604,
    ERR_LINK = 7001,
    ERR_MEMORY = 8001
};

// Four digits, three digits, then a one-based byte position. Zero means unavailable.
#define CHARLESS_DIAGNOSTIC_FORMAT "%04d%03d%zu\n"

// Implemented by the CLI's shared output guard. The VM/runtime also use the
// public numeric codes, but do not call this process-exiting function.
_Noreturn void fail_at(enum ErrorCode code, int opcode, size_t position);

static inline _Noreturn void fail(enum ErrorCode code) {
    fail_at(code, 0, 0);
}

#endif
