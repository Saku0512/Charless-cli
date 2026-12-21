#include "../src/vm.h"
#include "test_assert.h"
#include <string.h>

static const char *input;
static char output[32];
static size_t used;
static int reject_write;
static int flush_calls;
static int read_failure;
static int read_calls_after_failure;

static int read_until_failure(void) {
    if (*input) return (unsigned char)*input++;
    if (read_calls_after_failure++) return EOF;
    return read_failure;
}

static int read_byte(void) { return *input ? (unsigned char)*input++ : EOF; }
static int write_byte(int c) {
    if (reject_write && !--reject_write) return EOF;
    assert(used < sizeof output);
    output[used++] = (char)c;
    return c;
}

static int reject_flush(void *unused) {
    (void)unused;
    ++flush_calls;
    return EOF;
}

int main(void) {
    Program p;
    assert(!parse_program(&p, "10120051020099012005112009901200020200000").code);
    VM *a = vm_create(&p, read_byte, write_byte);
    VM *b = vm_create(&p, read_byte, write_byte);
    char buffer[64];
    input = "-18446744073709551617";
    assert(vm_location(a).position == 1 && vm_step(a) == VM_RUNNING);
    assert(vm_depth(a) == 1 && vm_location(a).position == 7);
    assert(vm_stack(a, 0, NULL, 0) == 22);
    assert(vm_stack(a, 0, buffer, sizeof buffer) == 22);
    assert(!strcmp(buffer, "-18446744073709551617"));
    assert(vm_step(a) == VM_RUNNING && vm_depth(a) == 0);
    assert(vm_variable(a, 1, buffer, sizeof buffer) == 22);
    assert(!strcmp(buffer, "-18446744073709551617"));
    assert(vm_variable(b, 1, buffer, sizeof buffer) == 2 && !strcmp(buffer, "0"));
    assert(vm_step(b) == VM_ERROR && vm_location(b).code == ERR_INPUT);
    assert(vm_step(a) == VM_RUNNING && vm_step(a) == VM_RUNNING);
    assert(used == 22 && !memcmp(output, "-18446744073709551617\n", used));
    assert(vm_step(a) == VM_HALTED && vm_step(a) == VM_HALTED);
    vm_destroy(a);
    vm_destroy(b);
    free_program(&p);

    assert(!parse_program(&p, "102200521200020200").code);
    input = "265266";
    a = vm_create(&p, read_byte, write_byte);
    assert(vm_step(a) == VM_RUNNING);
    uint32_t count;
    uint64_t base = vm_block(a, 0, &count);
    assert(base == (1ULL << 32) && count == 3);
    assert(vm_block_index(a, base) == 0);
    assert(vm_block_index(a, base + 1) == SIZE_MAX);
    assert(vm_cell(a, base + 1, buffer, sizeof buffer) == 3 && !strcmp(buffer, "66"));
    assert(!vm_cell(a, base + 3, NULL, 0));
    assert(vm_step(a) == VM_RUNNING && !vm_cell(a, base, NULL, 0));
    assert(vm_block_index(a, base) == SIZE_MAX);
    assert(vm_step(a) == VM_ERROR && vm_step(a) == VM_ERROR);
    Diagnostic d = vm_location(a);
    assert(d.code == ERR_STACK_UNDERFLOW && d.opcode == 20 && d.position == 13);
    vm_destroy(a);
    free_program(&p);

    assert(!parse_program(&p, "7002009900200").code);
    a = vm_create(&p, read_byte, write_byte);
    for (int i = 0; i < 100; ++i)
        assert(vm_step(a) == VM_RUNNING && vm_location(a).position == 1);
    vm_destroy(a);
    free_program(&p);
    // The program may be freed between fragments, even after an error or
    // a stopped loop. Values and allocations must not borrow its storage.
    a = vm_create(NULL, read_byte, write_byte);
    assert(a && !vm_instruction(a) && vm_step(a) == VM_HALTED);
    assert(!parse_program(&p, "5002009904220050020099012005202005102009901200600200").code);
    vm_set_program(a, &p);
    while (vm_step(a) == VM_RUNNING) {}
    assert(vm_location(a).code == ERR_STACK_UNDERFLOW);
    vm_set_program(a, NULL);
    free_program(&p);
    assert(vm_step(a) == VM_HALTED && !vm_instruction(a) && !vm_location(a).code);
    assert(vm_stack(a, 0, buffer, sizeof buffer) && !strcmp(buffer, "42"));
    assert(vm_variable(a, 1, buffer, sizeof buffer) && !strcmp(buffer, "4294967296"));
    assert(vm_cell(a, 1ULL << 32, buffer, sizeof buffer) && !strcmp(buffer, "0"));
    assert(!parse_program(&p, "7002009900200").code);
    vm_set_program(a, &p);
    assert(vm_step(a) == VM_RUNNING);
    Program next;
    assert(!parse_program(&next, "5112009901200521200020200").code);
    vm_set_program(a, &next);
    free_program(&p);
    assert(!vm_location(a).code && vm_location(a).position == 1);
    used = 0;
    while (vm_step(a) == VM_RUNNING) {}
    assert(!vm_location(a).code && !vm_depth(a) && !vm_block(a, 0, &count));
    assert(used == 3 && !memcmp(output, "42\n", 3));
    vm_destroy(a);
    free_program(&next);
    // A failed read, even after a complete-looking token, must not push
    // anything, create a string block, or advance the instruction.
    for (int op = 100; op <= 102; ++op) {
        char source[32];
        snprintf(source, sizeof source, "50020099042200%d200", op);
        assert(!parse_program(&p, source).code);
        for (size_t i = 0; i < 2; ++i) {
            input = op == 101 ? "123" : "297";
            read_failure = i ? VM_READ_TERMINAL_LINE : VM_READ_ERROR;
            read_calls_after_failure = 0;
            a = vm_create(&p, read_until_failure, write_byte);
            assert(a && vm_step(a) == VM_RUNNING);
            assert(vm_step(a) == VM_ERROR && vm_step(a) == VM_ERROR);
            Diagnostic err = vm_location(a);
            assert(err.code == (i ? ERR_TERMINAL_LINE : ERR_INPUT) &&
                   err.opcode == op && err.position == 15);
            assert(vm_depth(a) == 1 && vm_stack(a, 0, buffer, sizeof buffer) &&
                   !strcmp(buffer, "42"));
            assert(!vm_block(a, 0, &count));
            assert(read_calls_after_failure == 1);
            vm_destroy(a);
        }
        free_program(&p);
    }

    // Output failure must not release the operand or advance the instruction.
    const char *programs[] = {
        "50020099042200020200", "50020099065200040200", "102200030200",
        "010200265200", "210200"
    };
    const char *values[] = {"42", "65", "4294967296", NULL, NULL};
    for (size_t i = 0; i < sizeof programs / sizeof programs[0]; ++i) {
        assert(!parse_program(&p, programs[i]).code);
        // Fail at the first write, the second write (where present), or flush.
        for (int point = 0; point <= (i == 0 || i == 2 ? 2 : 1); ++point) {
            input = "265";
            used = 0;
            flush_calls = 0;
            reject_write = point;
            a = vm_create(&p, read_byte, write_byte);
            assert(a);
            vm_set_output_flush(a, reject_flush);
            if (values[i]) assert(vm_step(a) == VM_RUNNING);
            Diagnostic before = vm_location(a);
            assert(vm_step(a) == VM_ERROR);
            Diagnostic after = vm_location(a);
            assert(after.code == ERR_WRITE && before.opcode == after.opcode &&
                   before.position == after.position);
            assert(flush_calls == !point);
            if (point) assert(used == (size_t)point - 1);
            assert(vm_depth(a) == (values[i] != NULL));
            if (values[i]) {
                assert(vm_stack(a, 0, buffer, sizeof buffer) && !strcmp(buffer, values[i]));
            }
            if (i == 2) assert(vm_cell(a, 1ULL << 32, buffer, sizeof buffer) && !strcmp(buffer, "65"));
            vm_destroy(a);
        }
        free_program(&p);
        reject_write = 0;
    }
    // An empty PRINT_STRING emits no bytes and must not flush a closed sink.
    assert(!parse_program(&p, "010200200").code);
    a = vm_create(&p, read_byte, write_byte);
    assert(a);
    flush_calls = 0;
    vm_set_output_flush(a, reject_flush);
    assert(vm_step(a) == VM_RUNNING && !flush_calls);
    assert(vm_step(a) == VM_HALTED);
    vm_destroy(a);
    free_program(&p);
    puts("All VM step tests passed!");
}
