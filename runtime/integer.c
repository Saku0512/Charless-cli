#if !defined(CHARLESS_PORTABLE) && !defined(CHARLESS_PE64)
#define _POSIX_C_SOURCE 200809L
#endif
// Embedded in generated x86-64 programs. The assembler passes a table of CRT
// functions so the same C implementation works with both ELF and PE imports.
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "../src/diagnostic.h"
#include "../src/input.h"

#if !defined(CHARLESS_PORTABLE) && !defined(CHARLESS_PE64)
#define CHARLESS_LINUX_NATIVE_INPUT
#include "linux_input.h"
#endif

#if defined(CHARLESS_PE64) && !defined(CHARLESS_PORTABLE)
#define CRT __attribute__((ms_abi))
#else
#define CRT
#endif

typedef struct {
    void *(CRT *allocate)(size_t, size_t); // calloc
    void (CRT *release)(void *);
    int (CRT *read_char)(void);
    int (CRT *write_char)(int);
    int (CRT *flush)(void *); // optional; native passes fflush(NULL)
#ifdef CHARLESS_LINUX_NATIVE_INPUT
    LinuxInput *input;
    ssize_t (*read_fd)(int, void *, size_t);
    int (*attributes)(int, struct termios *);
#endif
} Services;

static int read_input(const Services *io) {
#ifdef CHARLESS_LINUX_NATIVE_INPUT
    // The ELF runtime owns the same canonical-record adapter as 63 72.
    return read_linux_input(io->input, io->read_fd, io->attributes);
#else
    return io->read_char();
#endif
}

static int input_error(int c) {
    return c == VM_READ_TERMINAL_LINE ? ERR_TERMINAL_LINE : ERR_INPUT;
}

// Each stack slot and initialized variable owns its value. Decimal digits
// are stored least significant first. Zero has no digits and no sign.
typedef struct {
    size_t len;
    bool negative;
    unsigned char digit[];
} Integer;

static Integer *create(const Services *io, size_t capacity) {
    if (capacity > SIZE_MAX - sizeof(Integer)) return NULL;
    return io->allocate(1, sizeof(Integer) + capacity);
}

static void normalize(Integer *n) {
    while (n->len && !n->digit[n->len - 1]) --n->len;
    if (!n->len) n->negative = false;
}

static Integer *copy(const Services *io, const Integer *src) {
    Integer *n = create(io, src ? src->len : 0);
    if (n && src) {
        n->negative = src->negative;
        n->len = src->len;
        for (size_t i = 0; i < n->len; ++i) n->digit[i] = src->digit[i];
    }
    return n;
}

static Integer *from_word(const Services *io, uint64_t word) {
    Integer *n = create(io, 20);
    if (!n) return NULL;
    while (word) {
        n->digit[n->len++] = word % 10;
        word /= 10;
    }
    return n;
}

static uintptr_t low_word(const Integer *n) {
    uintptr_t word = 0;
    for (size_t i = n->len; i; --i) word = word * 10 + n->digit[i - 1];
    return n->negative ? 0 - word : word;
}

// Commit an output instruction only after its complete byte sequence and
// any buffered bytes reach the sink. A callback without buffering may leave
// flush unset (e.g. the browser worker).
static int finish_output(const Services *io) {
    return io->flush && io->flush(NULL) != 0 ? ERR_WRITE : 0;
}

static int write_bytes(const Services *io, const unsigned char *data, size_t len) {
    if (!len) return 0; // An empty literal does not use the output device.
    for (size_t i = 0; i < len; ++i)
        if (io->write_char(data[i]) == EOF) return ERR_WRITE;
    return finish_output(io);
}

static int write_newline(const Services *io) {
    if (io->write_char('\n') == EOF) return ERR_WRITE;
    return finish_output(io);
}

#include "heap.h"

static Integer *literal(const Services *io, const char *digits) {
    size_t len = 0;
    while (digits[len]) ++len;
    Integer *n = create(io, len);
    if (n) {
        for (size_t i = 0; i < len; ++i) n->digit[i] = digits[len - 1 - i] - '0';
        n->len = len;
        normalize(n);
    }
    return n;
}

