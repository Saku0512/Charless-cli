#ifndef CHARLESS_LINUX_INPUT_H
#define CHARLESS_LINUX_INPUT_H

#include <stdio.h>
#include <termios.h>
#include <unistd.h>
#include "../src/input.h"

// Linux N_TTY delivers at most one canonical record per read: up to 4095
// data bytes plus a delimiter. The driver discards further data silently.
// Keep the record boundary and validate it BEFORE exposing even its first
// token. Never change the caller's terminal settings or file status flags.
typedef struct {
    unsigned char data[4096];
    size_t next, end;
    int eof;
} LinuxInput;

static inline int read_linux_input(LinuxInput *input,
                            ssize_t (*read_fd)(int, void *, size_t),
                            int (*attributes)(int, struct termios *)) {
    if (input->eof) return EOF;
    if (input->next == input->end) {
        struct termios settings;
        int canonical = !attributes(STDIN_FILENO, &settings) &&
                        (settings.c_lflag & ICANON);
        ssize_t n = read_fd(STDIN_FILENO, input->data, sizeof input->data);
        if (n < 0) return VM_READ_ERROR;
        if (!n) {
            input->eof = 1;
            return EOF;
        }
        if (canonical && n >= (ssize_t)sizeof input->data - 1) {
            unsigned char last = input->data[n - 1];
            // Allow 4094 bytes followed by a real delimiter. VEOF is not
            // included in a record, so 4095 data bytes without a delimiter
            // are also ambiguous and must not become a numeric token.
            int delimiter = last == '\n' ||
                (settings.c_cc[VEOL] != _POSIX_VDISABLE && last == settings.c_cc[VEOL]) ||
                ((settings.c_lflag & IEXTEN) && settings.c_cc[VEOL2] != _POSIX_VDISABLE &&
                 last == settings.c_cc[VEOL2]);
            // A quoted VEOL may be data. Only a whitespace delimiter also
            // ends the Charless token, irrespective of terminal quoting.
            int whitespace = last == ' ' || (last >= '\t' && last <= '\r');
            if (n == (ssize_t)sizeof input->data || !delimiter || !whitespace)
                return VM_READ_TERMINAL_LINE;
        }
        input->next = 0;
        input->end = (size_t)n;
    }
    return input->data[input->next++];
}

#endif
