#ifndef CHARLESS_RUN_H
#define CHARLESS_RUN_H

#include <stddef.h>
#include <stdio.h>
#include "tokenizer.h"

// CLI commands use the two hex digits of their ASCII initial.
#define CHARLESS_CHECK_COMMAND "63"
#define CHARLESS_DISASSEMBLE_COMMAND "64"
#define CHARLESS_FORMAT_COMMAND "66"
#define CHARLESS_INTERACTIVE_COMMAND "69"
#define CHARLESS_RUN_COMMAND "72"
#define CHARLESS_WRITE_OPTION "77"

#ifdef _WIN32
typedef wchar_t SourceChar;
int source_device_path(const wchar_t *path);
#else
typedef char SourceChar;
#endif
// Pass all read-only command arguments (null terminated), or NULL otherwise.
_Noreturn void source_command_error(SourceChar *const *source_args, int code);
// Open only regular files. Nonregular inputs are rejected without waiting for a writer.
FILE *open_regular_input(const SourceChar *path, SourceChar *const *source_args);
Diagnostic read_source_data(FILE *file, char **source);

// Copy handwritten assembly as raw bytes. Consumes both streams, returning an error code.
int copy_assembly(FILE *input, FILE *output);
char *read_source(FILE *file);
int check_source(FILE *file);
int disassemble_source(FILE *file);
int run_source(FILE *file);
int run_interactive(int argc);
// Consumes file. For overwrite, pass &snapshot to receive the original bytes
// alongside the result. Both are caller-owned, or both NULL if unchanged.
char *format_source(FILE *file, char **snapshot);
Diagnostic format_source_data(FILE *file, char **snapshot, char **result);
int source_matches(FILE *file, const char *snapshot);
int print_formatted(FILE *file);
#ifndef _WIN32
int format_in_place(const char *path);
int source_command(int argc, char **argv);
#endif

#endif
