"""Run from the repository root on Apple Silicon after make irukac runtime.o."""
from pathlib import Path
import re
from statistics import median
import subprocess
from tempfile import TemporaryDirectory

with TemporaryDirectory() as directory:
    asm = Path(directory) / "program.s"
    binary = Path(directory) / "program"
    for name, expected in [("mandelbrot", "724645"), ("nqueens", "724")]:
        subprocess.run(["./irukac", "-finstrument-print", f"bench/programs/{name}.iruka",
                        "-o", asm], check=True)
        subprocess.run(["cc", asm, "runtime.o", "-o", binary], check=True)
        shares = []
        for trial in range(10):
            run = subprocess.run([binary], check=True, capture_output=True, text=True)
            match = re.fullmatch(r"integer print calls=1 cycles=(\d+) total_cycles=(\d+)\n",
                                 run.stderr)
            if run.stdout != expected + "\n" or not match:
                raise ValueError((run.stdout, run.stderr))
            cycles, total = map(int, match.groups())
            if not 0 < cycles <= total:
                raise ValueError(run.stderr)
            if trial:
                shares.append(100 * cycles / total)
        print(f"{name}: {median(shares):.2f}% median ({min(shares):.2f}–{max(shares):.2f}%)")
