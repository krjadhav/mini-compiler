# Wend

A C11 compiler for a small language with nested functions, targeting Apple
Silicon assembly and WebAssembly. Its benchmarks include a Mandelbrot checksum
and a recursive ten-queens solver. Both print one integer. On an M3 Max that
call consumed 0.19% and 0.12% of process cycles respectively.
[Measurement method](bench/results/print.md)

At one aligned address a dependent store/reload loop took 21% longer with
AArch64 paired instructions. [Seven alternating rounds](bench/results/ldpstp.md)
