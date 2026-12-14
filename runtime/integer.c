// Embedded in generated x86-64 programs. The assembler passes a table of CRT
// functions so the same C implementation works with both ELF and PE imports.
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "../src/diagnostic.h"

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
} Services;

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
    do { c = io->read_char(); } while (space(c));
    bool negative = c == '-';
    if (negative || c == '+') c = io->read_char();
    if (c < '0' || c > '9') return ERR_INPUT;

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
        c = io->read_char();
    } while (c >= '0' && c <= '9');
    if (c != EOF && !space(c)) {
        io->release(n);
        return ERR_INPUT;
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

// Internal SysV calling convention on both targets. Only calls through
// Services cross into the platform CRT. The emitter handles stack depth.
#ifndef CHARLESS_PORTABLE
__attribute__((section(".text.entry")))
#endif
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
            if (b->negative) io->write_char('-');
            if (!b->len) io->write_char('0');
            for (size_t i = b->len; i; --i) io->write_char('0' + b->digit[i-1]);
            io->write_char('\n');
            break;
        case 40: *top = low_word(b); break;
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
