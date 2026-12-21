#include "../src/tokenizer.h"
#include "test_assert.h"
#include <string.h>

static void invalid(const char *source, int code, int op, size_t position) {
    Program p;
    Diagnostic d = parse_program(&p, source);
    assert(d.code == code && d.opcode == op && d.position == position);
    assert(!p.storage && !p.items && !p.count);
}

int main(void) {
    Program p;
    char source[] = "  900200 line\n901200 multi\nline 901200 01020026510266200 000200";
    assert(!parse_program(&p, source).code);
    assert(p.count == 3 && p.items[0].opcode == 10);
    assert(p.items[0].position == (size_t)(strstr(source, "010200") - source) + 1);
    assert(p.items[0].length == 3 && !memcmp(p.items[0].data, "A\0B", 3));
    assert(!p.items[1].opcode && !p.items[2].opcode);
    assert(p.items[2].position == strlen(source) + 1);
    free_program(&p);

    const char *joined = "901200 日本語😀 901200\r\n5002009901200020200000 900200 end";
    assert(!parse_program(&p, joined).code);
    size_t first = (size_t)(strstr(joined, "500200") - joined) + 1;
    assert(p.count == 4);
    assert(p.items[0].position == first && p.items[0].end_position == first + 13);
    assert(p.items[1].position == first + 13 && p.items[1].end_position == first + 19);
    assert(p.items[2].position == first + 19 && p.items[2].end_position == first + 22);
    assert(p.items[3].position == strlen(joined) + 1);
    assert(p.items[3].end_position == p.items[3].position);
    free_program(&p);

    char wide[113] = "500200990";
    memset(wide + 9, '9', 100);
    strcpy(wide + 109, "200");
    assert(!parse_program(&p, wide).code);
    memset(wide, 0, sizeof wide);
    assert(p.items[0].length == 100 && strlen(p.items[0].data) == 100);
    free_program(&p);

    assert(!parse_program(&p, "70020099015200\n000").code);
    assert(p.items[0].argument == 1 && p.items[1].position == 16);
    free_program(&p);
    // PRINT_STRING encodes bytes, not integers modulo 256.
    assert(!parse_program(&p, "0102001032559000000255200").code);
    assert(p.items[0].length == 3);
    assert(!memcmp(p.items[0].data, "\0\xff\xff", 3));
    free_program(&p);
    invalid("0102003256200", ERR_LITERAL_RANGE, 10, 8);
    invalid("0102003999200", ERR_LITERAL_RANGE, 10, 8);
    invalid("0102009999999999200", ERR_LITERAL_RANGE, 10, 8);
    invalid("01020029740256200", ERR_LITERAL_RANGE, 10, 11);
    invalid("01900200comment200", ERR_COMMENT, 0, 3);
    invalid("01901200comment901200200", ERR_COMMENT, 0, 3);
    invalid("01200", ERR_OPCODE_LENGTH, 0, 3);
    invalid("5102009901111111111111111111111111111111111111111111111111111111111111111200",
            ERR_LITERAL_LENGTH, 510, 73);
    invalid("000901200", ERR_UNCLOSED_COMMENT, 901, 4);
    invalid("70020099014200\n000", ERR_JUMP_TARGET, 700, 1);
    invalid("000200020", ERR_SEPARATOR, 20, 10);
    puts("All tokenizer tests passed!");
}
