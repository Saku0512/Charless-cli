#ifndef CHARLESS_RUN_H
#define CHARLESS_RUN_H

#include <stdio.h>

// CLI commands use the two hex digits of their ASCII initial.
#define CHARLESS_FORMAT_COMMAND "66"
#define CHARLESS_RUN_COMMAND "72"
#define CHARLESS_WRITE_OPTION "77"

char *read_source(FILE *file);
int run_source(FILE *file);
// Consumes file. Returns owned, verified bytes, or NULL if unchanged and requested.
char *format_source(FILE *file, int skip_unchanged);
int print_formatted(FILE *file);
#ifndef _WIN32
int format_in_place(const char *path);
int source_command(int argc, char **argv);
#endif

#endif
