"""Compare display-array vs -fstatic-link-reg on deep_nest.iruka (M-series).
Run from the repository root after `make irukac runtime.o`."""
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from time import perf_counter_ns


def milliseconds(argv):
    start = perf_counter_ns()
    subprocess.check_output(argv)
    warm = max(1, perf_counter_ns() - start)
    repeats = max(1, min(64, 20_000_000 // warm))
    samples = []
    for _ in range(7):
        start = perf_counter_ns()
        for _ in range(repeats):
            subprocess.check_output(argv)
        samples.append((perf_counter_ns() - start) / repeats / 1e6)
    return min(samples)


with TemporaryDirectory() as directory:
    bins = {}
    outputs = {}
    for name, flags in [("display", []), ("static-link", ["-fstatic-link-reg"])]:
        asm = Path(directory) / f"{name}.s"
        binary = Path(directory) / name
        subprocess.run(["./irukac", *flags, "bench/programs/deep_nest.iruka",
                        "-o", asm], check=True)
        subprocess.run(["cc", asm, "runtime.o", "-o", binary], check=True)
        outputs[name] = subprocess.check_output([binary])
        bins[name] = binary
    if outputs["display"] != outputs["static-link"]:
        raise ValueError(outputs)
    times = {name: milliseconds([binary]) for name, binary in bins.items()}
    ratio = times["static-link"] / times["display"]
    print(f"output {outputs['display'].decode().strip()}")
    for name, ms in times.items():
        print(f"{name}: {ms:.3f} ms")
    print(f"static-link/display: {ratio:.3f}x")
