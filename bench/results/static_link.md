# A register static link is not faster than a display array

`bench/programs/deep_nest.iruka` nests five levels of mutually recursive
functions; the depth-4 leaf reads locals from every enclosing frame, so
every call does outer-frame traffic. Two ways to resolve an outer local:

- **Display** (default): a global array of frame pointers indexed by
  nesting depth. Each call saves the previous entry at its depth and
  restores it on return; a read is one load from the display plus one
  load of the local.
- **Static link in x19** (`-fstatic-link-reg`): x19 names the caller's
  frame, and every frame saves its encloser's fp at `[fp-8]`. A read
  walks the chain with that many dependent loads; each call site
  rebuilds the link, which the register-only scheme gets wrong for
  calls to shallower lexical depths unless the caller walks its own
  chain first (this cost a miscompile during development: `l4` calling
  its parent `l3` read the dynamic chain instead of the static one).

Five rounds on an M3 Max, min of 7 samples each, identical output
(6000450) from both binaries:

| Round | Display ms | Static-link ms | Ratio |
|---:|---:|---:|---:|
| 1 | 10.305 | 9.643 | 0.936 |
| 2 | 9.955 | 9.631 | 0.967 |
| 3 | 10.138 | 10.381 | 1.024 |
| 4 | 9.781 | 9.672 | 0.989 |
| 5 | 9.898 | 9.805 | 0.991 |

Median ratio 0.989. The two schemes are within noise of each other.

Run from the repository root after `make irukac runtime.o`:

```sh
python3 bench/static_link.py
```

The textbook tradeoff says the register static link wins: no memory
traffic on entry and exit. It does save that traffic, but it pays it
back twice over. Reading a depth-k outer local is one display load at
any depth versus k *dependent* chain loads, and every call site must
recompute the callee's parent frame — itself a chain walk when calling
a shallower function. On a wide out-of-order core both chains sit in
L1 and the extra entry/exit stores of the display overlap with other
work, so the difference vanishes. The display's real cost is the
call-clobbered entry it must save and restore; the static link's real
cost is the call-site setup and the deeper dependent-load chain. On
Apple Silicon they cancel.

This benchmarks the mechanisms, not general nested-function workloads:
deep_nest was grown until process launch was under 20% of runtime, and
both binaries print a single checksum integer.
