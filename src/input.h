#ifndef CHARLESS_INPUT_H
#define CHARLESS_INPUT_H

#define LINUX_CANONICAL_RECORD_LIMIT 4095

// A byte source returns an unsigned byte (0..255), EOF for a genuine end
// of input, or one of the following negative values for a failed read.
enum VMReadStatus {
    VM_READ_ERROR = -2,
    VM_READ_TERMINAL_LINE = -3
};

#endif
