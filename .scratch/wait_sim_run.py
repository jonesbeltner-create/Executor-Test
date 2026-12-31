import json, os, subprocess, sys, time, urllib.request, zipfile

REPO = "jonesbeltner-create/Executor-Test"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LOGS = os.path.join(ROOT, ".scratch", "logs")
SHOTS = os.path.join(ROOT, ".scratch", "sim_shots")
os.makedirs(LOGS, exist_ok=True)
os.makedirs(SHOTS, exist_ok=True)

cred = subprocess.run(["git", "credential", "fill"], input=b"protocol=https\nhost=github.com\n\n",
                      stdout=subprocess.PIPE, stderr=subprocess.DEVNULL).stdout.decode()
TOKEN = next(l[len("password="):] for l in cred.splitlines() if l.startswith("password="))


def api(url, binary=False):
    req = urllib.request.Request(url, headers={"Authorization": "Bearer " + TOKEN,
                                               "Accept": "application/vnd.github+json",
                                               "User-Agent": "u1-wait"})
    with urllib.request.urlopen(req, timeout=60) as r:
        data = r.read()
    return data if binary else json.loads(data.decode())


deadline = time.time() + 540
run = None
while time.time() < deadline:
    runs = api(f"https://api.github.com/repos/{REPO}/actions/runs?per_page=10").get("workflow_runs", [])
    cands = [r for r in runs if r["name"] == "ios-simulator-test-any" and r["head_sha"].startswith("75b48d2")]
    if cands:
        run = cands[0]
        if run["status"] == "completed":
            break
    time.sleep(10)
if not run:
    print("run not found")
    sys.exit(1)
print("run", run["id"], run["status"], run["conclusion"])
jobs = api(f"https://api.github.com/repos/{REPO}/actions/runs/{run['id']}/jobs")
for j in jobs.get("jobs", []):
    print("job", j["id"], j["name"], j["status"], j["conclusion"])
    try:
        data = api(f"https://api.github.com/repos/{REPO}/actions/jobs/{j['id']}/logs", binary=True)
        path = os.path.join(LOGS, f"job_{j['id']}.log")
        with open(path, "wb") as f:
            f.write(data)
        print("  log", path, len(data))
    except Exception as exc:
        print("  log error", exc)
arts = api(f"https://api.github.com/repos/{REPO}/actions/runs/{run['id']}/artifacts")
for a in arts.get("artifacts", []):
    data = api(f"https://api.github.com/repos/{REPO}/actions/artifacts/{a['id']}/zip", binary=True)
    path = os.path.join(SHOTS, f"run_{run['id']}.zip")
    with open(path, "wb") as f:
        f.write(data)
    z = zipfile.ZipFile(path)
    for i in z.infolist():
        print("  artifact file", i.filename, i.file_size)
    z.extractall(SHOTS)
    print("  artifact", a["name"], "->", path, len(data))
print("done")
