#ifndef CHARLESS_LINUX_INPUT_H
#define CHARLESS_LINUX_INPUT_H

#include <stdio.h>
#include <termios.h>
#include <unistd.h>
#include "../src/input.h"

// Linux N_TTY delivers at most one canonical record per read: up to 4095
// data bytes plus a delimiter. The driver discards further data silently.
// VEOF is not returned; VLNEXT can quote a delimiter so its byte value
// alone cannot distinguish a complete record from a truncated prefix.
// Reject every ambiguous record BEFORE exposing even its first byte.
static inline int linux_canonical_record_ambiguous(tcflag_t flags, size_t n) {
    return (flags & ICANON) && n >= LINUX_CANONICAL_RECORD_LIMIT;
}

// Never change the caller's terminal settings or file status flags.
typedef struct {
    unsigned char data[LINUX_CANONICAL_RECORD_LIMIT + 1];
    size_t next, end;
    int eof;
} LinuxInput;

static inline int read_linux_input(LinuxInput *input,
                            ssize_t (*read_fd)(int, void *, size_t),
                            int (*attributes)(int, struct termios *)) {
    if (input->eof) return EOF;
    if (input->next == input->end) {
        struct termios settings;
        tcflag_t flags = attributes(STDIN_FILENO, &settings) ? 0 : settings.c_lflag;
        ssize_t n = read_fd(STDIN_FILENO, input->data, sizeof input->data);
        if (n < 0) return VM_READ_ERROR;
        if (!n) {
            input->eof = 1;
            return EOF;
        }
        if (linux_canonical_record_ambiguous(flags, (size_t)n))
            return VM_READ_TERMINAL_LINE;
        input->next = 0;
        input->end = (size_t)n;
    }
    return input->data[input->next++];
}

#endif
