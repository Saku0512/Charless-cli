#ifndef CHARLESS_RUN_H
#define CHARLESS_RUN_H

#include <stddef.h>
#include <stdio.h>
#include "tokenizer.h"

// CLI commands use the two hex digits of their ASCII initial.
#define CHARLESS_ASSEMBLY_COMMAND "61"
#define CHARLESS_CHECK_COMMAND "63"
#define CHARLESS_DISASSEMBLE_COMMAND "64"
#define CHARLESS_FORMAT_COMMAND "66"
#define CHARLESS_HELP_COMMAND "68"
#define CHARLESS_VERSION_COMMAND "76"
#define CHARLESS_INTERACTIVE_COMMAND "69"
#define CHARLESS_RUN_COMMAND "72"
#define CHARLESS_TRACE_COMMAND "74"
#define CHARLESS_WRITE_OPTION "77"

#ifdef _WIN32
typedef wchar_t SourceChar;
int source_device_path(const wchar_t *path);
#else
typedef char SourceChar;
#endif
typedef struct {
    SourceChar *input;
    SourceChar *output;
} AssemblyArguments;

// Help/version return 0 on success, -1 for any other first argument.
int info_command(int argc, SourceChar *const *argv);

// Parse only the numeric assembly command, shared by both native frontends.
AssemblyArguments assembly_arguments(SourceChar *const *args);
int legacy_assembly_requested(SourceChar *const *args);
// Caller owns the basename, or NULL on failure. For foo.63 this is foo.s.
SourceChar *assembly_default_output(const SourceChar *input);
// Also protects every potential implicit basename output on argument errors.
_Noreturn void assembly_command_error(SourceChar *const *args, int code);
// Protect explicit and default executable paths on malformed compile arguments.
_Noreturn void compile_command_error(SourceChar *const *args, int code);
// Suppress diagnostics if stderr aliases any protected path, and reject a
// stdout status stream if it aliases one of those paths.
void guard_diagnostic_paths(SourceChar *const *paths);
void guard_status_stream(SourceChar *const *paths);
// Recheck the identity of the opened input, including a changed path.
void guard_input_streams(FILE *file, int status);
// Protect input and output paths from inherited diagnostic/status streams.
// Call before opening or creating files; legacy -s uses the same protection.
void guard_assembly_streams(SourceChar *const *paths);
// Pass all possible input and output arguments (null terminated).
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
int trace_source(FILE *file);
int trace_program(const Program *program);
int run_interactive(int argc);
int interactive_command(int argc, SourceChar *const *argv);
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
