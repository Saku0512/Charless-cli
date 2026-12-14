#ifndef CHARLESS_RUN_H
#define CHARLESS_RUN_H

#include <stdio.h>

char *read_source(FILE *file);
int run_source(FILE *file);
int run_command(int argc, char **argv);

#endif
