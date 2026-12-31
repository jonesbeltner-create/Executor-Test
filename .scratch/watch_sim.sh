#!/usr/bin/env bash
set -u
TOKEN=$(printf "protocol=https\nhost=github.com\n\n" | git credential fill 2>/dev/null | sed -n 's/^password=//p')
AUTH=(-H "Authorization: Bearer $TOKEN")
RUN=52853786697
LAST=""
for i in $(seq 1 120); do
  J=$(curl -sS -m 20 "${AUTH[@]}" "https://api.github.com/repos/jonesbeltner-create/Executor-Test/actions/runs/$RUN")
  S=$(printf '%s' "$J" | python -c "import sys,json; d=json.load(sys.stdin); print(d.get('status','?'), d.get('conclusion') or '-')" 2>/dev/null)
  if [ "$S" != "$LAST" ]; then echo "$(date -u +%H:%M:%S) $S"; LAST="$S"; fi
  case "$S" in completed*) printf '%s' "$J" > .scratch/sim_run.json; exit 0;; esac
  sleep 25
done
echo timeout
exit 1
