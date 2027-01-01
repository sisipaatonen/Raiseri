#!/usr/bin/env bash
# Runs every group of the quick tests at the same time.
#
#   tests/run_parallel.sh <raiseri-test-host> [jobs]
set -uo pipefail
HOST="$1"
LOGS="$(mktemp -d)"
trap 'rm -rf "${LOGS}"' EXIT
GROUPS_=(capture placing hosts knobs filter moving editing projects window)
printf '%s\n' "${GROUPS_[@]}" | xargs -P "${2:-4}" -I{} sh -c '"$1" "$2" > "$3/$2.log" 2>&1 || touch "$3/$2.failed"' _ "${HOST}" {} "${LOGS}"
for group in "${GROUPS_[@]}"; do cat "${LOGS}/${group}.log"; done
if ls "${LOGS}"/*.failed >/dev/null 2>&1; then
  echo "FAILED: $(cd "${LOGS}" && ls -- *.failed | sed 's/\.failed//' | tr '\n' ' ')"
  exit 1
fi
