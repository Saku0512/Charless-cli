#ifndef LINKER_H
#define LINKER_H

// Linux native compilation keeps a directory handle for each private stage.
// GCC only sees paths relative to inherited handles, never mutable names.
typedef struct {
    int parent, fd;
    char name[32];
} CompileStage;

#define COMPILE_STAGE_INIT {.parent = -1, .fd = -1}

// Hold the initially inspected parent, source and output inodes. A leaf and
// its followed target can be different (ordinary or dangling symlink).
typedef struct {
    int parent, source, leaf, target;
    char *parent_path;
    const char *path, *base;
} CompileDestination;

#define COMPILE_DESTINATION_INIT {.parent = -1, .source = -1, .leaf = -1, .target = -1}

int prepare_compile_destination(CompileDestination *dest, int source,
                                const char *output, int assembly);
void close_compile_destination(CompileDestination *dest);
int create_compile_stage(CompileStage *stage, const char *parent);
int create_output_stage(CompileStage *stage, const CompileDestination *dest);
void remove_compile_stage(CompileStage *stage, const char *file);
int publish_compile_stage(CompileStage *stage, const char *file, const CompileDestination *dest);
void link_assembly(CompileStage *input, const CompileDestination *dest);

#endif // LINKER_H
