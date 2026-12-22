# Native evidence handoff for a candidate decision

G4 adoption requires an explicit owner decision on this procedure. The
[frozen preflight](../release-preflight.md), [manifest](../release-manifest.json),
[methodology](../release-methodology.md) and specification binding retain
their existing bytes and gates. The current manifest supports validation of
synthetic development evidence. Keep development runs and their receipts outside the
release evidence index.

## Responsibilities and ordering

The release owner approves the candidate scope, a specific Git revision and
tree, the exact archive hashes, the comparison procedure and the final G4
decision. An independent custodian approves each phase request for a named
host, cgroup, reservation and private durable store. The custodian controls
held-out inputs and the run journal. A verifier independent of the capture
operator reproduces replay and scoring from sealed raw captures and supplies
the per-cell verdicts. Obtain the trust configuration, authenticated pins and
the distinct owner and custodian keys through independent channels.

1. **Before calibration** freeze the provisional calibration manifest,
   checkout and tree, build receipt, binary role hashes, linked dependencies,
   topology, affinity, CPU and memory quotas, generator-delay limits, private
   IPv4 namespace where applicable, store and reservation. Use the actual
   capacity and resource observations to verify saturation and affinity. Bind
   the calibration plan, request and separate authorizations for both roles.
   Use six calibration pairs per cell, with fresh processes and one arm
   active at a time. Calibration inputs are independent of held-out inputs.
2. **Before held-out access** verify the calibration outputs and freeze
   operating points, family/case/load order, classes, budgets, capture windows,
   quality exclusions, workload and metric registry for each cell. Bind the
   accepted calibration report in `release-qualification-v4`. Freeze separate
   held-out plans and commitments for sixteen primary pairs and two reserves,
   one reserve for each arm order. Both roles sign the held-out request after
   this freeze. Seal the inputs under the operation-time custody protocol.
3. **During capture** use only the independently authorized phase and exact
   revision, build and reservation. Write the started event before each arm.
   Persist the complete native NDJSON, actual process and placement identity,
   hash-bound descriptors and ledger, exit status, drain and teardown receipt.
   Preserve request and arm order. A reserve requires a matched pair and a
   preregistered capture defect. Preserve the discarded pair and its reason.
   A missing arm, insufficient tail population, measured loss or correctness
   failure stays visible. Recovery uses a new authorization for the recorded
   spent attempt and next action.
4. **Before verdict** bind the original request and evidence index to separate
   evidence-acceptance decisions. Have the verifier resolve the complete
   ordered set of roles beneath the trusted directory, authenticate all pins
   and bytes, and replay both arms against pinned inputs. Report phase and
   store, revision/tree, plan/qualification/receipt/report digests, witnessed
   metric populations, retained attempts and the outcome for each cell.

## Offline validation and the remaining real boundary

Use the [R01–R03 contract](../release-successor.md) for phase schemas and
the [whole-arm contract](../paired-score/whole-arms.md) for arm descriptors.
`role_resolution.RoleResolver` resolves byte-pinned metadata.
`composition.validate_real_metadata` checks phase and binary-role bindings.
`qualification.validate` binds the v4 qualification to the signed request,
calibration evidence and independent build identity. Use
`evidence_acceptance.validate` on the signed evidence index and pinned
original request. The verifier then needs actual captured bytes and native
replay, keyed by the exact cell, arm and slot. The metric registry checks
metric observations and populations against the independently pinned plan.

The `native_evidence.validate` entry point continues to accept synthetic
signed metadata. The offline successor entry point is `readiness.inspect`.
Use the [budgeted release contract](../release-successor-budgeted.md) and its
independently pinned evidence policy for current release inspection.
It verifies real-mode metadata, a separately pinned journal and accepted
evidence index with existing validators. It then invokes native replay and
checks the submitted score against the recomputed outcomes. An independent
inspection host supplies the store verifier, custody verifier, process
observations and capture bindings. Operational custody and provisioning those
verifiers require separate approval.

A trusted runner can call `readiness.main(argv, trusted_inputs=...)` with
independently provisioned inputs. Running the module without those inputs
produces a blocked report. For example:

```sh
python3 -B benchmarks/release_successor/readiness.py \
  --phase calibration --scope pre-capture
```

For an offline diagnostic over a selected set of cells, the trusted host
sets `diagnostic=True` or invokes the entry point with `--diagnostic`. Omit
`coverage`. The resolver reads the phase manifest using the digest from the
independently pinned real trust record. Its ordered cells define the
diagnostic scope. The role map supplies each role for exactly those cells.
The host still supplies the same signatures, store verification, v4
qualification for held-out cells, and post-capture evidence for that
selection. A successful report has status `diagnostic`, lists the exact
`diagnostic_cells`, and has `authorizes_run=false`. Full-phase inspection
requires the complete planner coverage.

