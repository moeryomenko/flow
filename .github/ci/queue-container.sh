#!/usr/bin/env bash
# The toolchain is installed at image build time. Test jobs have no network.
set -euo pipefail
umask 022
work=$(mktemp -d)
export HOME="$work/home"
mkdir -p "$HOME" /exports/reports
cp /opt/queue-packages.txt /exports/reports/packages.txt
export_results() {
  local result=$?
  trap - EXIT
  if [[ -d $work/job/reports ]]; then
    cp -R "$work/job/reports/." /exports/reports/
  fi
  if [[ $result == 0 && $2 == release ]]; then
    cp -R "$work/job/benchmark" /exports/
  fi
  exit "$result"
}
trap 'export_results "$@"' EXIT
bash .github/ci/queue.sh "$1" "$2" "$work/job"
