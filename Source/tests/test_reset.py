#!/usr/bin/env python3
"""Reset safety/record integration tests. Fake printers only; no real hardware writes."""
import contextlib
import http.client
import json
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import tempfile
import threading
import time
import uuid

ROOT = Path(__file__).resolve().parents[1]
checks = 0


def check(label, condition):
    global checks
    checks += 1
    assert condition, label


@contextlib.contextmanager
def server(mode="", **extra):
    with tempfile.TemporaryDirectory(prefix="erp-reset-") as folder:
        root = Path(folder)
        (root / "engine").mkdir()
        shutil.copy2(ROOT / "tests/engine/ewr", root / "engine/ewr")
        (root / "engine/ewr").chmod(0o755)
        calls = root / "calls.txt"
        marker = root / "preflight"
        sock = socket.socket(); sock.bind(("127.0.0.1", 0)); port = sock.getsockname()[1]; sock.close()
        env = dict(os.environ, ERP_DIR=folder, ERP_NOUI="1", ERP_PORT=str(port),
                   FAKE_MODE=mode, FAKE_FULL="1", FAKE_CALLS=str(calls))
        env.update(extra)
        proc = subprocess.Popen(["/tmp/erp_test"], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            for _ in range(100):
                try:
                    with socket.create_connection(("127.0.0.1", port), .1): break
                except OSError:
                    if proc.poll() is not None: raise AssertionError(proc.stderr.read().decode())
                    time.sleep(.05)
            def req(path, body=None):
                conn = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
                conn.request("GET" if body is None else "POST", path, body, {"X-Token": token})
                response = conn.getresponse(); data = response.read(); conn.close()
                return json.loads(data)
            conn = http.client.HTTPConnection("127.0.0.1", port)
            conn.request("GET", "/"); html = conn.getresponse().read(); conn.close()
            token = re.search(rb'const T="([0-9a-f]{40})"', html).group(1).decode()
            yield root, req, calls, proc
        finally:
            proc.terminate()
            try: proc.wait(timeout=5)
            except subprocess.TimeoutExpired: proc.kill(); proc.wait()
            diagnostic = proc.stderr.read().decode()
            check("no sanitizer failure", "ERROR: AddressSanitizer" not in diagnostic and "runtime error:" not in diagnostic)


def request(**updates):
    target = dict(requestId=uuid.uuid4().hex, model="L5290", serial="X8H5041101", transport="net", address="192.168.3.142", force=False, forceYes=False)
    target.update(updates)
    return target


def reset(req, target): return req("/api/reset", json.dumps(target))


with server() as (root, req, calls, _):
    target = request()
    result = reset(req, target)
    check("normal reset verified", result["ok"] and len(result["changes"]) == 2)
    records = req("/api/history")
    check("server owns the reset record", len(records) == 1 and records[0]["status"] == "verified" and records[0]["id"] == target["requestId"])
    check("preflight and exact engine result preserved", records[0]["preflight"]["model"] == "L5290" and records[0]["engineResult"]["data"]["verification"]["ran"])
    check("backup directory retained", records[0]["backupDirectory"].endswith("engine/backups"))
    check("duplicate request refused", not reset(req, target)["ok"] and calls.read_text().splitlines().count("reset") == 1)
    check("browser cannot fabricate reset history", not req("/api/history", json.dumps(dict(type="reset", ok=True)))["ok"])
    check("browser cannot replace history", not req("/api/history", "[]")["ok"])
    check("raw write bypass blocked", not req("/api/run", "--yes\n--json\n--no-update\n--model\nL5290\n--ip\n192.168.3.142")["ok"])
    threads = [threading.Thread(target=lambda n=n: req("/api/history", json.dumps(dict(type="read", model=f"READ-{n}")))) for n in range(15)]
    [t.start() for t in threads]; [t.join() for t in threads]
    records = req("/api/history")
    check("parallel readers cannot overwrite records", len(records) == 16 and len({r["model"] for r in records}) == 16)

for mode, phrase in [("serialswap", "not the one"), ("noserial", "not the one"), ("badplan", "usable waste-pad")]:
    with server(mode) as (_, req, calls, _):
        result = reset(req, request())
        check(mode + " blocks before write", not result["ok"] and phrase in result["error"] and "reset" not in calls.read_text().splitlines())
        check(mode + " failure recorded", req("/api/history")[0]["status"] == "failed")

with server() as (_, req, calls, _):
    # The single-interface model must keep the engine's automatic negotiation.
    result = reset(req, request(model="L6170", serial="X4EY041706", transport="usb", address="", force=True))
    check("single-interface automatic USB reset works", result["ok"] and len(result["changes"]) == 5)

with server("percentonly") as (_, req, calls, _):
    check("decimal pad percentage establishes full limit", reset(req, request())["ok"])

with server(FAKE_FULL="") as (_, req, calls, _):
    result = reset(req, request())
    check("below-limit reset requires explicit override", not result["ok"] and "not reached" in result["error"] and "reset" not in calls.read_text().splitlines())

with server() as (_, req, calls, _):
    for invalid in ('{}', '[]', '{"model":"L5290",}', '{"force":true,"force":false}', '{"requestId":"x","force":"true"}'):
        check("malformed or incomplete reset refused", not req("/api/reset", invalid)["ok"])
    for invalid in ('{"type":"read","model":{}}', '{"type":"read","model":"L5290","pads":{}}', '{"type":"read","model":"L5290","pads":[["pad",{},1]]}'):
        check("malformed reading refused", not req("/api/history", invalid)["ok"])
    check("invalid requests never invoke the engine", not calls.exists())

with server("same-model") as (_, req, calls, _):
    result = reset(req, request(model="L3150", serial="USB-ONE", transport="usb", address="", force=True))
    check("unbound same-model USB reset blocked", not result["ok"] and "ambiguous" in result["error"] and "reset" not in calls.read_text().splitlines())
    result = reset(req, request(model="L3150", serial="USB-TWO", transport="usb", address="", interface="2", force=True))
    check("identified same-model USB target works", result["ok"])

for mode in ("badverify", "missingbefore", "wrongmodel", "overrides", "truncated", "writefail"):
    with server(mode) as (_, req, calls, _):
        result = reset(req, request())
        check(mode + " never reports verified", not result["ok"])
        records = req("/api/history")
        check(mode + " failed/unknown outcome recorded", records[0]["status"] == "unverified" and records[0]["error"])
        check(mode + " never automatically retries", calls.read_text().splitlines().count("reset") == 1)

with server("writesleep", ERP_RUN_TIMEOUT_MS="100") as (_, req, calls, _):
    result = reset(req, request())
    check("write timeout is unconfirmed, never success", not result["ok"] and req("/api/history")[0]["status"] == "unverified")

with server("needsforce") as (_, req, calls, _):
    target = request(serial="X8H5035764", force=True)
    check("force cannot bypass prior refusal", not reset(req, dict(target, requestId=uuid.uuid4().hex, forceYes=True))["ok"])
    refused = reset(req, target)
    check("normal engine refusal enables distinct escalation", not refused["ok"] and refused["needsForceYes"])
    wrong = request(serial="OTHER", forceYes=True, escalationOf=target["requestId"])
    check("escalation bound to serial", not reset(req, wrong)["ok"])
    forced = request(serial="X8H5035764", force=True, forceYes=True, escalationOf=target["requestId"])
    check("explicit matching escalation succeeds", reset(req, forced)["ok"])
    check("escalation cannot be reused", not reset(req, dict(forced, requestId=uuid.uuid4().hex))["ok"])
    check("only one forced write", calls.read_text().splitlines().count("force-reset") == 1)

with server() as (root, req, calls, _):
    (root / "data/attempts").rmdir()
    (root / "data/attempts").write_text("blocked")
    result = reset(req, request())
    check("unwritable journal blocks all printer operations", not result["ok"] and "Nothing was written" in result["error"] and not calls.exists())

with server() as (root, req, calls, _):
    original = b'[broken history'
    (root / "data/history.json").write_bytes(original)
    check("corrupt history gives visible error", not req("/api/history")["ok"])
    check("corrupt history not overwritten", not req("/api/history", '{"type":"read","model":"L5290"}')["ok"] and (root / "data/history.json").read_bytes() == original)

with tempfile.TemporaryDirectory(prefix="erp-lock-") as temp:
    marker = Path(temp) / "entered"
    with server(FAKE_PREFLIGHT_ENTERED=str(marker)) as (_, req, calls, _):
        target = request(); results = []
        reset_thread = threading.Thread(target=lambda: results.append(reset(req, target)))
        reset_thread.start()
        for _ in range(100):
            if marker.exists(): break
            time.sleep(.02)
        check("preflight started", marker.exists())
        read_thread = threading.Thread(target=lambda: req("/api/run", "--status\n--json\n--no-update\n--model\nL5290"))
        duplicate_thread = threading.Thread(target=lambda: results.append(reset(req, target)))
        read_thread.start(); duplicate_thread.start()
        reset_thread.join(); read_thread.join(); duplicate_thread.join()
        check("read cannot interleave between preflight and write", calls.read_text().splitlines() == ["dry-run", "reset", "status"])
        check("simultaneous duplicate executes once", len(results) == 2 and sum(r["ok"] for r in results) == 1)

print(f"{checks} reset checks passed")
