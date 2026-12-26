"""Run four isolated CMake targets. Timing is never a CTest threshold."""
import argparse
import csv
import math
from pathlib import Path
import random
from statistics import median, quantiles
import subprocess
from tempfile import mkdtemp

NAMES = ("parent", "wrap", "arm", "commit")
CASES = (
    (0, 0, 1, 400000), (0, 0, 3, 400000),
    (1, 1, 1, 20000), (1, 1, 3, 30000),
    (2, 2, 3, 30000), (2, 2, 64, 60000),
    (2, 1, 3, 30000), (1, 2, 3, 30000),
)


def measure(program, case):
    line = subprocess.check_output(
        [program, *map(str, case)], timeout=45, text=True
    ).strip()
    wall, cpu = map(float, line.split(","))
    if not (math.isfinite(wall) and wall > 0 and math.isfinite(cpu) and cpu >= 0):
        raise ValueError(f"Bad sample from {program}: {line}")
    return wall, cpu


def run(programs, dest, rounds):
    dest.mkdir(parents=True, exist_ok=True)
    folder = Path(mkdtemp(prefix="run-", dir=dest))
    print(folder, flush=True)
    rng = random.Random(137)
    cases = list(CASES)
    samples = {case: {name: [] for name in NAMES} for case in cases}
    with (folder / "raw.csv").open("x", newline="", encoding="utf-8") as out:
        writer = csv.writer(out)
        writer.writerow(["round", "variant", "P", "C", "K", "N", "wall_ns", "cpu_ns"])
        for i in range(rounds + 1):
            rng.shuffle(cases)
            for case in cases:
                for name in rng.sample(NAMES, len(NAMES)):
                    sample = measure(programs[name], case)
                    if i:
                        samples[case][name].append(sample)
                        writer.writerow([i, name, *case, *sample])
                        out.flush()

    with (folder / "summary.csv").open("x", newline="", encoding="utf-8") as out:
        writer = csv.writer(out)
        writer.writerow(["P", "C", "K", "N", "rounds",
                         *(f"{name}_wall_ns" for name in NAMES),
                         *(f"{name}_cpu_ns" for name in NAMES),
                         "paired_delta_pct", "q1_pct", "q3_pct"])
        for case, values in sorted(samples.items()):
            costs = [median(row[col] for row in values[name])
                     for col in (0, 1) for name in NAMES]
            delta = [100 * (b[0] / a[0] - 1) for a, b in
                     zip(values["parent"], values["commit"], strict=True)]
            q1, _, q3 = quantiles(delta, n=4, method="inclusive")
            writer.writerow([*case, rounds, *costs, median(delta), q1, q3])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--rounds", default=11, type=int)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--output", type=Path)
    mode.add_argument("--smoke", action="store_true")
    parser.add_argument("programs", nargs=4)
    args = parser.parse_args()
    programs = dict(zip(NAMES, args.programs, strict=True))
    if args.smoke:
        for name, program in programs.items():
            for case in ((0, 0, 3, 512), (1, 1, 1, 512), (2, 2, 3, 1024)):
                print(name, case, measure(program, case), flush=True)
    elif args.rounds < 2:
        parser.error("at least two paired rounds required")
    else:
        run(programs, args.output, args.rounds)


if __name__ == "__main__":
    main()
