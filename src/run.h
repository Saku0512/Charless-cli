#ifndef CHARLESS_RUN_H
#define CHARLESS_RUN_H

#include <stddef.h>
#include <stdio.h>

// CLI commands use the two hex digits of their ASCII initial.
#define CHARLESS_CHECK_COMMAND "63"
#define CHARLESS_DISASSEMBLE_COMMAND "64"
#define CHARLESS_FORMAT_COMMAND "66"
#define CHARLESS_INTERACTIVE_COMMAND "69"
#define CHARLESS_RUN_COMMAND "72"
#define CHARLESS_WRITE_OPTION "77"

#ifdef _WIN32
typedef wchar_t SourceChar;
#else
typedef char SourceChar;
#endif
// Pass the null-terminated arguments after 64, or NULL for other commands.
_Noreturn void source_command_error(SourceChar *const *listing_args, int code);

char *read_source(FILE *file);
int check_source(FILE *file);
int disassemble_source(FILE *file);
int run_source(FILE *file);
int run_interactive(int argc);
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
