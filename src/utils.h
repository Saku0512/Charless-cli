#ifndef UTILS_H
#define UTILS_H

#include <stdio.h>
#include "diagnostic.h"

int ends_with(const char *str, const char *suffix);
int prepare_source_output(FILE *stream);
// A control input file must never alias either inherited output stream.
int control_streams_safe(void);
// Informational native compiler status after a successful publication.
void report_compile_status(const char *message, const char *path);
// Remember an unsafe diagnostic destination for the remainder of the command.
void suppress_diagnostic_output(void);
// Only call after validating the diagnostic destination and acquiring its lock.
_Noreturn void exit_with_diagnostic(enum ErrorCode code, int opcode, size_t position);

#endif // UTILS_H
