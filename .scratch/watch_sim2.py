import json, os, subprocess, sys, time, urllib.request, zipfile, io

REPO = "jonesbeltner-create/Executor-Test"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, ".scratch", "sim_result.json")
LOG = os.path.join(ROOT, ".scratch", "sim_watch.log")
ART = os.path.join(ROOT, ".scratch", "artifacts")
LOGS = os.path.join(ROOT, ".scratch", "logs")
os.makedirs(ART, exist_ok=True)
os.makedirs(LOGS, exist_ok=True)

cred = subprocess.run(["git", "credential", "fill"], input=b"protocol=https\nhost=github.com\n\n",
                      stdout=subprocess.PIPE, stderr=subprocess.DEVNULL).stdout.decode()
TOKEN = ""
for line in cred.splitlines():
    if line.startswith("password="):
        TOKEN = line[len("password="):]


def api(url, binary=False, accept="application/vnd.github+json"):
    req = urllib.request.Request(url, headers={
        "Authorization": "Bearer " + TOKEN,
        "Accept": accept,
        "User-Agent": "unitedone-watcher",
        "X-GitHub-Api-Version": "2022-11-28",
    })
    with urllib.request.urlopen(req, timeout=60) as resp:
        data = resp.read()
    return data if binary else json.loads(data.decode("utf-8"))


def log(line):
    with open(LOG, "a", encoding="utf-8") as f:
        f.write(time.strftime("%H:%M:%S", time.gmtime()) + " " + line + "\n")


def write_state(state, **kw):
    kw["state"] = state
    kw["at"] = time.strftime("%H:%M:%S", time.gmtime())
    with open(OUT, "w", encoding="utf-8") as f:
        json.dump(kw, f)


write_state("watching")
for i in range(360):
    try:
        runs = api(f"https://api.github.com/repos/{REPO}/actions/runs?per_page=20").get("workflow_runs", [])
    except Exception as exc:
        log(f"api error {exc}")
        time.sleep(60)
        continue
    cands = [r for r in runs if r["name"].startswith("ios-simulator-test")]
    running = [r for r in cands if r["status"] == "in_progress"]
    done = [r for r in cands if r["status"] == "completed"]
    if running:
        r = running[0]
        log(f"running {r['id']} {r['name']} {r['head_sha'][:7]}")
        write_state("running", run=r["id"], name=r["name"], sha=r["head_sha"][:7])
    elif done:
        r = done[0]
        rid = r["id"]
        log(f"completed {rid} {r['name']} {r['conclusion']}")
        jobs = api(f"https://api.github.com/repos/{REPO}/actions/runs/{rid}/jobs")
        with open(os.path.join(LOGS, f"jobs_{rid}.json"), "w", encoding="utf-8") as f:
            json.dump(jobs, f, indent=1)
        for j in jobs.get("jobs", []):
            log(f"job {j['id']} {j['name']} {j['status']} {j['conclusion']}")
            try:
                data = api(f"https://api.github.com/repos/{REPO}/actions/jobs/{j['id']}/logs", binary=True)
                with open(os.path.join(LOGS, f"job_{j['id']}.log"), "wb") as f:
                    f.write(data)
            except Exception as exc:
                log(f"log error {j['id']} {exc}")
        try:
            arts = api(f"https://api.github.com/repos/{REPO}/actions/runs/{rid}/artifacts")
            with open(os.path.join(LOGS, f"artifacts_{rid}.json"), "w", encoding="utf-8") as f:
                json.dump(arts, f, indent=1)
            for a in arts.get("artifacts", []):
                data = api(f"https://api.github.com/repos/{REPO}/actions/artifacts/{a['id']}/zip", binary=True)
                path = os.path.join(ART, f"{a['name']}.zip")
                with open(path, "wb") as f:
                    f.write(data)
                log(f"artifact {a['name']} -> {path} ({len(data)} bytes)")
        except Exception as exc:
            log(f"artifact error {exc}")
        write_state("completed", run=rid, name=r["name"], conclusion=r["conclusion"], sha=r["head_sha"][:7])
        sys.exit(0)
    else:
        log(f"queued {len(cands)}")
        write_state("queued", count=len(cands))
    time.sleep(60)
write_state("timeout")
sys.exit(1)
