// Exercise allocation failures without exhausting the host's memory.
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
    const Services api = {allocate, release, getchar, putchar};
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
    heap.input[0] = 'x';
    heap.input[1] = 'y';
    // Fail each allocation in turn, including an incomplete string copy.
    for (int point = 1; point <= 5; ++point) {
        uintptr_t result = 0;
        fail_on = point;
        assert(integer_op(&api, 102, &result, state) == ERR_MEMORY);
        assert(!result && !heap.head && !live);
    }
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
    return 0;
}
