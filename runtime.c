#include <stdio.h>

void wend_println_int(int v) { printf("%d\n", v); }
void wend_println_bool(int v) { puts(v ? "true" : "false"); }
void wend_println_str(const char *s) { puts(s); }
