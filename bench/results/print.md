# One integer at the end

On an Apple M3 Max, the median share of process cycles inside the instrumented
integer output call was **0.19% for Mandelbrot** (0.09–0.30%) and **0.12% for
N-queens** (0.09–0.19%). Each program printed its checksum once.

Run `make irukac runtime.o && python3 bench/print_profile.py` from the root.
The script discards one warm-up and reports nine fresh processes per workload.
macOS supplies process cycles via proc_pid_rusage. The numerator brackets
printf and includes sampling overhead. The denominator runs from a Mach-O
initializer to an exit handler. Stdout goes to a pipe, so libc can flush the
buffer later. These numbers describe formatting a checksum with buffered
output. The ASCII Mandelbrot example exercises a different output path.
