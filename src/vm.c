#include "vm.h"
#define CHARLESS_PORTABLE
#include "../runtime/integer.c"

struct VM {
    const Program *program;
    size_t pc, depth, capacity;
    uintptr_t *stack;
    uintptr_t variables[MEMORY_SIZE];
    Heap heap;
    Services io;
    VMStatus status;
    int error;
};

VM *vm_create(const Program *program, int (*read_char)(void), int (*write_char)(int)) {
    VM *vm = calloc(1, sizeof(*vm));
    if (vm) {
        vm_set_program(vm, program);
        vm->io = (Services){calloc, free, read_char, write_char};
    }
    return vm;
}

void vm_set_program(VM *vm, const Program *program) {
    vm->program = program;
    vm->pc = 0;
    vm->status = program ? VM_RUNNING : VM_HALTED;
    vm->error = 0;
}

void vm_destroy(VM *vm) {
    if (!vm) return;
    while (vm->heap.head) discard(&vm->io, &vm->heap.head, 0);
    for (size_t i = 0; i < MEMORY_SIZE; ++i) free((void *)vm->variables[i]);
    for (size_t i = 0; i < vm->depth; ++i) free((void *)vm->stack[i]);
    free(vm->stack);
    free(vm);
}

// Match the native %1023s token and its length-prefixed byte decoder.
static int input_bytes(VM *vm, int op, uintptr_t *arg) {
    char token[1024];
    int c;
    do { c = vm->io.read_char(); } while (space(c));
    if (c == EOF) return ERR_INPUT;
    size_t n = 0;
    while (c != EOF && !space(c)) {
        token[n++] = (char)c;
        if (n == sizeof token - 1) break;
        c = vm->io.read_char();
    }
    token[n] = 0;
    const char *s = token;
    size_t used = 0;
    do {
        if (*s < '1' || *s > '9') return ERR_INPUT;
        int digits = *s++ - '0', value = 0;
        while (digits--) {
            if (*s < '0' || *s > '9') return ERR_INPUT;
            value = value * 10 + (*s++ - '0');
        }
        if (value > 255) return ERR_INPUT;
        if (op == 100) {
            *arg = (uintptr_t)value;
            return *s ? ERR_INPUT : 0;
        }
        vm->heap.input[used++] = (char)value;
    } while (*s);
    vm->heap.input[used] = 0;
    return 0;
}

static int execute(VM *vm, const Instruction *ins, size_t *next) {
    int op = ins->opcode;
    if (vm->depth < ins->inputs) return ERR_STACK_UNDERFLOW;
    if (vm->depth == vm->capacity && ins->outputs > ins->inputs) {
        if (vm->capacity > SIZE_MAX / sizeof(uintptr_t) / 2) return ERR_STACK_OVERFLOW;
        size_t capacity = vm->capacity ? vm->capacity * 2 : 32;
        uintptr_t *stack = realloc(vm->stack, capacity * sizeof(*stack));
        if (!stack) return ERR_MEMORY;
        vm->stack = stack;
        vm->capacity = capacity;
    }

    uintptr_t arg = (uintptr_t)&vm->heap;
    switch (op) {
        case 10:
            for (size_t i = 0; i < ins->length; ++i)
                vm->io.write_char((unsigned char)ins->data[i]);
            return 0;
        case 210: vm->io.write_char('\n'); return 0;
        case 700: *next = ins->argument; return 0;
        case 100: case 102:
            if (input_bytes(vm, op, &arg)) return ERR_INPUT;
            break;
        case 500: arg = (uintptr_t)ins->data; break;
        case 510: case 511: arg = (uintptr_t)&vm->variables[ins->argument]; break;
    }

    // The shared runtime expects a downward-growing operand stack, with
    // a zero slot for pushes. Commit ownership only after a successful call.
    uintptr_t slots[2] = {0};
    for (unsigned i = 0; i < ins->inputs; ++i)
        slots[i] = vm->stack[vm->depth - 1 - i];
    int err = integer_op(&vm->io, op, slots, arg);
    if (err) return err;
    vm->depth -= ins->inputs;
    if (ins->outputs) vm->stack[vm->depth++] = slots[ins->inputs == 2];
    if (op == 40) vm->io.write_char((unsigned char)slots[0]);
    if ((op == 701 && !slots[0]) || (op == 702 && slots[0])) *next = ins->argument;
    return 0;
}

VMStatus vm_step(VM *vm) {
    if (vm->status != VM_RUNNING) return vm->status;
    const Instruction *ins = vm_instruction(vm);
    if (!ins->opcode) return vm->status = VM_HALTED;
    size_t next = vm->pc + 1;
    vm->error = execute(vm, ins, &next);
    if (vm->error) return vm->status = VM_ERROR;
    vm->pc = next;
    return VM_RUNNING;
}

const Instruction *vm_instruction(const VM *vm) {
    return vm->program ? &vm->program->items[vm->pc] : NULL;
}

Diagnostic vm_location(const VM *vm) {
    const Instruction *ins = vm_instruction(vm);
    if (!ins) return (Diagnostic){0};
    return (Diagnostic){vm->error, ins->opcode, ins->position};
}

size_t vm_depth(const VM *vm) {
    return vm->depth;
}

static size_t decimal(const Integer *n, char *buf, size_t size) {
    size_t needed = n && n->len ? n->len + n->negative + 1 : 2;
    if (buf && size >= needed) {
        if (!n || !n->len) *buf++ = '0';
        else {
            if (n->negative) *buf++ = '-';
            for (size_t i = n->len; i; --i) *buf++ = '0' + n->digit[i - 1];
        }
        *buf = 0;
    }
    return needed;
}

size_t vm_stack(const VM *vm, size_t offset, char *buf, size_t size) {
    if (offset >= vm->depth) return 0;
    return decimal((Integer *)vm->stack[vm->depth - 1 - offset], buf, size);
}

size_t vm_variable(const VM *vm, size_t id, char *buf, size_t size) {
    if (id >= MEMORY_SIZE) return 0;
    return decimal((Integer *)vm->variables[id], buf, size);
}

size_t vm_block_index(const VM *vm, uint64_t base) {
    size_t index = 0;
    for (const Block *b = vm->heap.head; b; b = b->next, ++index) {
        if (((uint64_t)b->id << 32) == base) return index;
    }
    return SIZE_MAX;
}

uint64_t vm_block(const VM *vm, size_t index, uint32_t *count) {
    const Block *block = vm->heap.head;
    while (block && index--) block = block->next;
    if (!block) return 0;
    *count = block->count;
    return (uint64_t)block->id << 32;
}

size_t vm_cell(const VM *vm, uint64_t address, char *buf, size_t size) {
    for (const Block *b = vm->heap.head; b; b = b->next) {
        if (b->id == address >> 32 && (uint32_t)address < b->count)
            return decimal(b->cells[(uint32_t)address], buf, size);
    }
    return 0;
}
