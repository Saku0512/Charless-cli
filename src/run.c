#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include "run.h"
#include "vm.h"
#include "utils.h"
#include <string.h>

char *read_source(FILE *file) {
    if (!file) fail(ERR_OPEN_INPUT);
    if (fseek(file, 0, SEEK_END)) fail(ERR_READ);
    long len = ftell(file);
    if (len < 0 || fseek(file, 0, SEEK_SET)) fail(ERR_READ);
    char *code = malloc((size_t)len + 1);
    if (!code) fail(ERR_MEMORY);
    size_t n = fread(code, 1, (size_t)len, file);
    if (fclose(file) || n != (size_t)len) {
        free(code);
        fail(ERR_READ);
    }
    char *nul = memchr(code, 0, n);
    if (nul) {
        size_t pos = (size_t)(nul - code) + 1;
        free(code);
        fail_at(ERR_DIGIT, 0, pos);
    }
    code[n] = 0;
    return code;
}

static Program load_program(FILE *file) {
    char *code = read_source(file);
    Program program;
    Diagnostic d = parse_program(&program, code);
    free(code);
    if (d.code) fail_at(d.code, d.opcode, d.position);
    return program;
}

int check_source(FILE *file) {
    Program program = load_program(file);
    free_program(&program);
    return 0;
}

int run_source(FILE *file) {
    Program program = load_program(file);
    VM *vm = vm_create(&program, getchar, putchar);
    if (!vm) {
        free_program(&program);
        fail(ERR_MEMORY);
    }
    while (vm_step(vm) == VM_RUNNING) {}
    Diagnostic d = vm_location(vm);
    vm_destroy(vm);
    free_program(&program);
    if (d.code) fail_at(d.code, d.opcode, d.position);
    return 0;
}

#ifndef _WIN32
// read_source needs a seekable file. Do not wait for a FIFO writer just to
// reject the stream, and inspect the opened file rather than a path lookup.
static FILE *open_regular_input(const char *path) {
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) fail(ERR_OPEN_INPUT);
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        close(fd);
        fail(ERR_READ);
    }
    FILE *file = fdopen(fd, "rb");
    if (!file) {
        close(fd);
        fail(ERR_OPEN_INPUT);
    }
    return file;
}

int source_command(int argc, char **argv) {
    if (argc < 2) fail(ERR_NO_INPUT);
    int check = !strcmp(argv[1], CHARLESS_CHECK_COMMAND);
    int format = !strcmp(argv[1], CHARLESS_FORMAT_COMMAND);
    if (!check && !format && strcmp(argv[1], CHARLESS_RUN_COMMAND)) fail(ERR_RUN_MODE);
    int write = format && argc > 2 && !strcmp(argv[2], CHARLESS_WRITE_OPTION);
    int first = 2 + write;
    if (argc <= first) fail(ERR_NO_INPUT);
    for (int i = first; i < argc; ++i)
        if (!strcmp(argv[i], "-s") || !strcmp(argv[i], "-o") || ends_with(argv[i], ".s"))
            fail(ERR_RUN_MODE);
    if (argc > first + 1) fail(ERR_MULTIPLE_INPUTS);
    if (!ends_with(argv[first], ".63")) fail(ERR_EXTENSION);
    if (write) return format_in_place(argv[first]);
    if (check) return check_source(open_regular_input(argv[first]));
    if (format) return print_formatted(open_regular_input(argv[first]));
    return run_source(fopen(argv[first], "rb"));
}

#ifdef CHARLESS_VM_ONLY
int main(int argc, char **argv) {
    return source_command(argc, argv);
}
#endif
#endif
