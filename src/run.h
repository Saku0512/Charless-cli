#ifndef CHARLESS_RUN_H
#define CHARLESS_RUN_H

#include <stdio.h>

// CLI commands use the two hex digits of their ASCII initial ('r' = 0x72).
#define CHARLESS_RUN_COMMAND "72"

char *read_source(FILE *file);
int run_source(FILE *file);
int run_command(int argc, char **argv);

#endif
