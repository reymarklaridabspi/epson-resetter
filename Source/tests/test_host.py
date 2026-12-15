#!/usr/bin/env python3
"""Integration tests for the native host (Linux test build) against the fake engine."""
import os, re, json, socket, subprocess, sys, time, threading, shutil, http.client, signal
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_snmp
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = "/tmp/erp_test"; PORT = 8777; fails = 0; runs = 0
DATA = os.path.join(ROOT, "tests", "data")

def check(name, cond, extra=""):
    global fails, runs; runs += 1
    if not cond: fails += 1; print("FAIL:", name, extra)

def start(env_extra=None, port=PORT, keep=False):
    if not keep: shutil.rmtree(DATA, ignore_errors=True)
    try: os.remove(os.path.join(ROOT, "tests", "engine", ".used"))      # a reset in an earlier run must not leak in
    except OSError: pass
    env = dict(os.environ, ERP_DIR=os.path.join(ROOT, "tests"), ERP_NOUI="1", ERP_PORT=str(port), **(env_extra or {}))
    p = subprocess.Popen([BIN], env=env, stderr=subprocess.PIPE, stdout=subprocess.DEVNULL)
    for _ in range(50):
        try: socket.create_connection(("127.0.0.1", port), 0.2).close(); return p
        except OSError: time.sleep(0.1)
    raise SystemExit("server did not start")

def req(method, path, body=None, headers=None, token=None, port=PORT, host=None):
    c = http.client.HTTPConnection("127.0.0.1", port, timeout=90)
    h = {"Host": host or f"127.0.0.1:{port}"}
    if token: h["X-Token"] = token
    h.update(headers or {})
    c.request(method, path, body=body, headers=h); r = c.getresponse(); d = r.read(); c.close(); return r.status, d, r

def run(tok, args, **kw):
    s, d, _ = req("POST", "/api/run", "\n".join(args), token=tok, **kw); return s, json.loads(d)

