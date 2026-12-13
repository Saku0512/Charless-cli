#include "diagnostic.h"
#include "vm.h"

// --- 仮想マシン(VM)の定義 ---
long stack[STACK_SIZE];
int sp = -1; // スタックポインタ (-1は空っぽ)
long memory[MEMORY_SIZE] = {0}; // 変数ストレージ
char *ip; // 命令ポインタ (Charlessコードを指す)

// --- スタック操作 ---
void push(long value) {
    if (sp >= STACK_SIZE - 1) {
        fail_at(ERR_STACK_OVERFLOW, 0, 0);
    }
    stack[++sp] = value;
}

long pop() {
    if (sp < 0) {
        fail_at(ERR_STACK_UNDERFLOW, 0, 0);
    }
    return stack[sp--];
}

// --- 算術演算 (スタックベース) ---
void add_op() {
    long b = pop();
    long a = pop();
    push(a + b);
}

void sub_op() {
    long b = pop();
    long a = pop();
    push(a - b);
}

void mul_op() {
    long b = pop();
    long a = pop();
    push(a * b);
}

void div_op() {
    long b = pop();
    if (b == 0) {
        fail_at(ERR_DIV_ZERO, 603, 0);
    }
    long a = pop();
    push(a / b);
}

void mod_op() {
    long b = pop();
    if (b == 0) {
        fail_at(ERR_MOD_ZERO, 604, 0);
    }
    long a = pop();
    push(a % b);
}
