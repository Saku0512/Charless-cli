#include "run.h"
#include "tokenizer.h"
#include <ctype.h>
#include <stdint.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <signal.h>
#endif

typedef struct {
    size_t comments; // formatted bytes before the instruction
    size_t offset;   // zero-based, including comments and newlines
    size_t length;   // instruction bytes, excluding the newline
} Line;

enum { JUMP_PREFIX = 9, JUMP_SUFFIX = 3 }; // opcode + 200 + 990, then digits, then 200

static int is_jump(const Instruction *ins) {
    return ins->opcode >= 700 && ins->opcode <= 702;
}

// The parser has validated the gap. Copy comment bodies from the original
// source, since the parser's private copy contains decoded operands.
static size_t comments(const char *start, const char *end, char *out) {
    size_t size = 0;
    while (start < end) {
        if (isspace((unsigned char)*start)) {
            ++start;
            continue;
        }
        size_t n = comment_length(start);
        if (!n || n > (size_t)(end - start)) fail(ERR_COMMENT);
        // Git stores .63 as LF. Drop every CR directly before a line break,
        // including the LF we append at EOF. Count and emit the same bytes.
        for (size_t i = 0; i < n;) {
            size_t begin = i;
            while (i < n && start[i] == '\r') ++i;
            if (i == n) break;
            if (start[i] == '\n') begin = i;
            ++i;
            if (out) memcpy(out + size, start + begin, i - begin);
            size += i - begin;
        }
        if (out) out[size] = '\n';
        ++size;
        start += n;
    }
    return size;
}

static size_t digits(size_t value) {
    size_t n = 1;
    while (value >= 10) {
        value /= 10;
        ++n;
    }
    return n;
}

static size_t layout(const Program *program, const char *source, Line *lines) {
    const char *cursor = source;
    for (size_t i = 0; i < program->count; ++i) {
        const Instruction *ins = &program->items[i];
        lines[i].comments = comments(cursor, source + (ins->position - 1), NULL);
        lines[i].length = ins->end_position - ins->position;
        cursor = source + (ins->end_position - 1);
    }

    // Original field widths are minima. Each expansion can move other targets
    // across a power of ten. Widths only grow and are bounded by size_t.
    int changed;
    do {
        size_t offset = 0;
        for (size_t i = 0; i < program->count; ++i) {
            Line *line = &lines[i];
            if (line->comments > SIZE_MAX - offset) fail(ERR_MEMORY);
            line->offset = offset + line->comments;
            if (line->length >= SIZE_MAX - line->offset) fail(ERR_MEMORY);
            offset = line->offset + line->length + 1;
        }
        changed = 0;
        for (size_t i = 0; i < program->count; ++i) {
            const Instruction *ins = &program->items[i];
            if (!is_jump(ins)) continue;
            size_t needed = JUMP_PREFIX + digits(lines[ins->argument].offset) + JUMP_SUFFIX;
            if (needed > lines[i].length) {
                lines[i].length = needed;
                changed = 1;
            }
        }
    } while (changed);
    // The last entry is the implicit HALT. It has an address but emits no bytes.
    return lines[program->count - 1].offset;
}

static Diagnostic render(const Program *program, const char *source, const Line *lines, char *out) {
    const char *cursor = source;
    for (size_t i = 0; i < program->count; ++i) {
        const Instruction *ins = &program->items[i];
        const Line *line = &lines[i];
        const char *start = source + (ins->position - 1);
        char *dest = out + line->offset;
        comments(cursor, start, dest - line->comments);
        if (!line->length) break;
        if (is_jump(ins)) {
            int width = (int)(line->length - JUMP_PREFIX - JUMP_SUFFIX);
            memcpy(dest, start, JUMP_PREFIX);
            char *address = dest + JUMP_PREFIX;
            int n = snprintf(address, width + 1, "%0*zu", width, lines[ins->argument].offset);
            if (n != width || strstr(address, "200"))
                return (Diagnostic){ERR_FORMAT_TARGET, ins->opcode, ins->position};
            memcpy(address + width, "200", JUMP_SUFFIX);
        } else {
            memcpy(dest, start, line->length);
        }
        dest[line->length] = '\n';
        cursor = source + (ins->end_position - 1);
    }
    return (Diagnostic){0};
}

static Diagnostic verify(const Program *original, const char *output) {
    Program parsed;
    Diagnostic d = parse_program(&parsed, output);
    if (d.code) return d;
    if (parsed.count != original->count) d.code = ERR_FORMAT_TARGET;
    for (size_t i = 0; !d.code && i < original->count; ++i) {
        const Instruction *before = &original->items[i], *after = &parsed.items[i];
        if (before->opcode != after->opcode || (is_jump(before) && before->argument != after->argument))
            d = (Diagnostic){ERR_FORMAT_TARGET, before->opcode, before->position};
    }
    free_program(&parsed);
    return d;
}

char *format_source(FILE *file, char **snapshot) {
    char *source = read_source(file);
    Program program;
    Diagnostic d = parse_program(&program, source);
    if (d.code) {
        free(source);
        fail_at(d.code, d.opcode, d.position);
    }
    Line *lines = calloc(program.count, sizeof(*lines));
    if (!lines) fail(ERR_MEMORY);
    size_t size = layout(&program, source, lines);
    char *output = malloc(size + 1);
    if (!output) fail(ERR_MEMORY);
    output[size] = 0;
    d = render(&program, source, lines, output);
    free(lines);
    if (!d.code) d = verify(&program, output);
    free_program(&program);
    if (d.code) {
        free(source);
        free(output);
        fail_at(d.code, d.opcode, d.position);
    }
    if (!snapshot) {
        free(source);
    } else if (!strcmp(source, output)) {
        *snapshot = NULL;
        free(source);
        free(output);
        return NULL;
    } else {
        *snapshot = source;
    }
    return output;
}

// A shared mapping can change bytes without a new timestamp. Compare a fresh
// stream with the exact bytes parsed, including an EOF check for appended data.
int source_matches(FILE *file, const char *snapshot) {
    char block[8192];
    size_t remaining = strlen(snapshot);
    while (remaining) {
        size_t n = remaining < sizeof(block) ? remaining : sizeof(block);
        if (fread(block, 1, n, file) != n || memcmp(block, snapshot, n)) return 0;
        snapshot += n;
        remaining -= n;
    }
    return fgetc(file) == EOF && !ferror(file);
}

int print_formatted(FILE *file) {
    char *output = format_source(file, NULL);
    size_t size = strlen(output);
#ifdef _WIN32
    // CRT text mode would insert CRs after offsets have been finalized.
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) fail(ERR_WRITE);
#else
    // This command exits after printing. Report EFBIG and EPIPE numerically.
    if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR || signal(SIGPIPE, SIG_IGN) == SIG_ERR)
        fail(ERR_WRITE);
#endif
    size_t written = fwrite(output, 1, size, stdout);
    free(output);
    if (written != size || fflush(stdout) || ferror(stdout)) fail(ERR_WRITE);
    return 0;
}
