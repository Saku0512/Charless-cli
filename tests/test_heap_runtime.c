// Exercise allocation failures without exhausting the host's memory.
// Test the shared portable implementation, not the embedded ELF entry point.
#define CHARLESS_PORTABLE
#include "../runtime/integer.c"
#include "test_assert.h"

static int live, fail_on;

static void *allocate(size_t count, size_t bytes) {
    if (fail_on && !--fail_on) return NULL;
    void *p = calloc(count, bytes);
    assert(p);
    ++live;
    return p;
}

static void release(void *p) {
    if (p) --live;
    free(p);
}

int main(void) {
    const Services api = {allocate, release, getchar, putchar, NULL};
    // The empty stream operation is part of the same portable implementation.
    assert(write_bytes(&api, (const unsigned char *)"", 0) == 0);
    Heap heap = {0};
    uintptr_t state = (uintptr_t)&heap;
    for (unsigned i = 0; i < 1000; ++i) {
        uintptr_t addr = (uintptr_t)from_word(&api, 2);
        assert(integer_op(&api, 520, &addr, state) == 0);
        uintptr_t args[] = {(uintptr_t)from_word(&api, 42),
                            (uintptr_t)copy(&api, (Integer *)addr)};
        assert(integer_op(&api, 523, args, state) == 0);
        args[0] = (uintptr_t)from_word(&api, 3);
        args[1] = addr;
        int before = live;
        // Both the new block and the new address may fail to allocate.
        for (int point = 1; point <= 2; ++point) {
            fail_on = point;
            assert(integer_op(&api, 522, args, state) == ERR_MEMORY);
            assert(live == before && args[1] == addr);
            uintptr_t check = (uintptr_t)copy(&api, (Integer *)addr);
            assert(integer_op(&api, 524, &check, state) == 0);
            assert(low_word((Integer *)check) == 42);
            release((void *)check);
        }
        assert(integer_op(&api, 522, args, state) == 0);
        assert(integer_op(&api, 521, &args[1], state) == 0);
        assert(!heap.head && !live);
    }
    uintptr_t existing = (uintptr_t)from_word(&api, 1);
    assert(integer_op(&api, 520, &existing, state) == 0);
    Block *before_block = heap.head;
    int baseline_live = live;
    heap.input[0] = 'x';
    heap.input[1] = 'y';
    // Fail each allocation in turn, including the incomplete string copy.
    // No ID may be issued before the complete operation succeeds.
    uint64_t previous_id = heap.last_id;
    uint64_t next_address = (previous_id + 1) << 32;
    for (int point = 1; ; ++point) {
        assert(point <= 6);
        uintptr_t result = 0;
        fail_on = point;
        int error = integer_op(&api, 102, &result, state);
        fail_on = 0;
        if (!error) {
            assert(point >= 5);
            assert(low_word((Integer *)result) == next_address);
            assert(heap.last_id == previous_id + 1);
            assert(integer_op(&api, 521, &result, state) == 0);
            assert(heap.head == before_block && live == baseline_live);
            break;
        }
        assert(error == ERR_MEMORY);
        assert(!result && heap.head == before_block && live == baseline_live &&
               heap.last_id == previous_id);
        Block **link = NULL;
        assert(locate(&heap, next_address, false, &link) == ERR_HEAP_ADDRESS);
    }
    assert(integer_op(&api, 521, &existing, state) == 0);
    assert(!heap.head && !live);
    // A failed arithmetic step must leave the VM's stack intact.
    uintptr_t args[] = {(uintptr_t)from_word(&api, 3), (uintptr_t)from_word(&api, 8)};
    fail_on = 1;
    assert(integer_op(&api, 601, args, 0) == ERR_MEMORY && live == 2);
    assert(low_word((Integer *)args[0]) == 3 && low_word((Integer *)args[1]) == 8);
    assert(integer_op(&api, 601, args, 0) == 0);
    assert(low_word((Integer *)args[1]) == 5);
    release((void *)args[1]);
    heap.last_id = UINT32_MAX;
    uintptr_t size = (uintptr_t)from_word(&api, 1);
    assert(integer_op(&api, 520, &size, state) == ERR_MEMORY);
    release((void *)size);
    assert(!live);
    // Grow the shared operand stack on demand. An allocation failure during
    // growth or while creating the pushed integer cannot lose existing values.
    OperandStack stack = {0};
    bool branch = false;
    for (unsigned i = 0; i < 32; ++i)
        assert(!stack_step(&api, &stack, 500, (uintptr_t)"7", 0, 1, &branch));
    assert(stack.depth == 32 && stack.capacity == 32 && live == 33);
    uintptr_t *previous_items = stack.items;
    fail_on = 1;
    assert(stack_step(&api, &stack, 500, (uintptr_t)"8", 0, 1, &branch) == ERR_MEMORY);
    assert(stack.items == previous_items && stack.depth == 32 && stack.capacity == 32 && live == 33);
    fail_on = 2;
    assert(stack_step(&api, &stack, 500, (uintptr_t)"8", 0, 1, &branch) == ERR_MEMORY);
    assert(stack.depth == 32 && stack.capacity == 64 && live == 33);
    for (size_t i = 0; i < stack.depth; ++i)
        assert(low_word((Integer *)stack.items[i]) == 7);
    assert(!stack_step(&api, &stack, 500, (uintptr_t)"8", 0, 1, &branch));
    assert(stack.depth == 33 && low_word((Integer *)stack.items[32]) == 8);
    for (size_t i = 0; i < stack.depth; ++i)
        release((void *)stack.items[i]);
    release(stack.items);
    assert(!live);
    return 0;
}
