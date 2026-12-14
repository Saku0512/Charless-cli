#ifndef TOKENIZER_H
#define TOKENIZER_H

#include "diagnostic.h"
#include <stdlib.h>
#include <string.h> // for strncmp()
#include <ctype.h>  // for isdigit()

// --- 字句解析 (トークナイザ) ---

void init_tokenizer(char *source);
size_t opcode_position(void);
_Noreturn void syntax_error(enum ErrorCode code);
void require_separator(void);
void require_number_prefix(void);
int consume_separator(void);
const char *get_digits(size_t *length);
long long get_number_literal(void);
long get_variable_id(void);
long get_opcode();

#endif // TOKENIZER_H
