#include <stdio.h>

void iruka_println_int(int v) { printf("%d\n", v); }
void iruka_println_bool(int v) { puts(v ? "true" : "false"); }
void iruka_println_str(const char *s) { puts(s); }
void iruka_print_int(int v) { printf("%d", v); }
void iruka_print_bool(int v) { fputs(v ? "true" : "false", stdout); }
void iruka_print_str(const char *s) { fputs(s, stdout); }

#include <inttypes.h>
#include <libproc.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <unistd.h>

static uint64_t start_cycles, print_cycles, print_calls;

static uint64_t process_cycles(void) {
    struct rusage_info_v4 usage;
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&usage)) {
        perror("proc_pid_rusage");
        exit(EXIT_FAILURE);
    }
    return usage.ri_cycles;
}

static void report_cycles(void) {
    uint64_t total = process_cycles() - start_cycles;
    fprintf(stderr, "integer print calls=%" PRIu64 " cycles=%" PRIu64
            " total_cycles=%" PRIu64 "\n", print_calls, print_cycles, total);
}

void iruka_profile_start(void) {
    atexit(report_cycles);
    start_cycles = process_cycles();
}

static void profiled_int(int v, int newline) {
    uint64_t before = process_cycles();
    if (newline) iruka_println_int(v);
    else iruka_print_int(v);
    print_cycles += process_cycles() - before;
    ++print_calls;
}

void iruka_println_int_profiled(int v) { profiled_int(v, 1); }
void iruka_print_int_profiled(int v) { profiled_int(v, 0); }
