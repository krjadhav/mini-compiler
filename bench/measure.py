"""Wall-clock, best of five batches after a discarded warm-up."""
from datetime import datetime
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory
from time import perf_counter_ns


def run(argv):
    return subprocess.check_output(argv)


def milliseconds(argv):
    start = perf_counter_ns()
    run(argv)
    warm = max(1, perf_counter_ns() - start)
    repeats = max(1, min(64, 20_000_000 // warm))
    samples = []
    for _ in range(5):
        start = perf_counter_ns()
        for _ in range(repeats):
            run(argv)
        samples.append((perf_counter_ns() - start) / repeats / 1e6)
    return min(samples)


def measure(src, tmp):
    asm = tmp / "program.s"
    native = tmp / "iruka"
    compile_cmd = ["./irukac", src, "-o", asm]
    link_cmd = ["cc", asm, "runtime.o", "-o", native]
    compile_ms = milliseconds(compile_cmd)
    link_ms = milliseconds(link_cmd)
    output = run([native])
    if not re.fullmatch(rb"-?\d+\n", output):
        raise ValueError(f"{src}: expected one integer, got {output!r}")
    times = []
    for opt in ["-O0", "-O2"]:
        binary = tmp / opt
        run(["clang", opt, "-fwrapv", f"bench/equiv_c/{src.stem}.c", "-o", binary])
        if run([binary]) != output:
            raise ValueError(f"{src}: {opt} output differs from Iruka")
        times.append(milliseconds([binary]))
    elapsed = milliseconds([native])
    count = len(re.findall(r"^\t[a-z]", asm.read_text(), re.M))
    return (f"| {src.stem} | {int(output)} | {compile_ms:.3f} | {link_ms:.3f} | "
            f"{elapsed:.3f} | {times[0]:.3f} | {times[1]:.3f} | "
            f"{elapsed/times[0]:.2f} | {elapsed/times[1]:.2f} | {count} | {native.stat().st_size} |")


commit = run(["git", "rev-parse", "--short", "HEAD"]).decode().strip()
rows = [f"## {datetime.now().astimezone():%Y-%m-%d %H:%M:%S %z} — {commit}", "",
        "Best of five warmed batches, wall milliseconds including process launch. Default macOS scheduling.",
        "", "| program | output | compile | link | Iruka | clang -O0 | clang -O2 | Iruka/O0 | Iruka/O2 | instructions | bytes |",
        "|" + "---|" * 11]
with TemporaryDirectory() as directory:
    for source in sorted(Path("bench/programs").glob("*.iruka")):
        row = measure(source, Path(directory))
        print(row, flush=True)
        rows.append(row)
report = Path(".local/assets/bench.md")
report.parent.mkdir(parents=True, exist_ok=True)
with report.open("a") as dest:
    dest.write("\n".join(rows) + "\n\n")
