#ifndef LUA_ML_SETJMP_H
#define LUA_ML_SETJMP_H

#include <stdint.h>

/* The core exports setjmp and longjmp from its bundled ARM Newlib object.
 * That implementation stores r4-r11, ip, sp and lr as eleven ARM words. */
typedef uint32_t jmp_buf[11];

int setjmp(jmp_buf env) __attribute__((returns_twice));
void longjmp(jmp_buf env, int value) __attribute__((noreturn));

#endif
