#include "tokenizer.h"
#include <ctype.h>
#include <stdint.h>
#include <string.h>
#include <limits.h>

typedef struct {
    char *source, *cursor;
    Instruction *current;
    Diagnostic error;
} Parser;

const char *opcode_name(int opcode) {
    switch (opcode) {
        case 0: return "HALT";
        case 10: return "PRINT_STRING";
        case 20: return "PRINT";
        case 30: return "PRINT_HEAP_STRING";
        case 40: return "PRINT_CHAR";
        case 100: return "READ_CHAR";
        case 101: return "READ_INT";
        case 102: return "READ_STRING";
        case 210: return "NEWLINE";
        case 500: return "PUSH";
        case 501: return "POP";
        case 510: return "STORE";
        case 511: return "LOAD";
        case 520: return "MALLOC";
        case 521: return "FREE";
        case 522: return "REALLOC";
        case 523: return "STORE_INDIRECT";
        case 524: return "LOAD_INDIRECT";
        case 600: return "ADD";
        case 601: return "SUB";
        case 602: return "MUL";
        case 603: return "DIV";
        case 604: return "MOD";
        case 700: return "JUMP";
        case 701: return "JZ";
        case 702: return "JNZ";
        case 800: return "EQS";
        case 801: return "EQN";
        case 802: return "GT";
        case 803: return "LT";
        case 804: return "GTE";
        case 805: return "LTE";
        default: return NULL;
    }
}

static size_t position(const Parser *p) {
    return (size_t)(p->cursor - p->source) + 1;
}

static int error_at(Parser *p, int code, size_t pos) {
    p->error = (Diagnostic){code, p->current->opcode, pos};
    return 0;
}

static int take(Parser *p, const char *token) {
    if (strncmp(p->cursor, token, 3)) return 0;
    p->cursor += 3;
    return 1;
}

static int separator(Parser *p) {
    return take(p, "200") || error_at(p, ERR_SEPARATOR, position(p));
}

size_t comment_length(const char *source) {
    if (!strncmp(source, "900200", 6)) {
        const char *end = source + 6;
        while (*end && *end != '\n') ++end;
        return (size_t)(end - source);
    }
    if (!strncmp(source, "901200", 6)) {
        const char *end = strstr(source + 6, "901200");
        return end ? (size_t)(end + 6 - source) : SIZE_MAX;
    }
    return 0;
}

static int skip_comments(Parser *p) {
    for (;;) {
        while (isspace((unsigned char)*p->cursor)) ++p->cursor;
        size_t length = comment_length(p->cursor);
        if (!length) return 1;
        if (length == SIZE_MAX) {
            p->current->opcode = 901;
            return error_at(p, ERR_UNCLOSED_COMMENT, position(p));
        }
        p->cursor += length;
    }
}

static int read_opcode(Parser *p) {
    int op = 0;
    for (int i = 0; i < 3; ++i) {
        const char *s = p->cursor;
        if (!strncmp(s, "900200", 6) || !strncmp(s, "901200", 6))
            return error_at(p, ERR_COMMENT, position(p));
        if (!isdigit((unsigned char)*s))
            return error_at(p, i ? ERR_OPCODE_LENGTH : ERR_DIGIT, position(p));
        if (!strncmp(s, "200", 3) || !strncmp(s, "990", 3))
            return error_at(p, ERR_OPCODE_LENGTH, position(p));
        op = op * 10 + (*p->cursor++ - '0');
    }
    p->current->opcode = op;
    return 1;
}

// Compact operands in the owned source copy, always behind the read cursor.
// Source byte offsets (including comments and whitespace) remain unchanged.
static int read_string(Parser *p) {
    char *out = p->cursor;
    p->current->data = out;
    while (*p->cursor && strncmp(p->cursor, "200", 3)) {
        if (*p->cursor < '1' || *p->cursor > '9')
            return error_at(p, ERR_CHAR_LENGTH, position(p));
        int digits = *p->cursor++ - '0', value = 0;
        size_t value_position = position(p);
        while (digits--) {
            if (!isdigit((unsigned char)*p->cursor))
                return error_at(p, ERR_DIGIT, position(p));
            value = value * 10 + (*p->cursor++ - '0');
        }
        if (value > 255) return error_at(p, ERR_LITERAL_RANGE, value_position);
        *out++ = (char)(unsigned char)value;
    }
    p->current->length = (size_t)(out - p->current->data);
    return separator(p);
}