static bool space(int c) {
    return c == ' ' || (c >= '\t' && c <= '\r');
}

static int read_integer(const Services *io, uintptr_t *slot) {
    int c;
    do { c = read_input(io); } while (space(c));
    bool negative = c == '-';
    if (negative || c == '+') c = read_input(io);
    if (c < '0' || c > '9') return input_error(c);

    size_t capacity = 32;
    Integer *n = create(io, capacity);
    if (!n) return ERR_MEMORY;
    do {
        if (n->len == capacity) {
            Integer *larger = capacity <= SIZE_MAX/2 ? create(io, capacity * 2) : NULL;
            if (!larger) {
                io->release(n);
                return ERR_MEMORY;
            }
            for (size_t i = 0; i < capacity; ++i) larger->digit[i] = n->digit[i];
            larger->len = capacity;
            capacity *= 2;
            io->release(n);
            n = larger;
        }
        n->digit[n->len++] = c - '0';
        c = read_input(io);
    } while (c >= '0' && c <= '9');
    if (c != EOF && !space(c)) {
        io->release(n);
        return input_error(c);
    }
    for (size_t i = 0; i < n->len / 2; ++i) {
        unsigned char temp = n->digit[i];
        n->digit[i] = n->digit[n->len - 1 - i];
        n->digit[n->len - 1 - i] = temp;
    }
    n->negative = negative;
    normalize(n);
    *slot = (uintptr_t)n;
    return 0;
}

static int compare_abs(const Integer *a, const Integer *b) {
    if (a->len != b->len) return a->len < b->len ? -1 : 1;
    for (size_t i = a->len; i; --i) {
        int diff = a->digit[i - 1] - b->digit[i - 1];
        if (diff) return diff;
    }
    return 0;
}

// a and b are magnitudes with a >= b. The destination may alias a.
static void subtract_abs(Integer *out, const Integer *a, const Integer *b) {
    int borrow = 0;
    for (size_t i = 0; i < a->len; ++i) {
        int d = a->digit[i] - borrow - (i < b->len ? b->digit[i] : 0);
        borrow = d < 0;
        out->digit[i] = d + 10 * borrow;
    }
    out->len = a->len;
    normalize(out);
}

static Integer *add(const Services *io, const Integer *a, const Integer *b) {
    if (compare_abs(a, b) < 0) return add(io, b, a);
    Integer *n = create(io, a->len + 1);
    if (!n) return NULL;
    n->negative = a->negative;
    if (a->negative != b->negative) {
        subtract_abs(n, a, b);
    } else {
        unsigned carry = 0;
        for (size_t i = 0; i < a->len; ++i) {
            unsigned d = a->digit[i] + carry + (i < b->len ? b->digit[i] : 0);
            n->digit[n->len++] = d % 10;
            carry = d / 10;
        }
        if (carry) n->digit[n->len++] = carry;
    }
    return n;
}

static Integer *multiply(const Services *io, const Integer *a, const Integer *b) {
    if (!a->len || !b->len) return create(io, 0);
    if (a->len > SIZE_MAX - b->len) return NULL;
    Integer *n = create(io, a->len + b->len);
    if (!n) return NULL;
    n->negative = a->negative != b->negative;
    n->len = a->len + b->len;
    for (size_t i = 0; i < a->len; ++i) {
        unsigned carry = 0;
        for (size_t j = 0; j < b->len; ++j) {
            unsigned d = n->digit[i+j] + a->digit[i] * b->digit[j] + carry;
            n->digit[i+j] = d % 10;
            carry = d / 10;
        }
        n->digit[i+b->len] = carry;
    }
    return n;
}

