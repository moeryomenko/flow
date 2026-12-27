"""Balanced execution order and matched-round summaries for the Flow linker runs."""
import csv
import json
import math
import random
from pathlib import Path
from statistics import median

_FAMILIES = ("gcc", "clang")
_VALID = {f"{cc}-{ld}" for cc in _FAMILIES for ld in ("bfd", "mold", "wild")}
_RESAMPLES = 4000


def _check_pairs(pairs):
    if not pairs or any(not isinstance(p, str) or p not in _VALID for p in pairs):
        raise ValueError(f"invalid or empty pair list {pairs!r}")
    if len(set(pairs)) != len(pairs):
        raise ValueError(f"duplicate pair in {pairs!r}")


def schedule(pairs: list[str], rounds: int, seed: int) -> list[list[str]]:
    """Every n rounds, each of n linkers occupies every slot once per compiler."""
    _check_pairs(pairs)
    if type(rounds) is not int or rounds < 0:
        raise ValueError("invalid round count")
    rng = random.Random(seed)
    groups = {cc: [p for p in pairs if p.startswith(cc + "-")] for cc in _FAMILIES}
    families = [cc for cc in groups if groups[cc]]
    rng.shuffle(families)
    result = [[] for _ in range(rounds)]
    for cc in families:
        group = groups[cc]
        n = len(group)
        for start in range(0, rounds, n):
            # For three linkers cover all six permutations over two blocks.
            if (start // n) % 2:
                group.reverse()
            else:
                rng.shuffle(group)
            for i, shift in enumerate(rng.sample(range(n), n)):
                if start + i == rounds:
                    break
                result[start + i].extend(group[shift:] + group[:shift])
    if len(families) == 2:
        split = len(groups[families[0]])
        for i in range(1, rounds, 2):
            result[i] = result[i][split:] + result[i][:split]
    return result


def _interval(ratios, seed):
    if len(ratios) < 10:
        return None, None
    rng = random.Random(seed)
    # Each resampled item is an entire matched pair, never two independent draws.
    samples = sorted(median(rng.choices(ratios, k=len(ratios))) for _ in range(_RESAMPLES))
    return samples[_RESAMPLES // 40 - 1], samples[39 * _RESAMPLES // 40 - 1]


def summarize(rows: list[dict], pairs: list[str], expected: dict[str, int],
              seed: int) -> list[dict]:
    """Accept only a complete grid of measured rows. Round indices start at zero."""
    _check_pairs(pairs)
    if not expected or any(not isinstance(c, str) or not c.strip() or type(n) is not int
                           or n < 1 for c, n in expected.items()):
        raise ValueError("invalid case names or sample counts")
    data = {}
    for row in rows:
        case, pair, index = (row.get(k) for k in ("case", "pair", "round"))
        key = case, pair, index
        if (not isinstance(case, str) or case not in expected or pair not in pairs
                or type(index) is not int or not 0 <= index < expected[case]):
            raise ValueError(f"unexpected sample {key}")
        if key in data:
            raise ValueError(f"duplicate sample {key}")
        for field in ("wall_ms", "cpu_ms", "rss_kib", "bytes"):
            v = row.get(field)
            valid_types = (int,) if field in ("rss_kib", "bytes") else (float, int)
            if (type(v) not in valid_types or not math.isfinite(v)
                    or v < 0 or (v == 0 and field != "cpu_ms")):
                raise ValueError(f"invalid {field} for {key}")
        data[key] = row
    if len(data) != len(pairs) * sum(expected.values()):
        missing = next((c, p, i) for c, n in expected.items() for p in pairs
                       for i in range(n) if (c, p, i) not in data)
        raise ValueError(f"missing sample {missing}")

    output = []
    for case, n in expected.items():
        for pair in pairs:
            group = [data[case, pair, i] for i in range(n)]
            wall = [r["wall_ms"] for r in group]
            center = median(wall)
            base = pair.split("-")[0] + "-bfd"
            speed = low = high = None
            if base in pairs:
                ratios = [data[case, base, i]["wall_ms"] / wall[i] for i in range(n)]
                if any(not math.isfinite(x) or x <= 0 for x in ratios):
                    raise ValueError(f"invalid time ratio for {case} {pair}")
                speed = median(ratios)
                low, high = _interval(ratios, f"{seed}|{case}|{pair}")
            output.append(dict(
                case=case, pair=pair, n=n, wall_p50_ms=center,
                wall_p95_ms=sorted(wall)[(95 * n - 1) // 100],
                wall_mad_ms=median(abs(x - center) for x in wall),
                cpu_p50_ms=median(r["cpu_ms"] for r in group),
                rss_p50_kib=median(r["rss_kib"] for r in group),
                rss_max_kib=max(r["rss_kib"] for r in group),
                bytes_p50=median(r["bytes"] for r in group),
                speedup_vs_bfd=speed, speedup_ci95_low=low, speedup_ci95_high=high))
    return output


def write_summary(out: Path, summary: list[dict], label: str) -> None:
    if not summary or not label.strip():
        raise ValueError("a nonempty summary and run label are required")
    out.mkdir(parents=True, exist_ok=True)
    records = [dict(label=label, **row) for row in summary]
    with (out / "summary.csv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(records[0]))
        writer.writeheader()
        writer.writerows(records)
    (out / "summary.json").write_text(json.dumps(records, indent=2, allow_nan=False) + "\n",
                                      encoding="utf-8")
    lines = [
        f"# Flow linker measurements — {label}", "",
        "| Case | Pair | n | Wall p50 ms | Wall p95 ms | MAD ms | CPU p50 ms | RSS p50 KiB | RSS max KiB | Output p50 bytes | BFD / pair | 95% CI |",
        "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|",
    ]
    for row in summary:
        speed = row["speedup_vs_bfd"]
        factor = "—" if speed is None else f"{speed:.3f}×"
        low, high = row["speedup_ci95_low"], row["speedup_ci95_high"]
        ci = "—" if low is None else f"[{low:.3f}, {high:.3f}]"
        lines.append(
            ("| {case} | {pair} | {n} | {wall_p50_ms:.3f} | {wall_p95_ms:.3f} | "
             "{wall_mad_ms:.3f} | {cpu_p50_ms:.3f} | {rss_p50_kib:g} | {rss_max_kib} | "
             "{bytes_p50:.1f} | {factor} | {ci} |").format(**row, factor=factor, ci=ci))
    lines += [
        "", "p50 is the median. Wall p95 uses nearest rank. MAD is the unscaled median "
        "absolute deviation from the wall median. Small samples give coarse tail estimates.",
        "", "CPU is user plus system time. Linux wait4 reports the largest individual "
        "process RSS observed in the waited process tree. Concurrent RSS can be higher.",
        "", "The factor is the median of matched wall time ratios within each compiler "
        "and round. Above 1 means less time than GNU ld.bfd. A missing baseline leaves "
        "the factor empty. With at least ten rounds the interval uses a paired percentile "
        f"bootstrap with {_RESAMPLES} resamples. Serial drift can narrow this interval.",
        "", "The OS page cache can remain warm across clean builds and relinks. "
        "Compare only like workloads with matching flags, machine and job counts.", ""]
    (out / "report.md").write_text("\n".join(lines), encoding="utf-8")
