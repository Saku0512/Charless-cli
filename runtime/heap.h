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
    char input[1024]; // shared with string_build_buffer in the assembly headers
} Heap;

_Static_assert(offsetof(Heap, input) == 16, "heap_state layout must match the emitter");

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

// Allocate both the block and its result before changing any live allocation.
// REALLOC moves ownership of the retained cells, then invalidates the old ID.
static int reserve(const Services *io, Heap *heap, Block **old, uintptr_t *top) {
    Integer *size = (Integer *)top[0];
    uint64_t count;
    if (!unsigned_word(size, &count) || !count || count > UINT32_MAX)
        return ERR_HEAP_SIZE;
    if (heap->last_id == UINT32_MAX) return ERR_MEMORY;
    uint64_t id = heap->last_id + 1;
    Block *block = io->allocate(1, sizeof(Block) + count * sizeof(Integer *));
    if (!block) return ERR_MEMORY;
    Integer *result = from_word(io, id << 32);
    if (!result) {
        io->release(block);
        return ERR_MEMORY;
    }
    block->id = (uint32_t)id;
    block->count = (uint32_t)count;
    io->release(size);
    if (old) {
        block->used = (*old)->used < count ? (*old)->used : count;
        for (size_t i = 0; i < block->used; ++i)
            block->cells[i] = (*old)->cells[i];
        discard(io, old, block->used);
        ++top;
        io->release((Integer *)*top);
    }
    block->next = heap->head;
    heap->head = block;
    heap->last_id = id;
    *top = (uintptr_t)result;
    return 0;
}

// 030 accepts the reserved input buffer and zero-terminated heap byte strings.
// Validate the entire span before emitting anything, even at the last cell.
static int print_string(const Services *io, const Block *block, size_t start) {
    size_t end = start;
    while (end < block->count && block->cells[end] && block->cells[end]->len) {
        uint64_t byte;
        if (!unsigned_word(block->cells[end], &byte) || byte > 255)
            return ERR_HEAP_BYTE;
        ++end;
    }
    if (end == block->count) return ERR_HEAP_BOUNDS;
    for (size_t i = start; i < end; ++i) io->write_char((int)low_word(block->cells[i]));
    io->write_char('\n');
    return 0;
}

static int heap_op(const Services *io, Heap *heap, int op, uintptr_t *top) {
    if (op == 520) return reserve(io, heap, NULL, top);

    // With [address, size] or [address, value], top[0] is the last argument.
    size_t address_slot = (op == 522 || op == 523) ? 1 : 0;
    Integer *pointer = (Integer *)top[address_slot];
    uint64_t address;
    if (!unsigned_word(pointer, &address)) return ERR_HEAP_ADDRESS;
    if (op == 30 && address && address <= sizeof heap->input) {
        size_t start = address - 1;
        for (size_t i = 0; i < start; ++i)
            if (!heap->input[i]) return ERR_HEAP_BOUNDS;
        for (size_t i = start; i < sizeof heap->input && heap->input[i]; ++i)
            io->write_char((unsigned char)heap->input[i]);
        io->write_char('\n');
        io->release(pointer);
        return 0;
    }

    Block **link;
    int err = locate(heap, address, op == 521 || op == 522, &link);
    if (err) return err;
    Block *block = *link;
    size_t index = (uint32_t)address;
    switch (op) {
        case 30:
            err = print_string(io, block, index);
            if (err) return err;
            break;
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
