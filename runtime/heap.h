#ifndef CHARLESS_HEAP_H
#define CHARLESS_HEAP_H

// Part of the freestanding runtime in integer.c. Virtual addresses have a
// monotonically assigned block ID in the high word and a cell index below.
// Only live blocks need metadata. No user integer is cast to a host pointer.
typedef struct Block {
    struct Block *next;
    uint32_t id;
    uint32_t count;
    size_t used; // one past the highest written cell
    Integer *cells[];
} Block;

typedef struct {
    Block *head;
    uint64_t last_id;
    char input[1024]; // encoded byte input scratch space
} Heap;

#ifndef CHARLESS_PORTABLE
_Static_assert(offsetof(Heap, input) == 16 && sizeof(Heap) == 1040,
               "heap_state layout must match the emitter");
#endif

// Unlike character output, addresses and counts must never silently wrap.
static bool unsigned_word(const Integer *n, uint64_t *result) {
    if (n->negative || n->len > 20) return false;
    uint64_t value = 0;
    for (size_t i = n->len; i; --i) {
        unsigned digit = n->digit[i - 1];
        if (value > (UINT64_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    *result = value;
    return true;
}

static int locate(Heap *heap, uint64_t address, bool base_only, Block ***link) {
    uint32_t id = address >> 32;
    uint32_t index = (uint32_t)address;
    if (!id || id > heap->last_id) return ERR_HEAP_ADDRESS;
    Block **p = &heap->head;
    while (*p && (*p)->id != id) p = &(*p)->next;
    if (!*p) return ERR_HEAP_FREED;
    if (index >= (*p)->count) return ERR_HEAP_BOUNDS;
    if (base_only && index) return ERR_HEAP_BASE;
    *link = p;
    return 0;
}

static void discard(const Services *io, Block **link, size_t keep) {
    Block *old = *link;
    *link = old->next;
    for (size_t i = keep; i < old->used; ++i) {
        if (old->cells[i]) io->release(old->cells[i]);
    }
    io->release(old);
}

// Prepare a private block and its result. Do not issue an ID or link the
// block into the live heap until every allocation for the operation succeeds.
static int prepare_block(const Services *io, const Heap *heap, uint64_t count,
                         Block **prepared, Integer **address) {
    if (heap->last_id == UINT32_MAX) return ERR_MEMORY;
    uint64_t id = heap->last_id + 1;
    if (count > (SIZE_MAX - sizeof(Block)) / sizeof(Integer *)) return ERR_MEMORY;
    Block *block = io->allocate(1, sizeof(Block) + count * sizeof(Integer *));
    if (!block) return ERR_MEMORY;
    Integer *result = from_word(io, id << 32);
    if (!result) {
        io->release(block);
        return ERR_MEMORY;
    }
    block->id = (uint32_t)id;
    block->count = (uint32_t)count;
    *prepared = block;
    *address = result;
    return 0;
}

static void publish_block(Heap *heap, Block *block) {
    block->next = heap->head;
    heap->head = block;
    heap->last_id = block->id;
}

// REALLOC moves ownership of the retained cells, then invalidates the old ID.
static int reserve(const Services *io, Heap *heap, Block **old, uintptr_t *top) {
    Integer *size = (Integer *)top[0];
    uint64_t count;
    if (!unsigned_word(size, &count) || !count || count > UINT32_MAX)
        return ERR_HEAP_SIZE;
    Block *block;
    Integer *result;
    int err = prepare_block(io, heap, count, &block, &result);
    if (err) return err;
    io->release(size);
    if (old) {
        block->used = (*old)->used < count ? (*old)->used : count;
        for (size_t i = 0; i < block->used; ++i)
            block->cells[i] = (*old)->cells[i];
        discard(io, old, block->used);
        ++top;
        io->release((Integer *)*top);
    }
    publish_block(heap, block);
    *top = (uintptr_t)result;
    return 0;
}

// 102 decodes into scratch space. Build the independent allocation privately
// so a failed cell allocation cannot consume an ID or expose a partial string.
static int save_input(const Services *io, Heap *heap, uintptr_t *top) {
    size_t len = 0;
    while (len < sizeof heap->input && heap->input[len]) ++len;
    if (len == sizeof heap->input) return ERR_HEAP_BOUNDS;
    Block *block;
    Integer *address;
    int err = prepare_block(io, heap, len + 1, &block, &address);
    if (err) return err;
    while (block->used < len) {
        size_t i = block->used;
        block->cells[i] = from_word(io, (unsigned char)heap->input[i]);
        if (!block->cells[i]) {
            discard(io, &block, 0);
            io->release(address);
            return ERR_MEMORY;
        }
        ++block->used;
    }
    publish_block(heap, block);
    *top = (uintptr_t)address;
    return 0;
}

typedef struct {
    Integer *const *cells;
    size_t len;
} StringView;

// Both 030 and 800 validate the complete strings, even after a mismatch.
static int string_view(Heap *heap, const Integer *pointer, StringView *view) {
    uint64_t address;
    if (!unsigned_word(pointer, &address)) return ERR_HEAP_ADDRESS;
    Block **link;
    int err = locate(heap, address, false, &link);
    if (err) return err;
    const Block *block = *link;
    size_t start = (uint32_t)address;
    size_t end = start;
    while (end < block->count && block->cells[end] && block->cells[end]->len) {
        uint64_t byte;
        if (!unsigned_word(block->cells[end], &byte) || byte > 255)
            return ERR_HEAP_BYTE;
        ++end;
    }
    if (end == block->count) return ERR_HEAP_BOUNDS;
    view->cells = block->cells + start;
    view->len = end - start;
    return 0;
}

static int string_op(const Services *io, Heap *heap, int op, uintptr_t *top) {
    if (op == 102) return save_input(io, heap, top);
    StringView left, right;
    int err = string_view(heap, (Integer *)top[op == 800 ? 1 : 0], &left);
    if (err) return err;
    if (op == 30) {
        for (size_t i = 0; i < left.len; ++i)
            if (io->write_char((int)low_word(left.cells[i])) == EOF) return ERR_WRITE;
        if (write_newline(io)) return ERR_WRITE;
        io->release((Integer *)top[0]);
        return 0;
    }
    err = string_view(heap, (Integer *)top[0], &right);
    if (err) return err;
    bool equal = left.len == right.len;
    for (size_t i = 0; equal && i < left.len; ++i)
        equal = low_word(left.cells[i]) == low_word(right.cells[i]);
    Integer *result = from_word(io, equal);
    if (!result) return ERR_MEMORY;
    io->release((Integer *)top[0]);
    io->release((Integer *)top[1]);
    top[1] = (uintptr_t)result;
    return 0;
}

static int heap_op(const Services *io, Heap *heap, int op, uintptr_t *top) {
    if (op == 520) return reserve(io, heap, NULL, top);

    // With [address, size] or [address, value], top[0] is the last argument.
    size_t address_slot = (op == 522 || op == 523) ? 1 : 0;
    Integer *pointer = (Integer *)top[address_slot];
    uint64_t address;
    if (!unsigned_word(pointer, &address)) return ERR_HEAP_ADDRESS;
    Block **link;
    int err = locate(heap, address, op == 521 || op == 522, &link);
    if (err) return err;
    Block *block = *link;
    size_t index = (uint32_t)address;
    switch (op) {
        case 521:
            discard(io, link, 0);
            break;
        case 522:
            return reserve(io, heap, link, top);
        case 523:
            io->release(block->cells[index]);
            block->cells[index] = (Integer *)top[0];
            if (block->used <= index) block->used = index + 1;
            break;
        case 524: {
            Integer *value = copy(io, block->cells[index]);
            if (!value) return ERR_MEMORY;
            top[0] = (uintptr_t)value;
            break;
        }
        default: return ERR_UNKNOWN_OPCODE;
    }
    io->release(pointer);
    return 0;
}

#endif
