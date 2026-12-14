#include "tokenizer.h"
#include "vm.h"
#include <ctype.h>
#include <errno.h>

static const char *source_start;
static int current_opcode;
static size_t opcode_start;

void init_tokenizer(char *source) {
    source_start = ip = source;
    current_opcode = 0;
    opcode_start = 0;
}

static size_t position(void) {
    return source_start ? (size_t)(ip - source_start) + 1 : 0;
}

size_t opcode_position(void) {
    return opcode_start;
}

_Noreturn void syntax_error(enum ErrorCode code) {
    fail_at(code, current_opcode, position());
}

void require_separator(void) {
    if (!consume_separator()) syntax_error(ERR_SEPARATOR);
}

void require_number_prefix(void) {
    if (strncmp(ip, "990", 3) != 0) syntax_error(ERR_PREFIX);
    ip += 3;
}

// '200' セパレータを消費する (v3)
// セパレータがあれば 1 を、なければ 0 を返す
int consume_separator() {
    if (strncmp(ip, "200", 3) == 0) {
        ip += 3; // ポインタを3文字進める
        return 1;
    }
    return 0;
}

// The upper bound applies only to indexes, never to PUSH operands.
static const char *scan_digits(size_t *length, size_t limit) {
    const char *start = ip;
    while (*ip && strncmp(ip, "200", 3) != 0) {
        if (*ip < '0' || *ip > '9') syntax_error(ERR_DIGIT);
        if (limit && (size_t)(ip - start) >= limit) syntax_error(ERR_LITERAL_LENGTH);
        ++ip;
    }
    *length = (size_t)(ip - start);
    if (!*length) syntax_error(ERR_DIGIT);
    require_separator();
    return start;
}

const char *get_digits(size_t *length) {
    return scan_digits(length, 0);
}

// Only variable IDs and jump offsets are bounded machine indexes.
long long get_number_literal(void) {
    size_t start = position(), len;
    char buffer[64];
    const char *digits = scan_digits(&len, sizeof(buffer) - 1);
    memcpy(buffer, digits, len);
    buffer[len] = 0;
    errno = 0;
    long long value = strtoll(buffer, NULL, 10);
    if (errno == ERANGE) fail_at(ERR_LITERAL_RANGE, current_opcode, start);
    return value;
}

long get_variable_id(void) {
    require_number_prefix();
    size_t start = position();
    long long id = get_number_literal();
    if (id >= MEMORY_SIZE) fail_at(ERR_VARIABLE_ID, current_opcode, start);
    return id;
}

// 命令トークンを読み込む
// (仕様 3. に基づく)
long get_opcode() {
    char buffer[64];
    int i = 0;

    // 空白文字とコメントをスキップする
    while (1) {
        while (isspace((unsigned char)*ip)) {
            ip++;
        }

        // 一行コメント (900200 ... \n) - v3
        if (strncmp(ip, "900200", 6) == 0) {
            ip += 6;
            while (*ip != '\0' && *ip != '\n') {
                ip++;
            }
            continue; // 続く空白やコメントを処理するためループ先頭へ
        }

        // 複数行コメント (901200 ... 901200) - v3
        if (strncmp(ip, "901200", 6) == 0) {
            size_t start = position();
            ip += 6; // 開始の "901200" を消費
            while (*ip != '\0' && strncmp(ip, "901200", 6) != 0) {
                ip++;
            }
            if (!*ip) fail_at(ERR_UNCLOSED_COMMENT, 901, start);
            ip += 6;
            continue; // 続く空白やコメントを処理するためループ先頭へ
        }

        break; // 空白・コメントのスキップ完了
    }

    opcode_start = position();
    current_opcode = 0;
    if (!*ip) return -1;

    // オペコードの数字部分を読み込む（3桁固定）
    // v3では命令は必ず3桁
    while (*ip != '\0' && i < 3) {
        // 先読みして、コメントの開始シーケンスかをチェック
        if (strncmp(ip, "900200", 6) == 0 || strncmp(ip, "901200", 6) == 0) {
            if (i > 0) {
                // バッファに既に数字が入っているのにコメントが始まったらエラー
                syntax_error(ERR_COMMENT);
            }
            // i == 0 の場合は、get_opcode冒頭のスキップループで処理されるべき。
            // ここに到達するのは想定外だが、ループを抜けて後続に任せる。
            break;
        }

        // セパレータか数値リテラルの開始ならオペコードの終わり
        if (strncmp(ip, "200", 3) == 0 || strncmp(ip, "990", 3) == 0) {
            break;
        }

        if (!isdigit((unsigned char)*ip)) {
            // 数字でない文字（空白など）ならオペコードの終わり
            break;
        }

        buffer[i++] = *ip;
        ip++;
    }
    buffer[i] = '\0';

    if (i == 0 && !isdigit((unsigned char)*ip)) syntax_error(ERR_DIGIT);
    if (i != 3) syntax_error(ERR_OPCODE_LENGTH);
    current_opcode = atoi(buffer);
    return current_opcode;
}
