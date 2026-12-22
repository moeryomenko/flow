# Budgeted successor release readiness

Use the current computer for capture and offline inspection. Keep the release
evidence for both phases within 5,000,000,000 bytes. Allocate bounds before
collection, including planned reserves, trusted metadata and independently
verified observer data. An over-budget proposal cannot be admitted.

Keep the existing paired correctness, progress, completion, resource and p99
decisions. Use the existing p99 minimum of 10,000 cutoff completions per
applicable class and arm. Scheduled offers bound possible completions. A plan
that cannot reach a required population fails before store admission.
Missing or uncertain required observations keep the outcome inconclusive.
A matched hard failure still vetoes acceptance.

Independently pin a `release-evidence-policy-v1` document with the approved
`release-spec-binding-v2`. This binding adds `evidence_policy_sha256` to
the existing specification, preflight and frozen manifest pins. Pass the
exact policy bytes to `inspect` as `evidence_policy_raw`. The policy
contains `format` and ordered `phases`. Each phase contains `phase`,
`role_bytes`, `external_bytes` and the ordered `cells`. Each cell record
contains `family`, `case`, `load` and its per-arm `arm_capture_bytes`
limit. The phase limit counts every planned arm at that ceiling. The sum of
both phases must fit the campaign limit.

The role cap covers the role map and bounded role reads, including repeated
reads. The external cap covers the trusted input snapshots and independent
process and resource observations passed outside the role map. Each cell's
capture cap includes all arms and reserves in that phase. A phase with
missing approved limits, a mismatched cell order or resolver limits larger
than the policy is rejected before capture access. The scorer uses registry
`release-metric-registry-v2` for current v4 qualification and population
audits. Current reports carry p99 with its observed population.

The host still independently supplies authenticated ordered coverage for all
nine families, build and scope pins, distinct owner and custodian decisions,
store and journal inputs, custody, process observations and matrix pins.
Calibration and held-out each require pre-capture and post-capture inspection.
All returned readiness reports retain `authorizes_run=false`.

The frozen v2 files and version 1 specification bindings remain available
for historical verification using their original policy.