static int read_number(Parser *p, size_t source_length) {
    Instruction *ins = p->current;
    if (!take(p, "990")) return error_at(p, ERR_PREFIX, position(p));
    char *start = p->cursor;
    size_t pos = position(p);
    while (*p->cursor && strncmp(p->cursor, "200", 3)) {
        if (!isdigit((unsigned char)*p->cursor))
            return error_at(p, ERR_DIGIT, position(p));
        if (ins->opcode != 500 && p->cursor - start >= 63)
            return error_at(p, ERR_LITERAL_LENGTH, position(p));
        ++p->cursor;
    }
    size_t len = (size_t)(p->cursor - start);
    if (!len) return error_at(p, ERR_DIGIT, pos);
    if (!separator(p)) return 0;
    start[len] = 0;
    if (ins->opcode == 500) {
        ins->data = start;
        ins->length = len;
        return 1;
    }
    unsigned long long value = 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned digit = start[i] - '0';
        if (value > (LLONG_MAX - digit) / 10ULL)
            return error_at(p, ERR_LITERAL_RANGE, pos);
        value = value * 10 + digit;
    }
    if (ins->opcode >= 700) {
        if (value > source_length) return error_at(p, ERR_JUMP_TARGET, ins->position);
    } else if (value >= MEMORY_SIZE) return error_at(p, ERR_VARIABLE_ID, pos);
    ins->argument = (size_t)value;
    return 1;
}

static int decode(Parser *p, size_t length) {
    Instruction *ins = p->current;
    switch (ins->opcode) {
        case 0: take(p, "200"); return 1;
        case 10: case 210: case 700: break;
        case 100: case 101: case 102: case 500: case 511:
            ins->outputs = 1;
            break;
        case 20: case 30: case 40: case 501: case 510: case 521: case 701: case 702:
            ins->inputs = 1;
            break;
        case 520: case 524:
            ins->inputs = ins->outputs = 1;
            break;
        case 523:
            ins->inputs = 2;
            break;
        case 522: case 600: case 601: case 602: case 603: case 604:
        case 800: case 801: case 802: case 803: case 804: case 805:
            ins->inputs = 2;
            ins->outputs = 1;
            break;
        default: return error_at(p, ERR_UNKNOWN_OPCODE, ins->position);
    }
    if (!separator(p)) return 0;
    switch (ins->opcode) {
        case 10: return read_string(p);
        case 500: case 510: case 511: case 700: case 701: case 702:
            return read_number(p, length);
        default: return 1;
    }
}

void free_program(Program *program) {
    free(program->items);
    free(program->storage);
    *program = (Program){0};
}

Diagnostic parse_program(Program *program, const char *source) {
    size_t length = strlen(source), capacity = 0;
    *program = (Program){.storage = malloc(length + 1)};
    if (!program->storage) return (Diagnostic){ERR_MEMORY, 0, 0};
    memcpy(program->storage, source, length + 1);
    Parser p = {.source = program->storage, .cursor = program->storage};
    for (;;) {
        if (program->count == capacity) {
            if (capacity > SIZE_MAX / sizeof(Instruction) / 2) goto memory;
            capacity = capacity ? capacity * 2 : 16;
            Instruction *items = realloc(program->items, capacity * sizeof(*items));
            if (!items) goto memory;
            program->items = items;
        }
        p.current = &program->items[program->count++];
        *p.current = (Instruction){0};
        if (!skip_comments(&p)) goto invalid;
        p.current->position = p.current->end_position = position(&p);
        if (!*p.cursor) break;
        if (!read_opcode(&p) || !decode(&p, length)) goto invalid;
        p.current->end_position = position(&p);
    }
    // Resolve zero-based byte addresses once, even in unreachable code.
    for (size_t i = 0; i < program->count; ++i) {
        Instruction *ins = &program->items[i];
        if (ins->opcode < 700 || ins->opcode > 702) continue;
        size_t lo = 0, hi = program->count;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (program->items[mid].position - 1 < ins->argument) lo = mid + 1;
            else hi = mid;
        }
        if (lo == program->count || program->items[lo].position - 1 != ins->argument) {
            p.error = (Diagnostic){ERR_JUMP_TARGET, ins->opcode, ins->position};
            goto invalid;
        }
        ins->argument = lo;
    }
    return (Diagnostic){0};

memory:
    p.error = (Diagnostic){ERR_MEMORY, 0, 0};
invalid:
    free_program(program);
    return p.error;
}
