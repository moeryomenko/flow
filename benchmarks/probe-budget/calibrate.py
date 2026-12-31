#!/usr/bin/env python3
"""Joint selector and CPU-ledger calibration. One new Flow runtime per trial."""
import argparse
import csv
import fcntl
import json
from itertools import product
import math
import os
from pathlib import Path
import random
import statistics
import subprocess
import sys
import time

HERE = Path(__file__).resolve().parent
from probe_support import Unsupported, check, estimate, execute, host, sha, write

BASE = "9cf15d77e3ce387b50b57c6d129d421f90811ae8"
BURST = (514, 257, 64, 64)
U64 = 2**64 - 1
COLUMNS = "sample,wall_ns,ts_ns,ves_ns,retries,ts_cpu,selected,ts_value,ves_value,cycle_ns".split(",")
METRICS = ("ts_p99_ns", "ves_p99_ns", "wall_p99_ns", "pairs_s")
TRAIN = ("dense", "sparse", "phased")
HOLDOUT = (*TRAIN, "shifted")
MODES = ("fixed", "refill", "adaptive")


def profiles(grid):
    check(type(grid) is dict and set(grid) == {"reference", "candidates", "axes"}, "grid keys")
    items = grid["candidates"]
    check(type(items) is list and 1 <= len(items) <= 64, "need 1..64 candidates")
    rows, seen = {}, set()
    for i, item in enumerate([grid["reference"], *items]):
        check(type(item) is dict and set(item) == {"rate", "scale"}, "profile keys")
        rates, scale = item["rate"], item["scale"]
        check(type(rates) is list and len(rates) == 4 and
              all(type(x) is int and 0 < x <= U64 for x in rates), "invalid rates")
        check(type(scale) is int and 1 <= scale <= 16, "invalid burst scale")
        check(rates[3] == grid["reference"]["rate"][3], "prefetch unused: keep rate identical")
        key = (*rates, scale)
        check(key not in seen, "duplicate profile")
        seen.add(key)
        rows[f"b{i}"] = dict(rate=rates, scale=scale, burst=[x * scale for x in BURST])
    return rows