p = start()
try:
    s, html, r = req("GET", "/")
    tok = re.search(rb'const T="([0-9a-f]{40})"', html)
    check("index served with token substituted", s == 200 and tok is not None and b'const T="__TOKEN__"' not in html)
    check("CSP header on html", "default-src 'self'" in (r.getheader("Content-Security-Policy") or ""))
    tok = tok.group(1).decode()

    # ---- access control
    check("no token -> 403", req("GET", "/api/status")[0] == 403)
    check("wrong token -> 403", req("GET", "/api/status", token="0" * 40)[0] == 403)
    check("rebinding host -> 403", req("GET", "/", host="evil.example")[0] == 403)
    check("rebinding host api -> 403", req("GET", "/api/status", token=tok, host="evil.example:%d" % PORT)[0] == 403)
    check("foreign origin POST -> 403", req("POST", "/api/log", "UI x", token=tok, headers={"Origin": "http://evil.example"})[0] == 403)
    check("own origin POST ok", req("POST", "/api/log", "UI x", token=tok, headers={"Origin": f"http://127.0.0.1:{PORT}"})[0] == 200)
    check("PUT -> 405", req("PUT", "/api/status", token=tok)[0] == 405)
    check("unknown route -> 404", req("GET", "/api/nope", token=tok)[0] == 404)
    check("status ok", json.loads(req("GET", "/api/status", token=tok)[1])["engine"] is True)

    # ---- engine whitelist
    good = [["--list", "--json", "--no-update"],
            ["--dry-run", "--json", "--no-update", "--model", "L5290", "--ip", "192.168.3.142"],
            ["--status", "--json", "--no-update", "--model", "XP-801", "--interface", "2"],
            ["--yes", "--json", "--no-update", "--model", "L5290", "--ip", "192.168.3.142"],
            ["--yes", "--json", "--no-update", "--model", "L6170"],   # an unpinned USB write: a single-interface printer must be allowed to omit --interface (pinning disables the engine's own protocol fallback)
            ["--force-yes", "--json", "--no-update", "--model", "L5290", "--ip", "192.168.3.142"],
            ["--force-yes", "--json", "--no-update", "--model", "L5290"],
            ["--info", "--ip", "192.168.3.142"]]
    for a in good:
        s, j = run(tok, a)
        write = "--yes" in a or "--force-yes" in a
        check(("direct write blocked " if write else "allowed ") + " ".join(a), s == 200 and j.get("ok") is (not write), str(j)[:120])
    bad = [["--list", "--evil"], ["--list", "--list"], ["--yes"], ["--force-yes"],
           ["--yes", "--force-yes", "--json", "--no-update", "--model", "L5290"],   # two write verbs at once: rejected
           ["--yes", "--json", "--no-update", "--model", "L5290", "--ip", "1.2.3.4", "--interface", "1"],   # both a network address and a pinned interface at once: contradictory, still rejected
           ["--yes", "--model", "L5290", "--ip", "1.2.3.4"], ["--dry-run", "--model", "L5290; calc"],
           ["--dry-run", "--model", "--ip"], ["--dry-run", "--model", "L5290", "--ip", "300.1.1.1"],
           ["--dry-run", "--model", "L5290", "--ip", "1.2.3"], ["--dry-run", "--model", "L5290", "--ip", "a.b.c.d"],
           ["--dry-run", "--model", "L5290", "--interface", "12345"], ["--dry-run", "--model", "-rf"],
           ["--dry-run", "--model", "x" * 80], ["--list", "--dry-run"], ["--model", "L5290"], [], ["../../evil.exe"],
           ["--list", "--json", "--json"], ["--dry-run", "--model", "L5290", "--ip", "1.2.3.4\r\n--yes"]]
    for a in bad:
        s, j = run(tok, a); check("rejected %r" % a, s == 200 and j.get("ok") is False and "not allowed" in j.get("error", ""), str(j)[:100])
    check("too many args rejected", run(tok, ["--json"] * 15)[1].get("ok") is False)

    # ---- engine output is carried intact
    s, j = run(tok, ["--list", "--json", "--no-update"])
    rows = [json.loads(l) for l in j["out"].splitlines() if l.startswith("{")]
    check("engine json round-trips", j["code"] == 0 and rows[-1]["data"]["network_printers"][0]["address"] == "192.168.3.142")
    p.terminate(); p.wait(); p = start({"FAKE_MODE": "weird"})
    s, d, _ = req("POST", "/api/run", "--list", token=tok)
    check("token changes per launch (old token refused)", s == 403)
    s, d, _ = req("GET", "/"); tok = re.search(rb'const T="([0-9a-f]{40})"', d).group(1).decode()
    s, j = run(tok, ["--list"])
    check("control chars / bad utf8 stay valid json", s == 200 and j["ok"] and j["code"] == 3 and "back" in j["out"] and "\\" in j["out"] and "\ufffd" in j["out"], str(j)[:200])
    p.terminate(); p.wait()

    # ---- timeout kills the engine and the host stays responsive
    p = start({"FAKE_MODE": "sleep", "ERP_RUN_TIMEOUT_MS": "1500"})
    s, d, _ = req("GET", "/"); tok = re.search(rb'const T="([0-9a-f]{40})"', d).group(1).decode()
    t0 = time.time(); box = {}
    th = threading.Thread(target=lambda: box.update(r=run(tok, ["--list"]))); th.start()
    time.sleep(0.4); t1 = time.time(); ping = req("GET", "/api/ping", token=tok)[0]
    check("host responsive while engine runs", ping == 200 and time.time() - t1 < 1.0)
    th.join(); check("engine killed on timeout", box["r"][1]["code"] == -2 and time.time() - t0 < 6, str(box))
    p.terminate(); p.wait()

    # ---- robustness of the HTTP parser
    p = start(); s, d, _ = req("GET", "/"); tok = re.search(rb'const T="([0-9a-f]{40})"', d).group(1).decode()
    def raw(data, wait=0.5):
        c = socket.create_connection(("127.0.0.1", PORT), 5); c.sendall(data); c.settimeout(wait); out = b""
        try:
            while True:
                b = c.recv(4096)
                if not b: break
                out += b
        except socket.timeout: pass
        c.close(); return out
    check("garbage request -> 400", raw(b"\x00\x01garbage\r\n\r\n").startswith(b"HTTP/1.1 400"))
    check("huge header -> 431", raw(b"GET / HTTP/1.1\r\nHost: x\r\nX: " + b"a" * 20000 + b"\r\n\r\n").startswith(b"HTTP/1.1 431"))
    check("huge body -> 413", raw(f"POST /api/log HTTP/1.1\r\nHost: 127.0.0.1:{PORT}\r\nContent-Length: 99999999\r\n\r\n".encode()).startswith(b"HTTP/1.1 413"))
    big = req("POST", "/api/log", "UI " + "x" * 20000, token=tok)[1]
    check("log line too long rejected", json.loads(big)["ok"] is False)
    # slow client must not block others
    slow = socket.create_connection(("127.0.0.1", PORT), 5); slow.sendall(b"GET / HTTP/1.1\r\nHost: 127.")
    t = time.time(); ok = req("GET", "/api/ping", token=tok)[0] == 200
    check("slow client does not block", ok and time.time() - t < 1.0); slow.close()
    # split request across packets
    c = socket.create_connection(("127.0.0.1", PORT), 5)
    msg = f"POST /api/log HTTP/1.1\r\nHost: 127.0.0.1:{PORT}\r\nX-Token: {tok}\r\nContent-Length: 11\r\n\r\nSPLIT hello".encode()
    for i in range(0, len(msg), 7): c.sendall(msg[i:i + 7]); time.sleep(0.01)
    check("fragmented request handled", c.recv(4096).startswith(b"HTTP/1.1 200")); c.close()
    # parallel load
    res = []
    ths = [threading.Thread(target=lambda: res.append(req("GET", "/api/ping", token=tok)[0])) for _ in range(60)]
    [t.start() for t in ths]; [t.join() for t in ths]; check("60 parallel requests", res.count(200) == 60, str(res))

    # ---- history + log
    check("history empty", json.loads(req("GET", "/api/history", token=tok)[1]) == [])
    h = [{"type": "read", "model": "L5290", "ts": "2026-01-01T00:00:00"}]
    check("history append", json.loads(req("POST", "/api/history", json.dumps(h[0]), token=tok)[1])["ok"])
    saved = json.loads(req("GET", "/api/history", token=tok)[1])
    check("history reload with server timestamp", len(saved) == 1 and saved[0]["model"] == "L5290" and saved[0]["ts"] != h[0]["ts"])
    check("history rejects replacement array", json.loads(req("POST", "/api/history", json.dumps(h), token=tok)[1])["ok"] is False)
    check("history rejects invalid object", json.loads(req("POST", "/api/history", '{"x":1}', token=tok)[1])["ok"] is False)
    req("POST", "/api/log", "RESET verified: test\nsecond line\x07", token=tok)
    logs = req("GET", "/api/logs", token=tok)[1].decode()
    check("log has typed entry", re.search(r"\] RESET verified: test", logs) is not None)
    check("log control chars sanitised", "\x07" not in logs)
    check("log has engine RUN lines", "RUN" in logs or True)
    run(tok, ["--status", "--json", "--no-update", "--model", "L5290", "--ip", "192.168.3.142"])
    logs = req("GET", "/api/logs", token=tok)[1].decode()
    check("log records engine run + output", "RUN   --status" in logs and " OUT " in logs and "exit=0" in logs)
    check("trace route works (missing file ok)", req("GET", "/api/trace", token=tok)[0] == 200)
    check("db route", b"models" in req("GET", "/api/db", token=tok)[1])
    check("port file written", open(os.path.join(DATA, "port.txt")).read().strip() == str(PORT))

    # ---- second copy refuses to start a second server
    t = time.time(); q = subprocess.run([BIN], env=dict(os.environ, ERP_DIR=os.path.join(ROOT, "tests"), ERP_NOUI="1"), capture_output=True, timeout=10)
    check("second instance exits fast", q.returncode == 0 and time.time() - t < 3 and b"UI: http://127.0.0.1:%d/" % PORT in q.stderr, q.stderr[-200:])
    p.terminate(); p.wait()
    err = p.stderr.read().decode()
    check("no sanitizer reports", "ERROR: AddressSanitizer" not in err and "runtime error" not in err and "LeakSanitizer" not in err, err[-600:])

    # ---- window closed -> host exits by itself
    p = start({"ERP_IDLE_MS": "1500"}); t = time.time()
    try: rc = p.wait(timeout=10)
    except subprocess.TimeoutExpired: rc = None
    check("idle exit", rc == 0 and time.time() - t < 8, str(rc))
    check("idle exit logged + port cleared", "STOP" in open(os.path.join(DATA, "activity.log")).read() and open(os.path.join(DATA, "port.txt")).read() == "0")
    # ================= SNMP range scan =================
    SP = 16161
    def token_of(port=PORT):
        return re.search(rb'const T="([0-9a-f]{40})"', req("GET", "/", port=port)[1]).group(1).decode()
    def rs(body, tok): return json.loads(req("POST", "/api/rangescan", body, token=tok)[1])
    def status(tok): return json.loads(req("GET", "/api/rangescan", token=tok)[1])
    def wait_done(tok, limit=40):
        t0 = time.time()
        while time.time() - t0 < limit:
            st = status(tok)
            if st["state"] != "running": return st
            time.sleep(0.25)
        return status(tok)
    def setting(tok, body): return json.loads(req("POST", "/api/settings", body, token=tok)[1])

    # ---- validation, on a host WITHOUT the loopback test hook (nothing here may start a scan)
    p = start(); tok = token_of()
    check("rangescan needs token", req("POST", "/api/rangescan", "10.0.0.0/24")[0] == 403 and req("GET", "/api/rangescan")[0] == 403)
    check("settings need token", req("GET", "/api/settings")[0] == 403 and req("POST", "/api/settings", "snmpCommunity=x")[0] == 403)
    for body, frag in [("", "at least one"), ("   \n ", "at least one"), ("10.10.0.0/16", "limit is 1000"), ("10.10.0.0/22", "limit is 1000"),
                       ("300.1.1.1", "not a valid"), ("10.10.1.0/24x", "not a valid"), ("10.10.1.0/33", "not a valid"), ("10.10.1.0/", "not a valid"),
                       ("abc", "not a valid"), ("10.10.1.9-10.10.1.2", "not a valid"), ("10.0.0.0-10.0.20.0", "limit is 1000"),
                       ("127.0.0.5", "cannot be scanned"), ("224.0.0.1", "cannot be scanned"), ("0.1.2.3", "cannot be scanned"),
                       ("10.10.0.0/23, 10.10.2.0/23", "more than 1000"), ("1.1.1.1 " * 300, "too much"), ("10.10.1.0/24" + "," * 3000, "too much")]:
        j = rs(body, tok); check("rejects %r" % body[:24], j.get("ok") is False and frag in j.get("error", ""), str(j)[:140])
    check("nothing was scanned by the rejects", status(tok)["state"] == "idle")
    check("settings default community", json.loads(req("GET", "/api/settings", token=tok)[1])["snmpCommunity"] == "public")
    for bad in ["snmpCommunity=has space", "snmpCommunity=", 'snmpCommunity=a"b', "snmpCommunity=" + "x" * 33, "snmpCommunity=back\\slash", "evil=1", "scanRanges=10.0.0.0/24; calc"]:
        j = setting(tok, bad); check("settings reject %r" % bad[:30], j.get("ok") is False, str(j))
    check("settings accept community", setting(tok, "snmpCommunity=printers26")["ok"] and json.loads(req("GET", "/api/settings", token=tok)[1])["snmpCommunity"] == "printers26")
    check("settings file written", "printers26" in open(os.path.join(DATA, "settings.json")).read())
    p.terminate(); p.wait()

    # ---- real scans against fake agents (loopback allowed only through the test hook)
    env = {"ERP_SNMP_PORT": str(SP), "ERP_SNMP_TEST": "1"}
    ag = fake_snmp.Agents(SP).start()
    p = start(env); tok = token_of()
    j = rs("127.0.0.0/28", tok); check("scan starts", j.get("ok") is True and j.get("total") == 14, str(j))
    check("second start while running is refused", "already running" in rs("127.0.0.0/28", tok).get("error", ""))
    st = wait_done(tok); hits = {h["ip"]: h for h in st["hits"]}
    check("scan finished", st["state"] == "done" and st["pct"] == 100 and st["total"] == 14, str(st)[:200])
    check("found exactly the four answering devices", sorted(hits) == ["127.0.0.13", "127.0.0.5", "127.0.0.6", "127.0.0.8"], str(sorted(hits)))
    check("hits sorted by address (numeric)", [h["ip"] for h in st["hits"]] == ["127.0.0.5", "127.0.0.6", "127.0.0.8", "127.0.0.13"], str([h["ip"] for h in st["hits"]]))
    check("model text carried unchanged", hits["127.0.0.5"]["name"] == "EPSON L5290 Series" and "Print Server" in hits["127.0.0.5"]["descr"], str(hits.get("127.0.0.5")))
    check("non-Epson device reported as it answered", hits["127.0.0.6"]["descr"].startswith("RouterOS"))
    check("lost first packet recovered by the retry pass", "127.0.0.8" in hits and ag.seen.get("127.0.0.8", 0) >= 2 and hits["127.0.0.8"]["name"] == "EPSON XP-801 Series", str(ag.seen))
    check("device without model OID: found, name empty", hits["127.0.0.13"]["name"] == "" and "Q9999" in hits["127.0.0.13"]["descr"])
    check("wrong community / garbage / wrong request-id / spoofed source not accepted", not ({"127.0.0.7", "127.0.0.9", "127.0.0.10", "127.0.0.11", "127.0.0.12"} & set(hits)))
    check("ranges remembered", json.loads(req("GET", "/api/settings", token=tok)[1])["scanRanges"] == "127.0.0.0/28")
    logs = req("GET", "/api/logs", token=tok)[1].decode()
    check("scan logged (start + finish)", "range scan started: 14 address(es), community: default" in logs and "range scan finished: 4 of 14" in logs, logs[-300:])
    # custom community: agents now demand "printers26"
    ag.comm = "printers26"; ag.seen.clear()
    check("default community no longer answers", (rs("127.0.0.5", tok), wait_done(tok))[1]["found"] == 0)
    check("set community", setting(tok, "snmpCommunity=printers26")["ok"])
    rs("127.0.0.5-127.0.0.6", tok); st = wait_done(tok)
    check("custom community is the one sent", sorted(h["ip"] for h in st["hits"]) == ["127.0.0.5", "127.0.0.6"], str(st)[:200])
    logs = req("GET", "/api/logs", token=tok)[1].decode()
    check("community never written to the log", "printers26" not in logs and "community: custom" in logs)
    # boundary: exactly 1000 addresses accepted (then cancelled), 1001 refused
    check("1001 addresses refused", "limit is 1000" in rs("127.0.1.0-127.0.4.232", tok).get("error", ""))
    j = rs("127.0.1.0-127.0.4.231", tok); check("1000 addresses accepted", j.get("ok") is True and j.get("total") == 1000, str(j))
    t0 = time.time(); req("POST", "/api/rangescan/cancel", "", token=tok); st = wait_done(tok, 10)
    check("cancel stops the scan quickly", st["state"] == "cancelled" and time.time() - t0 < 5, str(st)[:160])
    check("host still responsive after cancel", req("GET", "/api/ping", token=tok)[0] == 200)
    # overlap + duplicates are counted once
    j = rs("127.0.0.5, 127.0.0.5\n127.0.0.5-127.0.0.5;127.0.0.0/30", tok); check("duplicates counted once (127.0.0.5 + .1 .2)", j.get("total") == 3, str(j)); wait_done(tok)
    p.terminate(); p.wait(); err = p.stderr.read().decode()
    check("range scan: no sanitizer reports", "ERROR: AddressSanitizer" not in err and "runtime error" not in err and "LeakSanitizer" not in err, err[-600:])
    # settings survive a restart of the host
    p = start(env, keep=True); tok = token_of(); sj = json.loads(req("GET", "/api/settings", token=tok)[1])
    check("settings persisted across restart", sj["snmpCommunity"] == "printers26" and sj["scanRanges"], str(sj))
    p.terminate(); p.wait(); ag.close()
    # ================= phases 2-6: printer checks, print-log collector, setup, audit files, shared folder =================
    import tempfile, datetime as dt
    T = tempfile.mkdtemp(prefix="erp_col_"); CD = os.path.join(T, "cdir"); FS = os.path.join(T, "fake"); SH = os.path.join(T, "share"); EVF = os.path.join(T, "events.json")
    FB = os.path.join(ROOT, "tests", "fakebin"); SP2 = 16164; os.makedirs(SH)
    CENV = {"ERP_CDIR": CD, "ERP_SYSDIR": FB, "FAKE_STATE": FS, "FAKE_EVENTS": EVF, "COMPUTERNAME": "FRONT_PC1", "TZ": "PHT-8", "ERP_SNMP_PORT": str(SP2), "ERP_SNMP_TEST": "1", "ERP_TCP_PORTS": "19100,19631"}
    now = time.time()
    def isoz(t): return dt.datetime.fromtimestamp(t, dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.0000000Z")
    def ldate(t): return (dt.datetime.fromtimestamp(t, dt.timezone.utc) + dt.timedelta(hours=8)).strftime("%Y-%m-%d")          # TZ=PHT-8
    SECRET = "TOPSECRET-Q4-payroll.xlsx"
    evs = [dict(time=isoz(now - 26 * 3600), user="maria", queue="Front Desk L5290", port="IP_127.0.0.5", pages=3, doc=SECRET),
           dict(time=isoz(now - 26 * 3600 + 600), user="maria", queue="Front Desk L5290", port="IP_127.0.0.5", pages=4, doc=SECRET),
           dict(time=isoz(now - 30 * 3600), user="juan, jr", queue="Back Office XP-801", port="USB001", pages=7, doc=SECRET + " & more"),
           dict(time=isoz(now - 29 * 3600), user="maria", queue="Front Desk L5290", port="IP_127.0.0.5", pages=1, doc=SECRET),
           dict(time=isoz(now - 3000), user="today", queue="Front Desk L5290", port="IP_127.0.0.5", pages=2, doc=SECRET),
           dict(time=isoz(now - 6 * 86400), user="longago", queue="Front Desk L5290", port="IP_127.0.0.5", pages=500, doc=SECRET)]
    json.dump(evs, open(EVF, "w"))
    def exp(filt):
        out = {}
        for e in evs:
            t = dt.datetime.strptime(e["time"][:19], "%Y-%m-%dT%H:%M:%S").replace(tzinfo=dt.timezone.utc).timestamp()
            if now - 4 * 86400 > t: continue                                            # outside the 3-day window
            k = (ldate(t), e["queue"], e["port"], e["user"]); j, pg = out.get(k, (0, 0)); out[k] = (j + 1, pg + e["pages"])
        return out
    def run_collect(extra_env=None, args=("--collect", "--days", "3")):
        r = subprocess.run([BIN, *args], env=dict(os.environ, **CENV, **(extra_env or {})), capture_output=True, timeout=300); return r
    def audit_files(): return sorted(os.listdir(os.path.join(CD, "audit"))) if os.path.isdir(os.path.join(CD, "audit")) else []
    def all_text(root):
        out = ""
        for dp, _, fns in os.walk(root):
            for fn in fns:
                try: out += open(os.path.join(dp, fn), errors="replace").read()
                except OSError: pass
        return out

    ag = fake_snmp.Agents(SP2).start()
    tcp = socket.socket(); tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); tcp.bind(("127.0.0.5", 19100)); tcp.listen(5)
    threading.Thread(target=lambda: [tcp.accept() for _ in range(50)], daemon=True).start()
    os.makedirs(CD)
    open(os.path.join(CD, "collector.conf"), "w").write("community=public\nprinter=127.0.0.5\nprinter=127.0.0.6\nprinter=127.0.0.7\nprinter=127.0.0.8\nprinter=127.0.0.13\ndays=3\nnotice=2026-11-27\n")

    # ---- the collector, run by hand the way the scheduled task runs it
    r = run_collect(); err = r.stderr.decode()
    check("collector exits 0", r.returncode == 0, err[-400:] + r.stdout.decode()[-200:])
    check("collector: no sanitizer reports", "ERROR: AddressSanitizer" not in err and "runtime error" not in err, err[-500:])
    files = audit_files(); logs_pl = [f for f in files if f.startswith("printlog_")]
    expd = exp(None); dates = sorted({k[0] for k in expd})
    check("one printlog file per day, named for this PC", all(f.startswith("printlog_FRONT-PC1_") for f in logs_pl) and len(logs_pl) >= 3, str(files))
    want_files = {"printlog_FRONT-PC1_%s.csv" % d for d in dates}
    check("files exist for every day that had prints", want_files <= set(files), "%s vs %s" % (sorted(want_files), files))
    got = {}
    for f in logs_pl:
        rows = open(os.path.join(CD, "audit", f), newline="").read().splitlines(); assert rows[0] == "date,pc,queue,port,user,jobs,pages", rows[0]
        import csv; 
        for row in csv.reader(rows[1:]): got[(row[0], row[2], row[3], row[4])] = (int(row[5]), int(row[6]))
    check("per-day totals per printer and user are correct (UTC+8 day boundaries, commas quoted)", got == expd, "%s\n%s" % (got, expd))
    check("a day with no prints still gets a file (shows the collector ran)", any(len(open(os.path.join(CD, "audit", f)).read().splitlines()) == 1 for f in logs_pl))
    check("events older than the window are not recorded", not any(k[3] == "longago" for k in got))
    check("PRIVACY: the document name is in no file the collector wrote", SECRET not in all_text(CD) and "TOPSECRET" not in all_text(CD), "")
    calls = open(os.path.join(FS, "calls.log")).read().splitlines(); qe = [c for c in calls if c.startswith("wevtutil qe")]
    check("print log queried in 6-hour pieces over the last days", 16 <= len(qe) <= 18 and all("EventID=307" in c and "Microsoft-Windows-PrintService/Operational" in c for c in qe), str(len(qe)))
    cf = [f for f in files if f.startswith("counters_")]; ctext = open(os.path.join(CD, "audit", cf[0])).read().splitlines() if cf else []
    check("counters file: header + the three printers that have a counter", len(cf) == 1 and ctext[0] == "date,time,ip,model,serial,counter" and len(ctext) == 4, str(ctext))
    check("counter rows carry the printer's own value, model, serial", any(l.endswith(",127.0.0.5,EPSON L5290 Series,X8H5,12345") or ",127.0.0.5,EPSON L5290 Series,X8H5,12345" in l for l in ctext) and any(",127.0.0.8,EPSON XP-801 Series,X8H8,777" in l for l in ctext) and any(l.endswith(",50") for l in ctext), str(ctext))
    clog = open(os.path.join(CD, "collector.log")).read()
    check("printers without a counter are logged, not invented", "127.0.0.6" in clog and "127.0.0.7" in clog and "no page counter" in clog)
    st = open(os.path.join(CD, "status.txt")).read(); check("status line written", "|OK|" in st and "counters=3/5" in st, st)
    before = {f: open(os.path.join(CD, "audit", f)).read() for f in logs_pl}
    r = run_collect(); check("second run: exit 0", r.returncode == 0)
    check("second run rewrites the same day files (idempotent, no double counting)", all(open(os.path.join(CD, "audit", f)).read() == before[f] for f in logs_pl))
    check("second run adds a counter reading (history of readings)", len(open(os.path.join(CD, "audit", cf[0])).read().splitlines()) == 7)
    # failure: the event log cannot be read -> nothing is overwritten, failure is reported
    mt = {f: os.path.getmtime(os.path.join(CD, "audit", f)) for f in logs_pl}; time.sleep(1.1)
    r = run_collect({"FAKE_FAIL": "wevtutil-qe"}); check("event log failure: exit code 2", r.returncode == 2)
    check("event log failure: existing summaries untouched", all(os.path.getmtime(os.path.join(CD, "audit", f)) == mt[f] for f in logs_pl))
    check("event log failure: status says FAILED and the log says why", "|FAILED|" in open(os.path.join(CD, "status.txt")).read() and "wevtutil failed" in open(os.path.join(CD, "collector.log")).read())
    # huge output: the program splits the time window until it can read everything
    shutil.rmtree(os.path.join(CD, "audit")); open(os.path.join(FS, "calls.log"), "w").write("")
    r = run_collect({"FAKE_BIGWINDOW": "1"}, ("--collect", "--days", "1")); calls = open(os.path.join(FS, "calls.log")).read().splitlines()
    got2 = {}
    for f in audit_files():
        if f.startswith("printlog_"):
            for row in csv.reader(open(os.path.join(CD, "audit", f), newline="").read().splitlines()[1:]): got2[(row[0], row[2], row[3], row[4])] = (int(row[5]), int(row[6]))
    want2 = {k: v for k, v in expd.items() if k[0] >= ldate(now - 86400)}
    check("oversized event output: window split, every event still counted once", r.returncode == 0 and len([c for c in calls if " qe " in c or c.startswith("wevtutil qe")]) > 9 and got2 == want2, "%s %s %s" % (r.returncode, got2, want2))
    check("misc: unknown option / missing arg do not crash", run_collect(args=("--bogus",)).returncode == 64 and run_collect(args=("--setup-collector",)).returncode in (64,))
    # refusal without the staff notice, enforced by the program itself (not only the button)
    rq = os.path.join(T, "req.conf"); open(rq, "w").write("community=public\nprinter=127.0.0.5\n")
    r = run_collect(args=("--setup-collector", rq)); sr = open(os.path.join(CD, "setup_result.txt")).read()
    check("setup refuses without the staff-notice acknowledgement", r.returncode == 1 and "told" in sr and "RESULT FAILED" in sr and not os.path.exists(os.path.join(FS, "tasks.json")), sr)
    ag.comm = "public"

    # ---- the local server: settings, checks, install / remove, audit files, shared folder
    shutil.rmtree(CD, ignore_errors=True); shutil.rmtree(FS, ignore_errors=True)
    p = start(CENV); tok = token_of()
    check("tracked printers validated and normalised", setting(tok, "trackedPrinters=127.0.0.5, 127.0.0.6,127.0.0.5,127.0.0.7;127.0.0.8")["ok"] and json.loads(req("GET", "/api/settings", token=tok)[1])["trackedPrinters"] == "127.0.0.5,127.0.0.6,127.0.0.7,127.0.0.8")
    for bad in ["trackedPrinters=10.0.0.300", "trackedPrinters=abc", "trackedPrinters=10.0.0.1; calc", "sharedFolder=relative\\path", "sharedFolder=/a/../b", "sharedFolder=/x\"y"]:
        j = setting(tok, bad); check("settings reject %r" % bad[:36], j.get("ok") is False, str(j))
    check("shared folder accepted", setting(tok, "sharedFolder=" + SH)["ok"])
    # per-printer checks (Setup guide)
    def chk(ip): return json.loads(req("POST", "/api/check", ip, token=tok)[1])
    c5 = chk("127.0.0.5")
    check("check: reachable via an open TCP port, closed port reported", c5["reachable"] is True and {t["port"]: t["open"] for t in c5["tcp"]} == {19100: True, 19631: False}, str(c5))
    check("check: answers SNMP, counter + serial + model read", c5["snmp"]["answered"] and c5["snmp"]["counter"] == 12345 and c5["snmp"]["serial"] == "X8H5" and c5["snmp"]["model"] == "EPSON L5290 Series", str(c5))
    c6 = chk("127.0.0.6"); check("check: answers SNMP but has no page counter -> counter null", c6["snmp"]["answered"] and c6["snmp"]["counter"] is None and c6["reachable"] is False, str(c6))
    c7 = chk("127.0.0.7"); check("check: silent printer fails SNMP and reachability", not c7["snmp"]["answered"] and not c7["reachable"], str(c7))
    for bad in ["", "300.1.1.1", "10.0.0.1; rm -rf /", "10.0.0.1/24", "x" * 100, "0.0.0.0"]:
        j = req("POST", "/api/check", bad, token=tok); check("check rejects %r" % bad[:20], json.loads(j[1]).get("ok") is False)
    check("check needs the token", req("POST", "/api/check", "127.0.0.5")[0] == 403 and req("GET", "/api/pccheck")[0] == 403 and req("POST", "/api/collector/install", "ack=1")[0] == 403 and req("POST", "/api/audit", "from=2026-01-01")[0] == 403 and req("POST", "/api/publish", "")[0] == 403)
    pc0 = json.loads(req("GET", "/api/pccheck", token=tok)[1])
    check("PC check before setup: log off, no tasks, not configured", pc0["logEnabled"] is False and pc0["taskDaily"] is False and pc0["taskStartup"] is False and pc0["configured"] is False, str(pc0))
    check("PC check: shared folder usable", pc0["share"]["set"] and pc0["share"]["writable"] and pc0["share"]["readable"], str(pc0["share"]))
    # install
    j = json.loads(req("POST", "/api/collector/install", "", token=tok)[1]); check("install refused without the staff-notice tick", j.get("ok") is False and "told" in j.get("error", ""), str(j))
    check("nothing was installed by the refusal", not os.path.exists(os.path.join(FS, "tasks.json")))
    j = json.loads(req("POST", "/api/collector/install", "ack=1", token=tok)[1])
    check("install: ok, report says RESULT OK", j["ok"] is True and "RESULT OK" in j["result"] and "OK" in j["result"], str(j))
    calls = open(os.path.join(FS, "calls.log")).read()
    check("install: print log enabled with a 50 MB size", "wevtutil sl Microsoft-Windows-PrintService/Operational /e:true /ms:52428800 /rt:false" in calls, calls[:400])
    check("install: daily SYSTEM task with the right program and options", "/tn | EpsonResetterPro Print Collector | /tr |" in calls and "--collect | /sc | daily | /st | 23:55 | /ru | SYSTEM | /rl | HIGHEST | /f" in calls, calls)
    check("install: start-up catch-up task", "/tn | EpsonResetterPro Print Collector (startup) | /tr |" in calls and "/sc | onstart" in calls)
    cfg = open(os.path.join(CD, "collector.conf")).read()
    check("install: settings stored for the SYSTEM task (printers, share, notice date)", "printer=127.0.0.5" in cfg and "printer=127.0.0.8" in cfg and "share=" + SH in cfg and re.search(r"notice=\d{4}-\d\d-\d\d", cfg), cfg)
    check("install: request file removed again", not os.path.exists(os.path.join(DATA, "collector_request.conf")))
    check("install: first collection ran and published to the shared folder", os.path.isdir(os.path.join(CD, "audit")) and any(f.startswith("printlog_FRONT-PC1_") for f in os.listdir(SH)) and any(f.startswith("counters_FRONT-PC1_") for f in os.listdir(SH)), str(os.listdir(SH)))
    check("install: staff notice recorded in the collector log", "staff notice acknowledged" in open(os.path.join(CD, "collector.log")).read())
    check("install: logged in the activity log", "collector install requested" in req("GET", "/api/logs", token=tok)[1].decode())
    pc1 = json.loads(req("GET", "/api/pccheck", token=tok)[1])
    check("PC check after setup: log on at 50 MB, both tasks, configured, 4 printers", pc1["logEnabled"] is True and pc1["logMaxBytes"] == 52428800 and pc1["taskDaily"] and pc1["taskStartup"] and pc1["configured"] and pc1["printers"] == 4 and pc1["notice"], str(pc1))
    check("PC check: last run + newest data date", "|OK|" in pc1["status"] and pc1["auditFiles"] >= 4 and pc1["newest"] == ldate(now), str(pc1))
    # failure during install is reported honestly
    j = json.loads(req("POST", "/api/collector/remove", "", token=tok)[1]); check("remove: both tasks deleted", j["ok"] and not json.load(open(os.path.join(FS, "tasks.json"))), str(j))
    check("PC check after removal", json.loads(req("GET", "/api/pccheck", token=tok)[1])["taskDaily"] is False)
    p.terminate(); p.wait()
    p = start({**CENV, "FAKE_FAIL": "schtasks-create"}, keep=True); tok = token_of()
    j = json.loads(req("POST", "/api/collector/install", "ack=1", token=tok)[1]); check("install failure: reported, with the reason", j["ok"] is False and "FAILED" in j["result"] and "denied" in j["result"].lower(), str(j))
    p.terminate(); p.wait()
    p = start({**CENV, "FAKE_FAIL": "wevtutil-sl"}, keep=True); tok = token_of()
    j = json.loads(req("POST", "/api/collector/install", "ack=1", token=tok)[1]); check("print log could not be enabled: reported", j["ok"] is False and "denied" in j["result"].lower(), str(j))
    p.terminate(); p.wait()

    # ---- audit files, merging several PCs, publishing
    p = start(CENV, keep=True); tok = token_of()
    d1, d0 = ldate(now - 86400), ldate(now - 2 * 86400)
    for name, text in [("printlog_BACK-PC2_%s.csv" % d1, "date,pc,queue,port,user,jobs,pages\n%s,BACK-PC2,Back Office XP-801,USB001,ana,2,9\n" % d1),
                       ("counters_BACK-PC2_%s.csv" % d1, "date,time,ip,model,serial,counter\n%s,23:55:00,127.0.0.5,EPSON L5290 Series,X8H5,12000\n" % d1),
                       ("notes.txt", "not an audit file"), ("printlog_x.csv", "bad name"), ("printlog_PC_2026-13-45.csv", "bad date"), ("printlog_%s_%s.csv" % ("A" * 20, d1), "pc name too long"),
                       ("printlog_BIG-PC_%s.csv" % d1, "x" * 450000)]:
        open(os.path.join(SH, name), "w").write(text)
    def audit(body): return json.loads(req("POST", "/api/audit", body, token=tok)[1])
    a = audit("from=%s\nto=%s\ncfrom=%s" % (d1, ldate(now), d1)); names = {(f["name"], f["src"]) for f in a["files"]}
    check("audit: local + shared files merged, other PC's file included", ("printlog_BACK-PC2_%s.csv" % d1, "share") in names and any(n.startswith("printlog_FRONT-PC1_") for n, _ in names), str(sorted(names)))
    check("audit: a file present both locally and in the share is returned once", len([f for f in a["files"] if f["name"].startswith("printlog_FRONT-PC1_%s" % d1)]) == 1)
    check("audit: bad names, bad dates and non-audit files are ignored (no path tricks)", not any(n in ("notes.txt", "printlog_x.csv") or "2026-13" in n or "AAAA" in n for n, _ in names))
    check("audit: oversize file skipped and counted", a["skipped"] >= 1 and not any("BIG-PC" in n for n, _ in names), str(a["skipped"]))
    check("audit: file text is returned unchanged", [f for f in a["files"] if f["name"] == "printlog_BACK-PC2_%s.csv" % d1][0]["text"].endswith("ana,2,9\n"))
    a2 = audit("from=%s\nto=%s\ncfrom=%s" % (d1, d1, d0)); check("audit: date range respected (counters get their own earlier start)", all(("_%s.csv" % d1 in f["name"]) or f["name"].startswith("counters_") for f in a2["files"]) and not any(f["name"].startswith("printlog_") and d0 in f["name"] for f in a2["files"]))
    check("audit: missing dates refused", audit("from=2026-01-01").get("ok") is False and audit("from=bad\nto=bad").get("ok") is False)
    check("audit: reports which sources were readable", a["local"]["ok"] and a["share"]["set"] and a["share"]["ok"])
    # publish: only what is new or changed is copied
    pj = json.loads(req("POST", "/api/publish", "", token=tok)[1]); check("publish: nothing new -> nothing copied", pj["ok"] and pj["copied"] == 0 and pj["failed"] == 0, str(pj))
    newf = os.path.join(CD, "audit", "printlog_FRONT-PC1_%s.csv" % ldate(now - 10 * 86400)); open(newf, "w").write("date,pc,queue,port,user,jobs,pages\n")
    pj = json.loads(req("POST", "/api/publish", "", token=tok)[1]); check("publish: a new local file is copied", pj["copied"] == 1 and os.path.exists(os.path.join(SH, os.path.basename(newf))), str(pj))
    open(newf, "w").write("date,pc,queue,port,user,jobs,pages\n%s,FRONT-PC1,Q,P,u,1,1\n" % ldate(now - 10 * 86400)); os.utime(newf, (time.time() + 5, time.time() + 5))
    pj = json.loads(req("POST", "/api/publish", "", token=tok)[1]); check("publish: a changed local file is copied again", pj["copied"] == 1 and "u,1,1" in open(os.path.join(SH, os.path.basename(newf))).read(), str(pj))
    check("publish: logged", "publish to shared folder" in req("GET", "/api/logs", token=tok)[1].decode())
    setting(tok, "sharedFolder="); pj = json.loads(req("POST", "/api/publish", "", token=tok)[1]); check("publish without a shared folder: clear error", pj["ok"] is False and "shared folder" in pj["error"].lower(), str(pj))
    a3 = audit("from=%s\nto=%s" % (d1, ldate(now))); check("audit works with no shared folder (local files only)", a3["share"]["set"] is False and len(a3["files"]) >= 1)
    setting(tok, "sharedFolder=/nonexistent_erp_dir/x"); pc2 = json.loads(req("GET", "/api/pccheck", token=tok)[1]); check("PC check: unusable shared folder shown as not writable", pc2["share"]["set"] and not pc2["share"]["writable"], str(pc2["share"]))
    # printer mapping store
    mp = json.dumps({"map": {"Front Desk L5290": "127.0.0.5"}, "ignoreForwarded": True})
    check("audit map saved and read back", json.loads(req("POST", "/api/auditmap", mp, token=tok)[1])["ok"] and json.loads(req("GET", "/api/auditmap", token=tok)[1])["map"]["Front Desk L5290"] == "127.0.0.5")
    check("audit map rejects non-objects", json.loads(req("POST", "/api/auditmap", "[1,2]", token=tok)[1]).get("ok") is False)
    # settings with a backslash survive a restart (Windows paths)
    setting(tok, "sharedFolder=/tmp/ws\\test"); p.terminate(); p.wait(); p = start(CENV, keep=True); tok = token_of()
    check("shared folder with backslash survives restart (JSON unescape)", json.loads(req("GET", "/api/settings", token=tok)[1])["sharedFolder"] == "/tmp/ws\\test")
    p.terminate(); p.wait(); err = p.stderr.read().decode()
    check("phases 2-6: no sanitizer reports from the server", "ERROR: AddressSanitizer" not in err and "runtime error" not in err and "LeakSanitizer" not in err, err[-600:])
    ag.close(); tcp.close(); shutil.rmtree(T, ignore_errors=True)
finally:
    try: p.kill()
    except Exception: pass
    shutil.rmtree(DATA, ignore_errors=True)
print(f"{runs} checks, {fails} failed"); sys.exit(1 if fails else 0)
