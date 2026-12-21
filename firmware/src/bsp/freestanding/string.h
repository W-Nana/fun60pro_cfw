/* 裸機 Clang (-nostdlib) 極簡標準記憶體函式宣告（實作於 bsp_system.c） */

#ifndef CFW_FREESTANDING_STRING_H
#define CFW_FREESTANDING_STRING_H

#include <stddef.h>

void *memset(void *dst, int c, size_t n);
void *memcpy(void *dst, const void *src, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);

#endif /* CFW_FREESTANDING_STRING_H */
