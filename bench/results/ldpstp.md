# Two memory instructions took longer than four

On an M3 Max, a loop that stores and immediately reloads two 64-bit words
took 1.667 ns/iteration with STP/LDP and 1.381 ns with two STRs and two LDRs.
The paired loop took 21% longer (ratio of medians). Both loops accumulate one
reloaded word and feed the two loads into the next iteration's stores.

| Round | Paired ns/iteration | Split ns/iteration |
|---:|---:|---:|
| 1 | 1.669 | 1.381 |
| 2 | 1.678 | 1.389 |
| 3 | 1.667 | 1.373 |
| 4 | 1.663 | 1.383 |
| 5 | 1.651 | 1.375 |
| 6 | 1.658 | 1.382 |
| 7 | 1.676 | 1.347 |

Run on arm64 macOS from the repository root.

```sh
cc -Wall -Wextra -std=c11 -O2 bench/programs/ldpstp.c -o /tmp/iruka-pairs
/tmp/iruka-pairs
```

Apple clang 17.0.0, macOS 15.8.2, default scheduler. Each loop checks its
sum after 200 million iterations at one aligned address. Round zero warms
both variants. Execution order alternates. The timings include the loop
branch and accumulator update. They characterize this dependency chain.
They do not identify a particular hardware forwarding mechanism.