def p99(xs):
    return sorted(xs)[(99 * len(xs) + 99) // 100 - 1]


KEYS = ("entry_pct", "exit_pct", "min_wins", "dwell", "ts_guard_pct")
DEFAULT = dict(zip(KEYS, (8, 4, 6, 64, 5)))
BOUNDS = dict(zip(KEYS, ((1, 40), (1, 40), (5, 8), (8, 256), (0, 5))))
WARMUP = 32
BASE_ARM = "b0-p0"
STAGES = ("screen", "train", "holdout", "smoke")
COUNTERS = ("decisions", "changes", "entries", "exits", "guard_exits", "guard_windows")


def policies(grid):
    axes = grid["axes"]
    check(isinstance(axes, dict) and set(axes) == set(KEYS), "bad policy axes")
    for key in KEYS:
        values = axes[key]
        lo, hi = BOUNDS[key]
        check(isinstance(values, list) and values and
              all(type(x) is int and lo <= x <= hi for x in values) and
              len(values) == len(set(values)) and values[0] == DEFAULT[key],
              f"invalid axis {key}: first value must be the baseline, then unique legal values")
    count = math.prod(len(v) for v in axes.values())
    check(2 <= count <= 512, "need 2..512 policies")
    return {f"p{i}": dict(zip(KEYS, v))
            for i, v in enumerate(product(*(axes[k] for k in KEYS)))}


def load_grid(path):
    def unique(items):
        check(len(dict(items)) == len(items), "duplicate grid key")
        return dict(items)
    obj = json.loads(path.read_text(), object_pairs_hook=unique)
    budgets, rules = profiles(obj), policies(obj)
    check(len(budgets) * len(rules) <= 4096, "grid too large")
    return budgets, rules


def verify_selection(rows, policy, skip=0, phase=None, seed=0):
    """Replay the entire series, including every warmup. Count measured decisions only."""
    check(0 <= skip < len(rows), "missing measured rows")
    held = "fixed"
    stats = dict.fromkeys(COUNTERS, 0)
    directions = {"entries": set(), "exits": set()}
    votes = []
    for i, (chosen, wall, ts) in enumerate(rows):
        check(0 < ts <= wall <= 2**64 - 1, "invalid observation")
        offset = i % (16 + policy["dwell"])
        if offset >= 16:
            check(chosen == held, f"unexplained switch in dwell at {i}")
            continue
        check(chosen == ("fixed" if offset % 4 in (0, 3) else "refill"),
              f"bad ABBA at {i}")
        votes.append((chosen, wall, ts))
        if offset != 15:
            continue
        a = [(w, t) for m, w, t in votes if m == "fixed"]
        b = [(w, t) for m, w, t in votes if m == "refill"]
        check(len(a) == len(b) == 8, "invalid window")
        fw = sum(x[0] * 100 <= y[0] * (100-policy["exit_pct"]) for x, y in zip(a, b))
        rw = sum(y[0] * 100 <= x[0] * (100-policy["entry_pct"]) for x, y in zip(a, b))
        guard = max(t for _, t in b) * 100 > max(t for _, t in a) * (100+policy["ts_guard_pct"])
        new = ("fixed" if guard or fw >= policy["min_wins"]
               else "refill" if rw >= policy["min_wins"] else held)
        if i >= skip:
            stats["decisions"] += 1
            stats["guard_windows"] += int(guard)
            # A final vote is not a switch until a measured hold actually ran.
            if new != held and i + 1 < len(rows):
                check(rows[i+1][0] == new, f"wrong first dwell observation at {i+1}")
                stats["changes"] += 1
                field = "entries" if new == "refill" else "guard_exits" if guard else "exits"
                stats[field] += 1
                # Exclude warmup, guard exits and votes straddling a phase boundary.
                if field in directions and phase and i-15 >= skip:
                    labels = {phase_at(phase, j-skip, seed) for j in range(i-15, i+2)}
                    if len(labels) == 1:
                        directions[field].update(labels)
        held = new
        votes.clear()
    stats["vote_phases"] = {k: sorted(v) for k, v in directions.items()}
    return stats


def evidence(lines, mode, budget, rule):
    def expect(prefix, values):
        expected = prefix + ",".join(map(str, values))
        check([s for s in lines if s.startswith(prefix)] == [expected], f"missing or wrong {prefix}")
    expect("P2 charge witnesses=", [{"fixed": 1, "refill": 2, "adaptive": 3}[mode]])
    expect("P2 policy=", [rule[k] for k in KEYS])
    expect("P2 budget=", [*budget["rate"], budget["scale"]])
    warm = []
    for s in lines:
        if s.startswith("P2 warmup="):
            fields = s.split("=", 1)[1].split(",")
            check(len(fields) == 4 and fields[0] == str(len(warm)), "warmup order")
            check(all(0 < len(x) <= 20 and x.isascii() and x.isdigit() for x in fields[2:]),
                  "warmup timing")
            warm.append((fields[1], int(fields[2]), int(fields[3])))
    check(len(warm) == (WARMUP if mode == "adaptive" else 0), "warmup count")
    return warm


def phase_at(phase, i, seed):
    if phase == "shifted":
        x = (i + seed % 512) % 512
        return "sparse" if 37 <= x < 186 or x >= 269 else "dense"
    if phase == "phased":
        return "sparse" if i // 256 % 2 else "dense"
    return phase



def parse(file, count, cpus, mode, phase, policy, seed, warm):
    check(len(warm) == (WARMUP if mode == "adaptive" else 0), "warmup count")
    source = csv.reader(file, strict=True)
    check(next(source, None) == COLUMNS, "unexpected CSV schema")
    rows, outputs, ves, cycles = [], [], [], []
    retries = 0
    cpu_counts = {str(cpu): 0 for cpu in cpus[:2]}
    by_phase = {}
    for i, fields in enumerate(source):
        check(i < count and len(fields) == len(COLUMNS), f"extra/malformed row {i}")
        values = fields[:6] + fields[7:]
        check(all(len(x) <= 20 and x.isascii() and x.isdigit() for x in values),
              f"nonintegral metric {i}")
        sample, wall, ts, vector, attempts, cpu, a, b, cycle = map(int, values)
        selected = fields[6]
        check(sample == i and 0 < ts <= wall <= cycle <= 2**63 - 1 and 0 < vector <= wall,
              f"time/index mismatch {i}")
        check(a <= U64 and b <= U64 and attempts <= 100000, "invalid output/retry count")
        check(cpu in cpus[:2], "TS migrated outside worker set")
        check(selected in MODES[:2] and (mode == "adaptive" or selected == mode),
              f"unexpected kernel {selected}")
        cpu_counts[str(cpu)] += 1
        outputs.append((a, b))
        retries += attempts
        rows.append((selected, wall, ts))
        ves.append(vector)
        cycles.append(cycle)
        label = phase_at(phase, i, seed)
        bucket = by_phase.setdefault(label, {"fixed": 0, "refill": 0})
        bucket[selected] += 1
    check(count == len(rows) and count > 0, "incomplete process")
    decisions = (verify_selection(warm + rows, policy, WARMUP, phase, seed) if mode == "adaptive"
                 else dict.fromkeys(COUNTERS, 0))
    wall = [r[1] for r in rows]
    ts = [r[2] for r in rows]
    return dict(pairs_s=count * 1e9 / sum(cycles), wall_p99_ns=p99(wall),
                cycle_p99_ns=p99(cycles), cycle_sum_ns=sum(cycles),
                ts_p99_ns=p99(ts), ves_p99_ns=p99(ves), samples=count,
                wall_median_ns=statistics.median(wall), retries=retries, ts_cpu=cpu_counts,
                selection=by_phase, **decisions), outputs


def plan(arms, phases, seed, blocks, stage):
    check(len(set(arms)) == len(arms) and arms, "duplicate or empty arm list")
    index = STAGES.index(stage)
    rng = random.Random(seed + (index << 65))
    result = []
    for i in range(blocks):
        if stage == "holdout" or i % 2 == 0:
            order = [(phase, arm) for phase in phases for arm in arms]
            rng.shuffle(order)
        else:
            order = order[::-1]
        # Four disjoint residue classes for screen, training, holdout and smoke.
        result.append(dict(seed=seed + 4 * i + index, order=order))
    return result


def compare(blocks, phases, arm, base):
    return {phase: {m: estimate([b[phase][arm][m] / b[phase][base][m] for b in blocks])
                    for m in METRICS} for phase in phases}


def limits(result, floor, ceiling, confirm):
    reasons = []
    for phase, entries in result.items():
        for metric, stat in entries.items():
            ci = stat["pointwise_ci95"]
            if confirm and ci is None:
                reasons.append(f"{phase}/{metric}: no interval")
                continue
            throughput = metric == "pairs_s"
            value = ci[0 if throughput else 1] if confirm else stat["median"]
            if (value < floor if throughput else value > ceiling):
                reasons.append(f"{phase}/{metric}={value:.6g}")
    return reasons


def order_unique(items):
    return list(dict.fromkeys(items))


def screen_arms(budgets, rules):
    return [f"{b}-{p}" for b in budgets for p in rules]


def training_arms(candidates):
    result = [BASE_ARM, "b0-fixed"]
    for arm in candidates:
        b, p = arm.split("-")
        result.extend([arm, f"{b}-p0", f"b0-{p}", f"{b}-fixed"])
    return order_unique(result)


def controls(arm):
    b, p = arm.split("-")
    mandatory = order_unique([BASE_ARM, "b0-fixed", b+"-fixed", b+"-p0", "b0-"+p])
    return [a for a in mandatory if a != arm]


def confirmation_arms(arm):
    b = arm.split("-")[0]
    return order_unique([arm, *controls(arm), "b0-refill", b+"-refill"])


def usage(blocks, phases, arm, confirm, max_switches):
    """Count changes of incumbent, excluding forced sampling transitions."""
    data, reasons = {}, []
    for phase in phases:
        stats = [block[phase][arm] for block in blocks]
        rate = estimate([s["changes"] * 1000 / s["samples"] for s in stats])
        both = sum(any(a != b for a in s["vote_phases"]["entries"]
                       for b in s["vote_phases"]["exits"]) for s in stats)
        data[phase] = dict(changes_per_1000=rate, blocks_with_both_votes=both)
        if confirm and rate["pointwise_ci95"] is None:
            reasons.append(phase + "/no churn interval")
        else:
            high = rate["pointwise_ci95"][1] if confirm else rate["median"]
            if high > max_switches:
                reasons.append(f"{phase}/changes_per_1000={high:.4g}")
        if phase in ("phased", "shifted") and 2 * both < len(blocks):
            reasons.append(f"{phase}/insufficient two-way switch evidence ({both}/{len(blocks)})")
    return data, reasons


def screen(blocks, budgets, rules, keep, max_switches, floor, ceiling):
    # Budget-stratified racing. No budget is fixed or discarded in this step.
    shortlist, detail = [], {}
    for b in budgets:
        choices = []
        for p in rules:
            arm = b + "-" + p
            if p == "p0":
                if arm != BASE_ARM:
                    shortlist.append(arm)
                continue
            probe = compare(blocks, TRAIN, arm, BASE_ARM)
            local = compare(blocks, TRAIN, arm, b+"-p0")
            activity, weak = usage(blocks, TRAIN, arm, False, max_switches)
            misses = [*limits(probe, floor, ceiling, False), *limits(local, floor, ceiling, False)]
            speed = min(x["pairs_s"]["median"] for x in probe.values())
            tail = max(x[k]["median"] for x in probe.values() for k in METRICS[:3])
            churn = max(x["changes_per_1000"]["median"] for x in activity.values())
            rank = (len(weak), len(misses), max(tail / ceiling, floor / speed), churn, -speed, arm)
            detail[arm] = dict(rank=rank, weak=weak, missed=misses)
            choices.append(rank)
        shortlist.extend(row[-1] for row in sorted(choices)[:keep])
    return shortlist, detail


def assess(blocks, phases, arm, floor, ceiling, max_switches, confirm):
    comparisons, failures = {}, []
    guards = controls(arm)
    considered = confirmation_arms(arm)[1:] if confirm else guards
    for control in considered:
        comparison = compare(blocks, phases, arm, control)
        comparisons[control] = comparison
        if control in guards:
            failures.extend(control + "/" + r for r in limits(comparison, floor, ceiling, confirm))
    activity, problems = usage(blocks, phases, arm, confirm, max_switches)
    return dict(comparisons=comparisons, activity=activity, gates=guards,
                failures=failures + problems)


def choose(blocks, candidates, budgets, floor, ceiling, max_switches):
    # Preserve the shared-budget objective. Within the smallest adequate
    # cap and burst, prefer fewer changes when speed lies within 1% of best.
    details, feasible = {}, []
    for arm in candidates:
        check(arm != BASE_ARM, "baseline is a control")
        result = assess(blocks, TRAIN, arm, floor, ceiling, max_switches, False)
        details[arm] = result
        if result["failures"]:
            continue
        b, p = arm.split("-")
        cap = max(x / y for x, y in zip(budgets[b]["rate"][:3], budgets["b0"]["rate"][:3]))
        base = result["comparisons"][BASE_ARM]
        speed = min(x["pairs_s"]["median"] for x in base.values())
        tail = max(x[k]["median"] for x in base.values() for k in METRICS[:3])
        churn = max(x["changes_per_1000"]["median"] for x in result["activity"].values())
        result["objective"] = dict(cap=cap, scale=budgets[b]["scale"], worst_speed=speed,
                                   worst_tail=tail, max_median_switches=churn)
        feasible.append((cap, budgets[b]["scale"], speed, churn, tail, p != "p0", arm))
    if not feasible:
        return None, details
    resource = min(r[:2] for r in feasible)
    group = [r for r in feasible if r[:2] == resource]
    cutoff = max(r[2] for r in group) * 0.99
    winner = min((r for r in group if r[2] >= cutoff),
                 key=lambda r: (r[3], r[4], -r[2], r[5], r[6]))
    return winner[-1], details


def validate(blocks, winner, floor, ceiling, max_switches):
    return assess(blocks, HOLDOUT, winner, floor, ceiling, max_switches, True)



def machine(cpus):
    data = host(cpus)
    for record in data["placement"]:
        root = Path("/sys/devices/system/cpu") / ("cpu" + str(record["cpu"]))
        for key in ("cpufreq/scaling_governor", "cpufreq/energy_performance_preference",
                    "microcode/version"):
            p = root / key
            record[key] = p.read_text().strip() if p.exists() else None
    data["cpu_max"] = (Path("/sys/fs/cgroup/cpu.max").read_text().strip()
                       if Path("/sys/fs/cgroup/cpu.max").exists() else None)
    return data


def capture(d, folder, arm, phase, seed):
    name, variant = arm.split("-")
    mode = variant if variant in ("fixed", "refill") else "adaptive"
    policy = d["policies"][variant if mode == "adaptive" else "p0"]
    profile = d["profiles"][name]
    exe, cpus = d["binary"], d["cpus"]
    cmd = [exe, *map(str, cpus), str(d["samples"]), str(seed), phase, mode,
           *map(str, profile["rate"]), str(profile["scale"]), *(str(policy[k]) for k in KEYS)]
    folder.mkdir()
    receipt = dict(command=cmd, sha256=d["sha256"], started_utc=time.time())
    write(folder / "receipt.json", receipt)
    check(sha(exe) == d["sha256"] and machine(cpus) == d["host"], "host or binary drift")
    execute(cmd, cpus, d["timeout"], folder, receipt)
    check(sha(exe) == d["sha256"] and machine(cpus) == d["host"], "host or binary drift")
    stderr = folder / "stderr.log"
    warm = evidence(stderr.read_text().splitlines(), mode, profile, policy)
    receipt["stderr_sha256"] = sha(stderr)
    raw = folder / "samples.csv"
    receipt["samples_sha256"] = sha(raw)
    write(folder / "receipt.json", receipt)
    with raw.open(newline="") as src:
        stats, outputs = parse(src, d["samples"], cpus, mode, phase, policy, seed, warm)
    write(folder / "stats.json", stats)
    return stats, outputs


def check_inputs(reference, seed):
    if not set(TRAIN).issubset(reference):
        return
    dense, sparse = reference["dense"][0], reference["sparse"][0]
    check(dense[0] == sparse[0] and dense[1] != sparse[1], "unidentifiable dense/sparse outputs")
    truth = {"dense": dense, "sparse": sparse}
    for phase, outputs in reference.items():
        check(all(value == truth[phase_at(phase, i, seed)] for i, value in enumerate(outputs)),
              "wrong workload or phase schedule")


def run_blocks(d, root, layout):
    root.mkdir()
    write(root / "order.json", layout)
    blocks, inputs = [], set()
    for i, group in enumerate(layout):
        block, reference = {}, {}
        print(f"{root.name} {i+1}/{len(layout)}", flush=True)
        for phase, arm in group["order"]:
            stats, outputs = capture(d, root / f"{i:03d}-{phase}-{arm}", arm, phase, group["seed"])
            check(reference.setdefault(phase, outputs) == outputs, "checksum differs across arms")
            block.setdefault(phase, {})[arm] = stats
        check_inputs(reference, group["seed"])
        if "dense" in reference:
            digest = reference["dense"][0][0]
            check(digest not in inputs, "same TS result on disjoint seeds")
            inputs.add(digest)
        blocks.append(block)
    write(root / "blocks.json", blocks)
    return blocks


def summary(root, winner, comparisons, status, reasons, data, design, proposed):
    b, p = winner.split("-")
    profile, policy = design["profiles"][b], design["policies"][p]
    label = f"Профиль `{winner}`" if proposed else "Нет кандидата. Показан эталон `b0-p0`"
    lines = ["# TS / VES · проверка на отложенных данных", "",
             f"Решение по метрикам **{status}**. Итог запуска проверь в `status.json`. {label}, режим `adaptive`.",
             f"Модель CPU — {design['host'].get('model', '—')}. Блоков — {len(data)}.",
             f"Скорости `{profile['rate']}`, ёмкости `{profile['burst']}`.",
             f"Порог входа {policy['entry_pct']}%, выхода {policy['exit_pct']}%, "
             f"голосов {policy['min_wins']}/8, удержание {policy['dwell']}, TS guard {policy['ts_guard_pct']}%.",
             f"Лимит смен на 1 000 графов — {design['max_switches']}.",
             f"Минимальная относительная скорость {design['floor']:.3f}. "
             f"Максимальный относительный p99 {design['ceiling']:.3f}.",
             "", "## Медианы по процессам", "",
             "Время указано в наносекундах. Сигнал VES включает ожидание координатора. "
             "Частота пар включает выбор и проверку результата.", "",
             "| Вариант | Фаза | p99 TS | p99 VES | p99 графа | Пар/с |",
             "|---|---|---:|---:|---:|---:|"]
    for phase in HOLDOUT:
        for arm in sorted(data[0][phase]):
            stats = [block[phase][arm] for block in data]
            cells = [f"{statistics.median(s[key] for s in stats):.1f}" for key in METRICS]
            lines.append("| " + " | ".join([arm, phase, *cells]) + " |")
    lines.extend(["", "## Поведение контроллера", "",
                  "Доля refill включает пробы. Счётчики суммируются по блокам. "
                  "Отдельно показан возврат по ограничению TS. Обучение и прогрев исключены.", "",
                  "| Вариант | Фаза | Refill | Окна | Вход | Выход | По TS | Смен/1000 | Повторы подачи |",
                  "|---|---|---:|---:|---:|---:|---:|---:|---:|"])
    for phase in HOLDOUT:
        for arm in sorted(data[0][phase]):
            if "-p" not in arm:
                continue
            stats = [block[phase][arm] for block in data]
            count = sum(s["samples"] for s in stats)
            refills = sum(x["refill"] for s in stats for x in s["selection"].values())
            cells = [str(sum(s[key] for s in stats)) for key in ("decisions", "entries", "exits", "guard_exits")]
            cells.extend([f"{sum(s['changes'] for s in stats)*1000/count:.2f}", str(sum(s["retries"] for s in stats))])
            lines.append("| " + " | ".join([arm, phase, f"{refills/count:.1%}", *cells]) + " |")
    lines.extend(["", "## Проверка гистерезиса", "",
                  "Нужны подтверждённые переходы по голосам в противоположных фазах. "
                  "Отдельно проверяется верхняя граница частоты смен.", "",
                  "| Нагрузка | Блоки с двумя направлениями | Медиана смен/1000 | Верхняя граница |",
                  "|---|---:|---:|---:|"])
    usage_stats, _ = usage(data, HOLDOUT, winner, True, design["max_switches"])
    for phase, info in usage_stats.items():
        changes = info["changes_per_1000"]
        both = (f"{info['blocks_with_both_votes']}/{len(data)}"
                if phase in ("phased", "shifted") else "—")
        lines.append(f"| {phase} | {both} | {changes['median']:.3f} | {changes['pointwise_ci95'][1]:.3f} |")
    lines.extend(["", "## Парные отношения к контролю", "",
                  "Обязательные сравнения — " + ", ".join(controls(winner)) + ".",
                  "Медиана и точечный 95% интервал. Для задержек меньшее значение лучше, "
                  "для скорости большее. Принудительный refill показан для диагностики.", "",
                  "| Контроль | Фаза | p99 TS | p99 VES | p99 графа | Пар/с |",
                  "|---|---|---:|---:|---:|---:|"])
    for name, result in comparisons.items():
        for phase, stats in result.items():
            cells = []
            for key in METRICS:
                val = stats[key]
                lo, hi = val["pointwise_ci95"]
                cells.append(f"{val['median']:.3f} [{lo:.3f}, {hi:.3f}]")
            lines.append("| " + " | ".join([name, phase, *cells]) + " |")
    if reasons:
        lines.extend(["", "## Ограничения, которые не выполнены", ""] + ["- " + r for r in reasons])
    (root / "report.md").write_text("\n".join(lines) + "\n")


def header(budget, policy):
    def group(values):
        return "{" + ", ".join(str(x) + "ULL" for x in values) + "}"
    return ("#pragma once\n#include <flow/cpu/probe-selector.hpp>\n#include <flow/runtime.hpp>\n\n"
            "namespace calibrated_flow {\n"
            "inline constexpr flow::runtime_fixed_cpu_profile profile{\n    "
            + group(budget["rate"]) + ",\n    " + group(budget["burst"])
            + "};\ninline constexpr flow::cpu::probe_policy policy{\n    "
            + ",\n    ".join("." + k + " = " + str(policy[k]) + "U" for k in KEYS)
            + "};\nstatic_assert(policy.valid());\n} // namespace calibrated_flow\n")


def preview(budgets, rules, args):
    n, m = len(budgets), len(rules)
    k = m-1 if args.exhaustive else min(m-1, args.keep)
    screen_n = 0 if args.exhaustive else n*m*len(TRAIN)*args.screen_blocks
    # Training includes the baseline policy on every budget, same-policy
    # controls at b0, and fixed per budget. Duplicate controls run only once.
    extra = min(m-1-k, (n-1)*k)
    train_n = (n*(2+k) + extra)*len(TRAIN)*args.blocks
    holdout_n = 8*len(HOLDOUT)*args.blocks
    return dict(budgets=n, policies=m, combinations=n*m, search="full" if args.exhaustive else "screen",
                screen_processes=screen_n, train_processes_max=train_n,
                holdout_processes_max=holdout_n, smoke_processes=4*len(TRAIN),
                full_processes_max=screen_n+train_n+holdout_n,
                measured_graphs_max=screen_n*1024 + (train_n+holdout_n)*args.samples,
                train_phases=TRAIN, holdout_phases=HOLDOUT, baseline=DEFAULT,
                seed_formula="seed + 4*i + stage index", stages=STAGES)


def source_ids():
    paths = [HERE / name for name in ("calibrate.py", "probe_support.py", "probe.cpp", "CMakeLists.txt")]
    for name in ("patches/flow-p01.patch", "patches/flow-p2.patch", "BASE_COMMIT"):
        path = HERE.parent / name
        if path.is_file():
            paths.append(path)
    return {path.name: sha(path) for path in paths}


def campaign(args, out):
    current = machine(args.cpus)
    binary = args.exe.resolve(strict=True)
    check(binary.is_file() and os.access(binary, os.X_OK), "not an executable")
    grid_hash = sha(args.grid)
    budgets, rules = load_grid(args.grid)
    check(grid_hash == sha(args.grid), "grid changed during loading")
    d = dict(base=BASE, sha256=sha(binary), binary=str(binary), grid_sha256=grid_hash,
             kit_sources=source_ids(), host=current, cpus=args.cpus, profiles=budgets,
             policies=rules, seed=args.seed, samples=512 if args.smoke else args.samples, blocks=1 if args.smoke else args.blocks,
             screen_blocks=args.screen_blocks, screen_samples=1024, keep=args.keep, timeout=args.timeout,
             floor=args.min_speed, ceiling=args.max_tail, max_switches=args.max_switches,
             kind="smoke" if args.smoke else "calibration", planned=preview(budgets, rules, args),
             workload=dict(ids=64, hops=16, rounds=4, words=4096, warmup=WARMUP,
                           phase_length=256, shifted_boundaries=[37, 186, 269, 512],
                           ts_charge=[257, 1, 0, 0]))
    write(out / "design.json", d)
    design_hash = sha(out / "design.json")

    def run(stage, arms, phases, n, samples):
        layout = plan(arms, phases, args.seed, n, stage)
        return run_blocks(dict(d, samples=samples), out / stage, layout)

    if args.smoke:
        run("smoke", [BASE_ARM, "b0-fixed", "b0-refill", "b1-p1"], TRAIN, 1, 512)
        return "SMOKE_ONLY"

    all_arms = screen_arms(budgets, rules)
    if args.exhaustive:
        candidates, ranking = all_arms[1:], {}
    else:
        pilot = run("screen", all_arms, TRAIN, args.screen_blocks, 1024)
        candidates, ranking = screen(pilot, budgets, rules, args.keep, args.max_switches,
                                     args.min_speed, args.max_tail)
    write(out / "shortlist.json", dict(candidates=candidates, ranking=ranking))
    training = run("train", training_arms(candidates), TRAIN, args.blocks, args.samples)
    bounds = (args.min_speed, args.max_tail, args.max_switches)
    selected, details = choose(training, candidates, budgets, *bounds)
    winner = selected or BASE_ARM
    b, p = winner.split("-")
    arms = confirmation_arms(winner)
    frozen = dict(selected=selected, tested=winner, budget=budgets[b], policy=rules[p],
                  controls=arms[1:], gates=controls(winner), training=details)
    write(out / "selection.json", frozen)
    selection_hash = sha(out / "selection.json")
    # Final holdout checks exactly one frozen point. No post-hoc reselection.
    validation = run("holdout", arms, HOLDOUT, args.blocks, args.samples)
    result = validate(validation, winner, *bounds)
    failures = result["failures"]
    if selected is None:
        failures.append("No joint candidate passed training")
    status = "INCONCLUSIVE" if failures else "VALIDATED"
    check(current == machine(args.cpus) and sha(binary) == d["sha256"]
          and sha(args.grid) == grid_hash and source_ids() == d["kit_sources"]
          and sha(out / "design.json") == design_hash
          and sha(out / "selection.json") == selection_hash, "drift before profile publication")
    write(out / "validation.json", dict(result, tested=winner, selected=selected, status=status,
                                         selection_sha256=selection_hash))
    summary(out, winner, result["comparisons"], status, failures, validation, d, selected)
    if not failures:
        dest, temp = out / "validated", out / ".pending"
        temp.mkdir()
        write(temp / "profile.json", dict(budget=budgets[b], policy=rules[p], tested=winner,
              mode="adaptive", authority="local-experiment-only", design_sha256=design_hash,
              selection_sha256=selection_hash, results_sha256=sha(out / "validation.json"),
              host=current, binary_sha256=d["sha256"], grid_sha256=grid_hash,
              workload=d["workload"]))
        (temp / "profile.hpp").write_text(header(budgets[b], rules[p]))
        temp.rename(dest)
    return status


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--check", action="store_true", help="check the Ryzen host and placement")
    action.add_argument("--smoke", action="store_true", help="exercise the binary without selecting a profile")
    action.add_argument("--plan", action="store_true", help="validate the grid and print bounds without measuring")
    parser.add_argument("--cpus", nargs=5, type=int, metavar=("A", "B", "IO", "RET", "PRODUCER"))
    parser.add_argument("--exe", type=Path)
    parser.add_argument("--grid", type=Path, default=HERE / "grid.json")
    parser.add_argument("--out", type=Path)
    parser.add_argument("--blocks", type=int, default=8)
    parser.add_argument("--samples", type=int, default=2048)
    parser.add_argument("--screen-blocks", type=int, default=2)
    parser.add_argument("--keep", type=int, default=2, help="non-default policies to retain per budget")
    parser.add_argument("--exhaustive", action="store_true", help="skip screening and fully measure all pairs")
    parser.add_argument("--seed", type=int, default=7800)
    parser.add_argument("--timeout", type=float, default=120)
    parser.add_argument("--min-speed", type=float, default=0.98)
    parser.add_argument("--max-tail", type=float, default=1.05)
    parser.add_argument("--max-switches", type=float, default=12, help="incumbent changes per 1000 graphs")
    args = parser.parse_args()
    check(math.isfinite(args.timeout) and args.timeout > 0, "timeout must be positive")
    check(0 < args.min_speed <= 1 and 1 <= args.max_tail <= 2, "invalid QoS bounds")
    check(0 < args.max_switches <= 1000 and 1 <= args.keep <= 511, "invalid churn or shortlist size")
    check(2 <= args.screen_blocks <= 100 and args.screen_blocks % 2 == 0, "need 2..100 even screen blocks")
    check(6 <= args.blocks <= 100 and args.blocks % 2 == 0, "use 6..100 even blocks")
    check(0 <= args.seed <= U64 - 4 * max(args.blocks, args.screen_blocks), "invalid seed")
    check(1024 <= args.samples <= 100000 and args.samples % 512 == 0,
          "samples must be a multiple of 512, >=1024")
    if args.plan:
        print(json.dumps(preview(*load_grid(args.grid), args), indent=2))
        return 0
    if not args.cpus:
        parser.error("--cpus is required for measurement or host checks")
    if args.check:
        print(json.dumps(machine(args.cpus), indent=2))
        return 0
    if not args.exe or not args.out:
        parser.error("--exe and --out are required")
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    try:
        with open("/tmp/flow-performance.lock", "a") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            status = campaign(args, out)
        write(out / "status.json", {"status": status})
        return 3 if status == "INCONCLUSIVE" else 0
    except BaseException as e:
        write(out / "status.json", {"status": "UNSUPPORTED" if isinstance(e, Unsupported)
                                    else "INCOMPLETE", "reason": str(e)})
        raise


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Unsupported as exc:
        print("UNSUPPORTED", exc, file=sys.stderr)
        sys.exit(77)
    except (OSError, ValueError, csv.Error, subprocess.SubprocessError) as exc:
        sys.exit(f"INCOMPLETE {exc}")