// Long division. Before each new digit r < |b|, so each quotient digit
// requires at most nine subtractions. Truncate toward zero as x86 idiv did.
static Integer *divide(const Services *io, const Integer *a, const Integer *b, bool mod) {
    Integer *q = create(io, a->len);
    Integer *r = create(io, b->len + 1);
    if (!q || !r) {
        io->release(q);
        io->release(r);
        return NULL;
    }
    q->len = a->len;
    for (size_t i = a->len; i; --i) {
        for (size_t j = r->len; j; --j) r->digit[j] = r->digit[j-1];
        r->digit[0] = a->digit[i-1];
        ++r->len;
        normalize(r);
        while (compare_abs(r, b) >= 0) {
            subtract_abs(r, r, b);
            ++q->digit[i-1];
        }
    }
    q->negative = a->negative != b->negative;
    r->negative = a->negative;
    io->release(mod ? q : r);
    return mod ? r : q;
}

static Integer *binary(const Services *io, int op, Integer *a, Integer *b) {
    switch (op) {
        case 601:
            if (b->len) b->negative = !b->negative;
            // fall through
        case 600: return add(io, a, b);
        case 602: return multiply(io, a, b);
        case 603: case 604: return divide(io, a, b, op == 604);
    }
    int cmp = a->negative != b->negative ? (a->negative ? -1 : 1)
            : a->negative ? compare_abs(b, a) : compare_abs(a, b);
    bool value = op == 801 ? cmp != 0 : op == 802 ? cmp > 0 :
                 op == 803 ? cmp < 0 : op == 804 ? cmp >= 0 : cmp <= 0;
    return from_word(io, value);
}

// The operand slots are topmost first. On failure no value ownership changes.
int integer_op(const Services *io, int op, uintptr_t *top, uintptr_t arg) {
    Integer *b = (Integer *)top[0];
    Integer *n = NULL;
    switch (op) {
        case 30: case 102: case 800:
            return string_op(io, (Heap *)arg, op, top);
        case 520: case 521: case 522: case 523: case 524:
            return heap_op(io, (Heap *)arg, op, top);
        case 100: n = from_word(io, arg); break;
        case 101: return read_integer(io, top);
        case 500: n = literal(io, (const char *)arg); break;
        case 510: {
            uintptr_t *slot = (uintptr_t *)arg;
            io->release((Integer *)*slot);
            *slot = *top;
            return 0;
        }
        case 511: n = copy(io, (Integer *)*(uintptr_t *)arg); break;
        case 20:
            if (b->negative && io->write_char('-') == EOF) return ERR_WRITE;
            if (!b->len && io->write_char('0') == EOF) return ERR_WRITE;
            for (size_t i = b->len; i; --i)
                if (io->write_char('0' + b->digit[i-1]) == EOF) return ERR_WRITE;
            if (write_newline(io)) return ERR_WRITE;
            break;
        case 40:
            if (io->write_char((unsigned char)low_word(b)) == EOF || finish_output(io))
                return ERR_WRITE;
            break;
        case 701: case 702: *top = b->len != 0; break;
        case 501: break;
        case 600: case 601: case 602: case 603: case 604:
        case 801: case 802: case 803: case 804: case 805: {
            if ((op == 603 || op == 604) && !b->len)
                return op == 603 ? ERR_DIV_ZERO : ERR_MOD_ZERO;
            Integer *a = (Integer *)top[1];
            n = binary(io, op, a, b);
            // Preserve both operands for inspection and teardown on failure.
            if (!n) {
                if (op == 601 && b->len) b->negative = !b->negative;
                return ERR_MEMORY;
            }
            io->release(a);
            ++top;
            break;
        }
        default: return ERR_UNKNOWN_OPCODE;
    }
    io->release(b);
    if (op == 20 || op == 40 || op == 501 || op == 701 || op == 702)
        return 0;
    if (!n) return ERR_MEMORY;
    normalize(n);
    *top = (uintptr_t)n;
    return 0;
}

