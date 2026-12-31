#!/usr/bin/env bash
set -u
TOKEN=$(printf "protocol=https\nhost=github.com\n\n" | git credential fill 2>/dev/null | sed -n 's/^password=//p')
REPO=jonesbeltner-create/Executor-Test
OUT=.scratch/sim_result.json
mkdir -p .scratch/artifacts .scratch/logs
echo "{\"state\":\"watching\",\"started\":\"$(date -u +%H:%M:%S)\"}" > "$OUT"
for i in $(seq 1 360); do
  RUNS=$(curl -sS -m 25 -H "Authorization: Bearer $TOKEN" "https://api.github.com/repos/$REPO/actions/runs?per_page=15")
  PICK=$(printf '%s' "$RUNS" | python -c "
import sys,json
d=json.load(sys.stdin)
cands=[r for r in d.get('workflow_runs',[]) if r['name'].startswith('ios-simulator-test')]
done=[r for r in cands if r['status']=='completed']
running=[r for r in cands if r['status']=='in_progress']
if running: print('running', running[0]['id'], running[0]['name'], running[0]['head_sha'][:7])
elif done: print('completed', done[0]['id'], done[0]['name'], done[0]['conclusion'], done[0]['head_sha'][:7])
elif cands: print('queued', len(cands))
else: print('none')
" 2>/dev/null)
  echo "$(date -u +%H:%M:%S) $PICK" >> .scratch/sim_watch.log
  case "$PICK" in
    completed\ *)
      set -- $PICK
      RUN=$2; NAME=$3; CONC=$4
      JOBS=$(curl -sS -m 25 -H "Authorization: Bearer $TOKEN" "https://api.github.com/repos/$REPO/actions/runs/$RUN/jobs")
      printf '%s' "$JOBS" > ".scratch/logs/jobs_$RUN.json"
      printf '%s' "$JOBS" | python -c "
import sys,json
for j in json.load(sys.stdin).get('jobs',[]):
    print(j['id'], j['name'], j['status'], j['conclusion'])
" > ".scratch/logs/jobs_$RUN.txt"
      while read -r jid jname jstatus jconc; do
        curl -sS -m 60 -L -H "Authorization: Bearer $TOKEN" -H "Accept: application/vnd.github+json" "https://api.github.com/repos/$REPO/actions/jobs/$jid/logs" -o ".scratch/logs/job_${jid}.log" || true
      done < ".scratch/logs/jobs_$RUN.txt"
      ARTS=$(curl -sS -m 25 -H "Authorization: Bearer $TOKEN" "https://api.github.com/repos/$REPO/actions/runs/$RUN/artifacts")
      printf '%s' "$ARTS" > ".scratch/logs/artifacts_$RUN.json"
      for aid in $(printf '%s' "$ARTS" | python -c "
import sys,json
for a in json.load(sys.stdin).get('artifacts',[]): print(a['id'])
" 2>/dev/null | tr -d '\r'); do
        curl -sS -m 120 -L -H "Authorization: Bearer $TOKEN" "https://api.github.com/repos/$REPO/actions/artifacts/$aid/zip" -o ".scratch/artifacts/artifact_${aid}.zip" || true
      done
      printf '{"state":"completed","run":%s,"name":"%s","conclusion":"%s","at":"%s"}\n' "$RUN" "$NAME" "$CONC" "$(date -u +%H:%M:%S)" > "$OUT"
      exit 0;;
    running\ *)
      set -- $PICK
      printf '{"state":"running","run":%s,"name":"%s","at":"%s"}\n' "$2" "$3" "$(date -u +%H:%M:%S)" > "$OUT";;
    queued\ *)
      printf '{"state":"queued","count":%s,"at":"%s"}\n' "$2" "$(date -u +%H:%M:%S)" > "$OUT";;
  esac
  sleep 60
done
echo "{\"state\":\"timeout\",\"at\":\"$(date -u +%H:%M:%S)\"}" > "$OUT"
exit 1
