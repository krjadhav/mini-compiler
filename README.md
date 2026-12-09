# mini-compiler

mini-compiler is a tiny compiler for Iruka, a small language with nested functions and two compile targets. The C11 compiler, `irukac`, fits in [one source file](irukac.c) and emits either Apple Silicon assembly or a WebAssembly binary. The same Iruka program draws this Mandelbrot set on both targets using integer arithmetic and four printable characters.

![Terminal output of the Iruka Mandelbrot example, with the set drawn in hash marks and its edge traced in plus signs and dashes](docs/assets/mandelbrot.svg)

[Read the Mandelbrot program](examples/mandelbrot.iruka) · [View its plain-text output](docs/assets/mandelbrot.txt)

## Run the example

From the repository root, build the compiler with Make and a C11 compiler. To run the WebAssembly version, install Node.js as well. The compiler writes the module directly, and the included Node runner supplies the print functions.

```sh
make irukac
./irukac --wasm examples/mandelbrot.iruka -o /tmp/mandelbrot.wasm
node wasm/run.js /tmp/mandelbrot.wasm
```

On an Apple Silicon Mac with the command-line developer tools, you can also assemble and link a native executable. The [C runtime](runtime.c) supplies the native print functions.

```sh
make irukac runtime.o
./irukac examples/mandelbrot.iruka -o /tmp/mandelbrot.s
cc /tmp/mandelbrot.s runtime.o -o /tmp/mandelbrot
/tmp/mandelbrot
```

## Follow a nested function call

In the [nested-function test](tests/nested.iruka), each recursive call to `outer` gets its own `x`. When the call with `n = 5` resumes, `inc` increments that call’s `x` from 5 to 6. The program prints `6`.

```iruka
fun outer(n:int):int {
    var x:int = n;
    fun inc():int {
        x = x + 1;
        return x;
    }
    if n > 0 { outer(n - 1); }
    return inc();
}

fun main() { println outer(5); }
```

The native compiler keeps a table of active stack frames indexed by nesting depth. Each call saves the previous entry at its depth and restores it on return. That gives `inc` access to the right `x` even after another call to `outer`.

![Diagram of the display array: three global entries pointing at the innermost frame of each nesting depth, with each frame saving the old entry at fp-8](docs/assets/display-array.svg)

The classic alternative walks a chain of frame pointers with the static link in a register. `irukac` implements it as `-fstatic-link-reg`, and on an M3 Max it ties the display array — the register scheme drops the entry save and restore but pays for call-site link setup and a longer dependent-load chain. [Five rounds, median ratio 0.989](bench/results/static_link.md)

For more of the language, see how the tests [index integer arrays](tests/arrays.iruka), [choose a function overload by its arguments](tests/overloads.iruka), and [print values with or without a newline](tests/print.iruka).

## Inspect the compiler’s output

Both targets share a parser and type checker. Use `--dump-ast` to inspect the syntax tree before optimization. For native code, compare the default assembly with `-O0` to see what changes when the compiler folds constants, removes dead stores, and assigns temporary values to registers.

![Diagram of the compile pipeline: source feeds lexer, parser, sema, then codegen with optimization gates for constant folding, strength reduction, dead-store elimination, and register allocation](docs/assets/compile-pipeline.svg)

```sh
./irukac --dump-ast tests/folding.iruka
./irukac -O0 tests/folding.iruka -o /tmp/folding-O0.s
./irukac tests/folding.iruka -o /tmp/folding.s
diff -u /tmp/folding-O0.s /tmp/folding.s
```

## Check both targets

Run `make test` on Apple Silicon macOS and `make wasm-test` with Node.js. Each suite compiles the same 11 Iruka programs, runs them, and compares stdout with the [expected output files](tests/).

## Benchmark results

The [benchmark harness](bench/measure.py) checks each program’s output against its C equivalent compiled with Clang at `-O0` and `-O2`. It records compile, link, and execution times separately. Execution times include process launch.

- **Register allocation.** At revision `66db2b5`, iterative Fibonacci took 4.89 ms in Iruka, 11.19 ms in C at `-O0`, and 4.09 ms in C at `-O2`. The Mandelbrot checksum took 6.55 ms in Iruka and 6.47 ms in C at `-O0`. [Six-workload results](bench/results/register-allocation.md) · [Earlier compiler baseline](bench/results/baseline.md)

## Unexpected findings

- **Printing a checksum.** On an M3 Max, the single buffered integer output call accounted for a median 0.19% of process cycles in the Mandelbrot checksum benchmark and 0.12% in the ten-queens solver. [Print profiling method and results](bench/results/print.md)
- **Paired memory instructions.** In a separate M3 Max experiment, a loop that stored and immediately reloaded two words at one aligned address took 21% longer with paired instructions than with four scalar instructions. [Reproducer and seven alternating rounds](bench/results/ldpstp.md)
- **A register static link is not faster than a display array.** The textbook tradeoff favors the register; measured over five rounds on a workload with five nesting levels, the two schemes sit within noise of each other (median ratio 0.989). Getting it right required rebuilding the link at every call site: walking the dynamic chain reads the wrong frame when a function calls its own parent. [Mechanisms, rounds, and the miscompile](bench/results/static_link.md)