// Decode a complete whitespace-delimited encoded token by byte count, not
// C-string length. A raw NUL is invalid; the encoded byte 10 is valid.
// Even an overlong token is consumed to its real delimiter.
static int read_bytes(const Services *io, int op, uintptr_t *arg) {
    unsigned char token[1023];
    size_t n = 0;
    bool overflow = false;
    int c;
    do { c = read_input(io); } while (space(c));
    if (c < 0) return input_error(c);
    while (c >= 0 && !space(c)) {
        if (n < sizeof token) token[n++] = (unsigned char)c;
        else overflow = true;
        c = read_input(io);
    }
    if (c < 0 && c != EOF) return input_error(c);
    if (overflow) return ERR_INPUT;

    size_t pos = 0, used = 0;
    Heap *heap = (Heap *)*arg;
    while (pos < n) {
        int digits = token[pos++] - '0';
        if (digits < 1 || digits > 9 || (size_t)digits > n - pos)
            return ERR_INPUT;
        unsigned value = 0;
        while (digits--) {
            int d = token[pos++] - '0';
            if (d < 0 || d > 9) return ERR_INPUT;
            value = value * 10 + (unsigned)d;
        }
        if (value > 255) return ERR_INPUT;
        if (op == 100) {
            if (pos != n) return ERR_INPUT;
            *arg = value;
            return 0;
        }
        heap->input[used++] = (char)value;
    }
    heap->input[used] = 0;
    return 0;
}

// Both execution engines grow their operand stack on the heap. Host stack
// depth is now independent of the number of Charless values in the program.
typedef struct {
    uintptr_t *items;
    size_t depth, capacity;
} OperandStack;

static int stack_reserve(const Services *io, OperandStack *stack) {
    if (stack->depth < stack->capacity) return 0;
    if (stack->capacity > SIZE_MAX / sizeof(uintptr_t) / 2)
        return ERR_STACK_OVERFLOW;
    size_t capacity = stack->capacity ? stack->capacity * 2 : 32;
    uintptr_t *items = io->allocate(capacity, sizeof(*items));
    if (!items) return ERR_MEMORY;
    for (size_t i = 0; i < stack->depth; ++i) items[i] = stack->items[i];
    io->release(stack->items);
    stack->items = items;
    stack->capacity = capacity;
    return 0;
}

// The shared numeric runtime expects a zero slot for a push. Work on local
// slots and only commit them to the main operand stack after a successful call.
static int stack_step(const Services *io, OperandStack *stack, int op,
                      uintptr_t arg, unsigned inputs, unsigned outputs, bool *branch) {
    if (stack->depth < inputs) return ERR_STACK_UNDERFLOW;
    if (outputs > inputs) {
        int err = stack_reserve(io, stack);
        if (err) return err;
    }
    if (op == 100 || op == 102) {
        int err = read_bytes(io, op, &arg);
        if (err) return err;
    }
    uintptr_t slots[2] = {0};
    for (unsigned i = 0; i < inputs; ++i)
        slots[i] = stack->items[stack->depth - 1 - i];
    int err = integer_op(io, op, slots, arg);
    if (err) return err;
    stack->depth -= inputs;
    if (outputs) stack->items[stack->depth++] = slots[inputs == 2];
    *branch = (op == 701 && !slots[0]) || (op == 702 && slots[0]);
    return 0;
}

#ifndef CHARLESS_PORTABLE
#include "native_diagnostic.h"

_Static_assert(sizeof(OperandStack) == 24, "operand state layout must match the emitter");
// Internal SysV ABI on both targets. The emitted code supplies stack effects
// from the parsed instruction; 010 instead supplies its byte length in outputs.
// Return -1 for a taken branch, 0 for success, or a positive diagnostic code.
__attribute__((section(".text.entry")))
int native_op(const Services *io, int op, OperandStack *stack, uintptr_t arg,
              unsigned inputs, size_t outputs) {
    // -1 is an emitter-only entry, never a parsed Charless opcode.
    if (op == -1) {
        native_diagnostic((const NativeDiagnosticIO *)io, (int)inputs, outputs, arg);
        return 0;
    }
    if (op == 10) return write_bytes(io, (const unsigned char *)arg, outputs);
    if (op == 210) return write_newline(io);
    bool branch = false;
    int err = stack_step(io, stack, op, arg, inputs, (unsigned)outputs, &branch);
    return err ? err : branch ? -1 : 0;
}
#endif
