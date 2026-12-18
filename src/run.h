#ifndef CHARLESS_RUN_H
#define CHARLESS_RUN_H

#include <stdio.h>

// CLI commands use the two hex digits of their ASCII initial.
#define CHARLESS_CHECK_COMMAND "63"
#define CHARLESS_DISASSEMBLE_COMMAND "64"
#define CHARLESS_FORMAT_COMMAND "66"
#define CHARLESS_RUN_COMMAND "72"
#define CHARLESS_WRITE_OPTION "77"

char *read_source(FILE *file);
int check_source(FILE *file);
// Report argument and open errors before a source stream is available.
_Noreturn void source_command_error(int disassemble, int code);
int disassemble_source(FILE *file);
int run_source(FILE *file);
// Consumes file. For overwrite, pass &snapshot to receive the original bytes
// alongside the result. Both are caller-owned, or both NULL if unchanged.
char *format_source(FILE *file, char **snapshot);
int source_matches(FILE *file, const char *snapshot);
int print_formatted(FILE *file);
#ifndef _WIN32
int format_in_place(const char *path);
int source_command(int argc, char **argv);
#endif

#endif
