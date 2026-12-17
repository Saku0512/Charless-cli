#include "../src/vm.h"
#include "test_assert.h"
#include <string.h>

static const char *input;
static char output[32];
static size_t used;

static int read_byte(void) { return *input ? (unsigned char)*input++ : EOF; }
static int write_byte(int c) {
    assert(used < sizeof output);
    output[used++] = (char)c;
    return c;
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
    puts("All VM step tests passed!");
}
