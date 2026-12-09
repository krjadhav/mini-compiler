#include <stdio.h>

void wend_println_int(int v) { printf("%d\n", v); }
void wend_println_bool(int v) { puts(v ? "true" : "false"); }
void wend_println_str(const char *s) { puts(s); }
void wend_print_int(int v) { printf("%d", v); }
void wend_print_bool(int v) { fputs(v ? "true" : "false", stdout); }
void wend_print_str(const char *s) { fputs(s, stdout); }