In post-capture mode, `release-capture-journal-v1` is a read-only snapshot
with `store_id`, `phase`, `request_sha256`, `evidence_index_sha256` and
`attempts`. Each attempt carries its zero-based `ordinal`, `family`,
`case`, `load`, `slot_id` and ordered `arms`. An arm carries its label in
`arm`, positive `start_sequence` and `finish_sequence`, the ordered
`effective_block_sha256` commitments and its `capture_sha256`. Only unused
reserves have an empty arm list. A missing capture keeps the result blocked.
The snapshot and its pin come from the independent custodian.

For each fixed/candidate cell, pass the independently supplied plan digest
with the sealed `paired-score-plan-v1` and `paired-score-receipts-v1` files.
The preflight planner describes matrix coverage and does not issue this digest.

```sh
python3 -B benchmarks/paired-score/score.py "$cell_plan" "$cell_receipts" \
  --plan-sha256 "$independent_plan_sha256" > "$cell_score"
```

Retain the scorer exit, original per-arm populations, effects, and intervals.
Use nearest-rank tails and the fourth and thirteenth sorted effects for the
two-sided median interval at sixteen pairs. A bound crossed by an interval,
insufficient samples or an undefined ratio remains inconclusive. The scorer
reports the comparison and leaves `release_status` inconclusive. A separate
G4 decision requires every expected cell, real provenance, passing applicable
observations and both signers' decisions. An offline `ready` result confirms
only the supplied offline prerequisites. Record confirmed correctness or
progress failures as failures even when capture-quality checks also fail.

## Remaining native observations

Freeze the interval, load, cutoff, class populations, expected sample counts
and allowed exclusions before capture. The applicable criteria remain those
of the frozen methodology and each qualified plan.

| Family | Required witness or scope to approve before capture |
|---|---|
| Scan | Record the RSS baseline before offers and peak from the same observation scope through cutoff. Separate the post-cutoff drain interval. Use complete process high-water evidence for a peak claim and record sample coverage separately. |
| Chase | Record incremental RSS and attributable class costs from scheduler admissions and actual activity. For affine chase, record one background chain, hop count, prefetch settings and actual class. Its current one-hop work in class 0 has limited scope. |
| Mixed TS/VES | Record the real class IDs, work admitted and completed per class, CPU/resource attribution and incremental RSS. The affine chase background does not establish a third TS/VES class. |
| Saturated SMT | Freeze block geometry, windows, throughput profile, pair placement, actual simultaneous sibling work and required sample floors. Keep old and new deadline variants distinct. The development trial does not qualify a release cell. |
| FILE | Record a separate incremental RSS observation and exact arm geometry. Buffered memfd covers buffered transfer effects. Durable storage requires a separately approved device and durability test. |
| Ordinary TCP | Prove effective ordinary multishot and record the absence of fallback in a private IPv4 loopback namespace. Join native CQE, cancel acknowledgement and release/retirement events. Reconstruct the exact retained peak from all accounted ownership transitions and independently observe incremental RSS. |
| Cancel | Join each target, native cancellation acknowledgement and late CQE to the original request and release event. Account peak retained exactly and measure incremental RSS independently. |
| Memory | Verify independent processes, input provenance, private mapping geometry, observed residency and the separate root charge cap. Keep sampled RSS, residency and arena accounting distinct. |
| Shutdown | Preserve independent inputs and the effective seal schedule, classify post-seal refusal and overlap separately, and record accepted obligations through drain. Post-seal rejects have no completed latency population. |

An observation is eligible only when the independent verifier can reproduce
its derivation with all required events and the correct population. Until
the owner and custodian approve the real procedure and that verifier accepts
its output, report PERF-01 and G4 as unresolved.

## Linux 7.3 series qualification

The Linux qualification amendment changes the source specification digest.
Keep the v2 preflight, manifest and methodology on their historical spec
binding. For real data, require an independently pinned
`release-spec-binding-v1` with `v2_manifest_sha256`,
`v2_preflight_sha256`, `frozen_spec_sha256` and `spec_sha256` for the
amended specification. The v2 build receipt continues to identify the
historical specification. Require owner and custodian approval before
freezing the successor phase manifests. Record the actual kernel release, build and
capabilities in each reservation and paired run. A functional result from
another 7.3 patch release cannot be substituted for an authorized lab
observation. Retain the existing metrics, thresholds, order and sample sizes.
