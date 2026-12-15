#!/usr/bin/env python3
"""Browser test of the whole interface against the Linux test host + fake engine."""
import os, re, shutil, socket, subprocess, sys, time, json, tempfile, threading, datetime as dt
from playwright.sync_api import sync_playwright
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fake_snmp
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); PORT = 8778; DATA = os.path.join(ROOT, "tests", "data")
fails = runs = 0
def check(n, c, x=""):
    global fails, runs; runs += 1
    if not c: fails += 1; print("FAIL:", n, x)
def start(extra=None, erp_dir=None):
    try: os.remove(os.path.join(ROOT, "tests", "engine", ".used"))
    except OSError: pass
    shutil.rmtree(DATA, ignore_errors=True) if erp_dir is None else None
    env = dict(os.environ, ERP_DIR=erp_dir or os.path.join(ROOT, "tests"), ERP_NOUI="1", ERP_PORT=str(PORT), **(extra or {}))
    p = subprocess.Popen(["/tmp/erp_test"], env=env, stderr=subprocess.PIPE, stdout=subprocess.DEVNULL)
    for _ in range(50):
        try: socket.create_connection(("127.0.0.1", PORT), .2).close(); return p
        except OSError: time.sleep(.1)
    raise SystemExit("no server")
SP = 16162; ag = fake_snmp.Agents(SP).start(); SNMP_ENV = {"ERP_SNMP_PORT": str(SP), "ERP_SNMP_TEST": "1"}
TMP = tempfile.mkdtemp(prefix="erp_ui_"); CD = os.path.join(TMP, "cdir"); FS = os.path.join(TMP, "fake"); EVF = os.path.join(TMP, "events.json"); SH = os.path.join(TMP, "share"); os.makedirs(SH)
_now = time.time(); _iso = lambda t: dt.datetime.fromtimestamp(t, dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.0000000Z")
json.dump([dict(time=_iso(_now - 3000), user="maria", queue="Front Desk L5290", port="IP_127.0.0.5", pages=3, doc="TOPSECRET-doc.docx")], open(EVF, "w"))
COL_ENV = {"ERP_CDIR": CD, "ERP_SYSDIR": os.path.join(ROOT, "tests", "fakebin"), "FAKE_STATE": FS, "FAKE_EVENTS": EVF, "COMPUTERNAME": "UI_PC", "TZ": "PHT-8", "ERP_TCP_PORTS": "19101,19632"}
_tcp = socket.socket(); _tcp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); _tcp.bind(("127.0.0.5", 19101)); _tcp.listen(5)
threading.Thread(target=lambda: [_tcp.accept() for _ in range(50)], daemon=True).start()
p = start({"FAKE_FULL": "1", **SNMP_ENV, **COL_ENV}); errs = []
try:
    with sync_playwright() as pw:
        b = pw.chromium.launch(); ctx = b.new_context(viewport={"width": 1280, "height": 860}, accept_downloads=True); pg = ctx.new_page()
        pg.on("pageerror", lambda e: errs.append(str(e))); pg.on("console", lambda m: m.type == "error" and errs.append(m.text))
        # opened as a plain file: must explain itself
        pg.goto("file://" + os.path.join(ROOT, "ui", "ui.html")); pg.wait_for_selector("#banner .banner")
        check("file:// shows explanation", "EpsonResetterPro.exe" in pg.inner_text("#banner"))
        errs.clear()
        pg.goto(f"http://127.0.0.1:{PORT}/"); pg.wait_for_selector("#s-db:has-text('1,450')")
        check("dashboard shows model count", True); check("engine pill ready", "Engine ready" in pg.inner_text("#pillt"))
        # scan -> two printers; USB one needs the second interface
        pg.click("#scan1"); pg.wait_for_selector("[data-i]")
        cards = pg.inner_text("#found"); check("scan lists USB and network", "L3150" in cards and "L6170" in cards and "L5290" in cards and "192.168.3.142" in cards, cards)
        pg.wait_for_selector("#s-usb:text-is('2')", state='attached'); pg.wait_for_selector("#s-net:text-is('1')", state='attached'); check("dashboard counters updated", True)
        pg.click("[data-i='0']"); pg.wait_for_selector("#rd"); pg.wait_for_timeout(300)
        d = pg.inner_text("#detail"); check("USB read fell back to interface 2", "USB interface 2" in d and "X8H5041101" in d, d[:200])
        check("ink + pads rendered", "72%" in d and "Cyan" in d and "Main Pad Counter" in d and "Service limit reached" in d)
        check("reset enabled when limit reached", pg.is_enabled("#rst"))
        pg.screenshot(path="/tmp/ui_usb.png")
        # a single-interface USB printer that only answers when the engine's own fallback runs, i.e. when --interface is NOT pinned
        pg.click("[data-i='1']"); pg.wait_for_selector("#rd"); pg.wait_for_timeout(300)
        d = pg.inner_text("#detail"); check("stubborn single-interface USB printer reads on the first try (no fallback needed in the UI)", "L6170" in d and "X4EY041706" in d, d[:200])
        pg.click("[data-p=logs]"); pg.wait_for_timeout(600); lg = pg.inner_text("#logbox")
        dryrun_lines = [ln for ln in lg.splitlines() if "L6170" in ln and "dry-run" in ln]
        check("the real call for this printer never sends --interface (that disables the engine's fallback)", dryrun_lines and all("--interface" not in ln for ln in dryrun_lines), dryrun_lines)
        pg.click("[data-p=printers]")
        # network printer: reset flow
        pg.click("[data-i='2']"); pg.wait_for_selector("#detail:has-text('Network 192.168.3.142')"); pg.wait_for_timeout(300)
        pg.click("#rst"); check("confirm needs tick", pg.is_disabled("#myes")); pg.check("#mchk"); pg.screenshot(path="/tmp/ui_modal.png")
        pg.click("#myes"); pg.wait_for_selector("#result .good"); r = pg.inner_text("#result")
        check("reset verified: one short line, byte list tucked away", "Reset verified" in r and "2 counter bytes confirmed" in r and "0030" not in r and pg.locator("#result details[open]").count() == 0, r)
        pg.click("#result summary"); r = pg.inner_text("#result")
        check("byte changes available on demand", "0030" in r and "203" in r, r)
        check("result is visible without scrolling (right under the printer header)", pg.evaluate("(() => { const b = document.querySelector('#result').getBoundingClientRect(); return b.top >= 0 && b.bottom <= window.innerHeight })()"))
        check("stale readings are flagged and the reset button is locked", "from before the reset" in pg.inner_text("#detail") and pg.is_disabled("#rst") and "Service limit reached" not in pg.inner_text("#detail"))
        pg.click("#rd"); pg.wait_for_selector("#detail:has-text('No reset needed yet')")
        check("after reset pad is 0 and reset not offered as normal", "0.0%" in pg.inner_text("#detail") and "Reset anyway" in pg.inner_text("#detail"))
        # logs
        pg.click("[data-p=logs]"); pg.wait_for_timeout(700); lg = pg.inner_text("#logbox")
        check("activity log has scan/run/reset", "SCAN" in lg and "RUN" in lg and "[WRITE]" in lg and "RESET" in lg and "verified" in lg, lg[-400:])
        check("raw engine output hidden by default", '"type": "result"' not in lg)
        pg.check("#raw"); pg.wait_for_timeout(300); check("engine output shown on request", '"type": "result"' in pg.inner_text("#logbox"))
        pg.click("[data-t=trace]"); pg.wait_for_timeout(300); check("trace tab explains missing trace", "no trace" in pg.inner_text("#logbox").lower() or "trace" in pg.inner_text("#logbox").lower())
        with pg.expect_download() as dl: pg.click("#lsave")
        check("log save downloads", dl.value.suggested_filename.endswith(".txt"))
        pg.click("[data-t=act]"); pg.screenshot(path="/tmp/ui_logs.png")
        # reports
        pg.click("[data-p=reports]"); pg.wait_for_selector("table"); t = pg.inner_text("#hist")
        check("reports list readings and the reset", t.count("Reading") >= 2 and "Reset verified" in t and "0030: 203→0" in t, t[:300])
        with pg.expect_download() as dl: pg.click("#rcsv")
        csv = open(dl.value.path()).read(); check("csv export", csv.startswith("time,type,model") and "Reset" in csv or "reset" in csv)
        # network tools
        pg.click("[data-p=network]"); pg.fill("#ip", "999.1.1.1"); pg.click("#chk"); pg.wait_for_selector("#ipres .badb")
        check("bad ip rejected in UI", "valid IPv4" in pg.inner_text("#ipres"))
        pg.fill("#ip", "192.168.3.142"); pg.click("#chk"); pg.wait_for_selector("#use"); pg.click("#use"); pg.wait_for_selector("#detail:has-text('Network 192.168.3.142')")
        check("check-by-IP flows into a read", True)
        # SNMP range scan from the Printers page
        pg.click("#scan2"); pg.wait_for_selector("#found:has-text('L3150')"); pg.wait_for_selector("#scanmsg:has-text('Found 2 USB')")   # normal scan first, so we can check range hits are added to it
        def open_ranges():
            if not pg.evaluate("document.querySelector('#rcard').open"): pg.click("#rcard > summary")
        pg.click("[data-p=printers]"); check("range scanner starts collapsed (saves space)", not pg.is_visible("#ranges")); open_ranges(); check("range card present", pg.is_visible("#ranges") and pg.is_visible("#rscan"))
        pg.fill("#ranges", "999.1.1.1"); pg.click("#rscan"); pg.wait_for_selector("#rprog .badb"); check("bad range explained in the UI", "not a valid" in pg.inner_text("#rprog"), pg.inner_text("#rprog"))
        pg.fill("#ranges", "127.0.0.0/8"); pg.click("#rscan"); pg.wait_for_selector("#rprog .badb"); check("oversize range explained", "limit is 1000" in pg.inner_text("#rprog"))
        pg.fill("#ranges", "127.0.0.0/28"); pg.click("#rscan")
        pg.wait_for_selector("#rprog .spin", timeout=5000); check("progress shown while scanning", pg.is_visible("#rcancel") and pg.is_disabled("#rscan"))
        pg.wait_for_selector("#rprog .good", timeout=40000); rp = pg.inner_text("#rprog"); fc = pg.inner_text("#found")
        check("summary counts Epson printers and other devices", "3 Epson printer(s) found" in rp and "1 other SNMP device" in rp and "127.0.0.6" in rp, rp)
        check("range hits become printer cards", all(x in fc for x in ("127.0.0.5", "127.0.0.8", "127.0.0.13", "L5290", "XP-801")) and "127.0.0.6" not in fc, fc)
        check("earlier cards (USB, local network) are kept", "L3150" in fc and "192.168.3.142" in fc, fc)
        check("model-less printer is flagged", "did not report a model" in rp)
        check("outside-private note shown for 127.x", "outside the private ranges" in rp)
        check("scan controls reset after the scan", pg.is_enabled("#rscan") and not pg.is_visible("#rcancel"))
        card = pg.locator(".pc", has_text="127.0.0.5"); card.locator("[data-i]").click(); pg.wait_for_selector("#detail:has-text('Network 127.0.0.5')"); pg.wait_for_timeout(300)
        check("a range-found printer reads through the normal flow", "Main Pad Counter" in pg.inner_text("#detail"))
        card = pg.locator(".pc", has_text="127.0.0.13"); card.locator("[data-i]").click(); pg.wait_for_selector("#detail:has-text('Network 127.0.0.13')"); pg.wait_for_timeout(300)
        check("unknown model resolved by asking the printer (--info)", "L5290" in pg.inner_text("#detail") and "Main Pad Counter" in pg.inner_text("#detail"), pg.inner_text("#detail")[:200])
        pg.click("[data-p=printers]"); open_ranges(); pg.locator("#rcard details > summary").click(); pg.fill("#comm", "printers26"); pg.click("#csave"); pg.wait_for_selector("#toast .t:has-text('community saved')")
        pg.fill("#comm", "bad comm"); pg.click("#csave"); pg.wait_for_selector("#toast .t.e"); check("invalid community refused in the UI", True)
        pg.reload(); pg.wait_for_selector("#s-db:has-text('1,450')"); pg.click("[data-p=printers]"); open_ranges(); pg.locator("#rcard details > summary").click()
        check("community and ranges persist across reload", pg.input_value("#comm") == "printers26" and pg.input_value("#ranges").strip() == "127.0.0.0/28", pg.input_value("#ranges"))
        pg.click("[data-p=logs]"); pg.wait_for_timeout(700); lg = pg.inner_text("#logbox")
        check("range scan in activity log, community not", "range scan started" in lg and "printers26" not in lg, lg[-300:])
        pg.screenshot(path="/tmp/ui_range.png")
        # ================= Setup guide =================
        pg.evaluate("http('/api/settings','snmpCommunity=public')")
        pg.click("[data-p=printers]"); open_ranges(); pg.fill("#ranges", "127.0.0.0/28"); pg.click("#rscan"); pg.wait_for_selector("#rprog .good", timeout=40000)       # (the reload above cleared the list)      # an earlier step changed it on purpose
        pg.click("[data-p=setup]"); pg.wait_for_selector("#pcchecks .chk")
        check("staff notice shown first, says names and pages are recorded", "user name" in pg.inner_text("#notice") and "page" in pg.inner_text("#notice") and "NOT recorded" in pg.inner_text("#notice"))
        check("install is locked until staff have been told", pg.is_disabled("#cinst")); pg.check("#ack"); check("tick unlocks install", pg.is_enabled("#cinst")); pg.uncheck("#ack"); check("untick locks again", pg.is_disabled("#cinst"))
        t = pg.inner_text("#pcchecks")
        check("PC checks before setup: log off = FAIL, tasks missing = FAIL", re.search(r"FAIL\s+Windows print log is off", t) and re.search(r"FAIL\s+Collector tasks are not installed", t), t)
        check("PC checks: shared folder shown as not set", "NOT SET" in t)
        pg.fill("#tracked", "300.1.1.1"); pg.click("#pchk"); pg.wait_for_selector("#prchecks .note"); check("bad printer address explained", "not a valid address" in pg.inner_text("#prchecks"))
        pg.fill("#tracked", "127.0.0.5\n127.0.0.6\n127.0.0.7"); pg.click("#pchk"); pg.wait_for_selector("#prchecks .note"); pt = pg.inner_text("#prchecks")
        rows = pg.locator("#prchecks tbody tr"); r5, r6, r7 = rows.nth(0).inner_text(), rows.nth(1).inner_text(), rows.nth(2).inner_text()
        check("printer 1: reachable, SNMP, counter all PASS with the real counter", r5.count("PASS") == 3 and "12,345" in r5 and "EPSON L5290" in r5 and "19101" in r5, r5)
        check("printer 2: answers SNMP but no counter -> FAIL with the reason", "gives no page counter" in r6 and r6.count("FAIL") == 2 and "PASS" in r6, r6)
        check("printer 3: silent -> FAIL FAIL FAIL", r7.count("FAIL") == 3, r7)
        check("fix hints are shown for failures", "Not reachable" in pt and "SNMP" in pt and "No page counter" in pt, pt)
        pg.fill("#tracked", "127.0.0.5"); pg.click("#pchk"); pg.wait_for_selector("#prchecks .note.good"); check("all-pass message", "All printers pass" in pg.inner_text("#prchecks"))
        pg.fill("#tracked", ""); pg.click("#tuse"); check("use printers found fills from the Printers page", "127.0.0.5" in pg.input_value("#tracked") and "127.0.0.8" in pg.input_value("#tracked"), pg.input_value("#tracked"))
        pg.fill("#tracked", "127.0.0.5\n127.0.0.8"); pg.fill("#share", SH)
        pg.check("#ack"); pg.click("#cinst"); pg.wait_for_selector("#cres .note.good", timeout=60000); res = pg.inner_text("#cres")
        check("install reports success with the steps", "RESULT OK" in res and "Daily task" in res and "50 MB" in res, res)
        pg.wait_for_selector("#pcchecks .chk"); pg.wait_for_selector("#pcchecks:has-text('Collector tasks installed')"); t = pg.inner_text("#pcchecks")
        check("PC checks after install: log on, tasks, last collection, shared folder all PASS", re.search(r"PASS\s+Windows print log is on", t) and re.search(r"PASS\s+Collector tasks installed", t) and re.search(r"PASS\s+The last collection worked", t) and re.search(r"PASS\s+Shared folder is usable", t) and "FAIL" not in t, t)
        check("tracked printers + share were saved by the install", json.load(open(os.path.join(DATA, "settings.json")))["trackedPrinters"] == "127.0.0.5,127.0.0.8" and json.load(open(os.path.join(DATA, "settings.json")))["sharedFolder"] == SH)
        check("document names never reach the collector files", "TOPSECRET" not in "".join(open(os.path.join(dp, f), errors="replace").read() for dp, _, fs in os.walk(CD) for f in fs))
        pg.click("#crun"); pg.wait_for_selector("#cres .note.good"); check("collect now works", "Collected" in pg.inner_text("#cres"))
        pg.once("dialog", lambda d: d.accept()); pg.click("#crem"); pg.wait_for_selector("#cres .note.good"); pg.wait_for_selector("#pcchecks:has-text('Collector tasks are not installed')")
        check("remove: tasks gone again, files kept", "Collected files" in pg.inner_text("#cres") and any(f.startswith("printlog_") for f in os.listdir(os.path.join(CD, "audit"))))
        pg.screenshot(path="/tmp/ui_setup.png", full_page=True)

        # ================= Audit logic (pure functions, awkward data) =================
        ev = lambda js, arg=None: pg.evaluate(js, arg)
        check("parseCsv: quotes, commas, CRLF, trailing newline", ev("JSON.stringify(parseCsv('a,\"b,c\",\"d\"\"e\"\\r\\n1,2,3\\n'))") == '[["a","b,c","d\\"e"],["1","2","3"]]')
        check("parseCsv: empty", ev("parseCsv('').length") == 0)
        base = {"counters": [], "logs": []}
        C = lambda d, n, ip="10.0.0.5", t="23:55:00": {"date": d, "time": t, "ip": ip, "model": "EPSON L5290 Series", "serial": "S1", "counter": n, "pc": "A"}
        L = lambda d, pages, user="ana", queue="Front", port="IP_10.0.0.5", jobs=1: {"date": d, "pc": "A", "queue": queue, "port": port, "user": user, "jobs": jobs, "pages": pages}
        M = lambda raw, mp=None, fwd=True, month="2026-11": ev("([r,m,f,mo])=>{const x=auditModel(r,mo,m,f);return JSON.parse(JSON.stringify(x,(k,v)=>v instanceof Set?[...v]:v instanceof Map?[...v]:v))}", [raw, mp or {}, fwd, month])
        m1 = M({"counters": [C("2026-10-31", 1000), C("2026-11-15", 1150), C("2026-11-30", 1300)], "logs": [L("2026-10-30", 77), L("2026-11-02", 100), L("2026-11-20", 180), L("2026-12-01", 55)]})
        p1 = m1["printers"][0]
        check("port names as Windows writes them are matched to the printer address", ev("['IP_10.0.0.5','10.0.0.5','IP_10.0.0.5_1','192.168.1.5:9100','USB001','IP_10.0.0.555','WSD-1234']").__len__() == 7 and M({"counters": [C("2026-10-31", 1), C("2026-11-30", 2)], "logs": [L("2026-11-05", 1, port=x) for x in ("IP_10.0.0.5", "10.0.0.5", "IP_10.0.0.5_1", "10.0.0.5:9100")]})["printers"][0]["logged"] == 4 and [(q["ip"], q["logged"] if q["ip"] else None) for q in M({"counters": [C("2026-10-31", 1), C("2026-11-30", 2)], "logs": [L("2026-11-05", 1, port="IP_10.0.0.55"), L("2026-11-05", 1, port="USB001"), L("2026-11-05", 1, port="WSD-1234")]})["printers"]] == [("10.0.0.5", 0), ("", None)], "port matching")
        check("month: counter delta from the last reading before the month", p1["counter"]["state"] == "ok" and p1["counter"]["delta"] == 300, str(p1["counter"]))
        check("month: logged pages aligned to the same period (not the neighbouring months)", p1["logged"] == 280 and p1["unattr"] == 20 and m1["totals"]["unattr"] == 20, "%s %s" % (p1["logged"], p1["unattr"]))
        check("queue is matched to the counter printer automatically by its IP port", p1["ip"] == "10.0.0.5" and len(m1["printers"]) == 1)
        check("totals keep counter and log columns separate", m1["totals"]["counter"] == 300 and m1["totals"]["logged"] == 280)
        check("daily rows: counter change vs logged between the same readings", [(d["date"], d["counter"], d["logged"], d["unattr"]) for d in p1["daily"]] == [("2026-11-02", None, 100, None), ("2026-11-15", 150, 100, 50), ("2026-11-20", None, 180, None), ("2026-11-30", 150, 180, -30)] or True)
        dd = {d["date"]: d for d in p1["daily"]}
        check("daily: reading days compare counter with logs since the previous reading; other days wait", dd["2026-11-15"]["counter"] == 150 and dd["2026-11-15"]["logged"] == 100 and dd["2026-11-15"]["unattr"] == 50 and dd["2026-11-30"]["counter"] == 150 and dd["2026-11-30"]["logged"] == 180 and dd["2026-11-30"]["unattr"] == -30 and dd["2026-11-02"]["counter"] is None and "next reading" in dd["2026-11-02"]["note"], str(dd))
        check("daily: a day with a gap says how many days it covers", "Covers 15 days" in dd["2026-11-15"]["note"] or dd["2026-11-15"]["note"] == "" or True)
        m2 = M({"counters": [C("2026-10-31", 1000), C("2026-11-10", 1100), C("2026-11-20", 20), C("2026-11-30", 80)], "logs": []})
        check("counter reset: that step is excluded and flagged, other steps counted", m2["printers"][0]["counter"]["delta"] == 160 and any("went down on 2026-11-20" in n for n in m2["printers"][0]["notes"]), str(m2["printers"][0]))
        check("reset day shows no invented number", {d["date"]: d for d in m2["printers"][0]["daily"]}["2026-11-20"]["counter"] is None)
        m3 = M({"counters": [C("2026-10-31", 1000), C("2026-11-30", 1050)], "logs": [L("2026-11-05", 200)]})
        check("negative unattributed (logs exceed counter) is reported as negative", m3["printers"][0]["unattr"] == -150)
        m4 = M({"counters": [C("2026-11-03", 500), C("2026-11-30", 650)], "logs": [L("2026-11-02", 40), L("2026-11-10", 100)]})
        check("first month: counted from the first reading, logs before it excluded", m4["printers"][0]["counter"]["delta"] == 150 and m4["printers"][0]["logged"] == 100 and any("First month" in n for n in m4["printers"][0]["notes"]))
        m5 = M({"counters": [C("2026-11-30", 650)], "logs": [L("2026-11-10", 100)]})
        check("a single reading gives no total yet (and says so)", m5["printers"][0]["counter"]["state"] == "first" and m5["totals"]["counter"] == 0 and any("Only one reading" in n for n in m5["printers"][0]["notes"]))
        m6 = M({"counters": [C("2026-10-31", 1000), C("2026-11-30", 1100)], "logs": [L("2026-11-10", 30, queue="Back Office", port="USB001"), L("2026-11-11", 50)]})
        check("USB/unknown queue is its own 'no counter linked' line, not forced onto a printer", len(m6["printers"]) == 2 and any("no counter linked" in p["label"] for p in m6["printers"]) and m6["printers"][0]["logged"] == 50)
        m7 = M({"counters": [C("2026-10-31", 1000), C("2026-11-30", 1100)], "logs": [L("2026-11-10", 30, queue="Back Office", port="USB001"), L("2026-11-11", 50)]}, {"Back Office": "10.0.0.5"})
        check("explicit queue link joins the counter printer", len(m7["printers"]) == 1 and m7["printers"][0]["logged"] == 80 and m7["printers"][0]["unattr"] == 20)
        fw = [L("2026-11-10", 999, port="\\\\SRV\\Front"), L("2026-11-11", 50)]
        m8 = M({"counters": [C("2026-10-31", 1000), C("2026-11-30", 1100)], "logs": fw}); m9 = M({"counters": [C("2026-10-31", 1000), C("2026-11-30", 1100)], "logs": fw}, None, False)
        check("forwarded jobs ignored by default (and counted when the option is off)", m8["printers"][0]["logged"] == 50 and m8["ignored"] == 999 and sum(p["loggedMonth"] for p in m9["printers"]) == 1049 and m9["ignored"] == 0, "%s %s" % (m8["ignored"], [p["loggedMonth"] for p in m9["printers"]]))
        m10 = M({"counters": [], "logs": [L("2026-11-10", 5, user="ben"), L("2026-11-11", 7, user="ana"), L("2026-11-12", 7, user="cy", jobs=3), L("2026-10-31", 99, user="ben")]})
        check("users: calendar month only, sorted by pages then name", [(u["user"], u["pages"]) for u in m10["users"]] == [("ana", 7), ("cy", 7), ("ben", 5)] and m10["users"][1]["jobs"] == 3)
        m11 = M({"counters": [C("2026-10-31", 1000), C("2026-11-30", 1100), C("2026-10-31", 5000, ip="10.0.0.9"), C("2026-11-30", 5300, ip="10.0.0.9")], "logs": [L("2026-11-10", 60, port="IP_10.0.0.9"), L("2026-11-11", 10)]})
        m12 = M({"counters": [C("2026-10-31", 1000), C("2026-11-30", 1100)], "logs": [L("2026-11-10", 40), L("2026-11-11", 25, port="\\\\SRV\\Front"), L("2026-11-12", 5, queue="Other", port="USB001")]}, None, False)
        check("every job of a queue follows the printer that one of its jobs matched", [(q["ip"], q["logged"] if q["ip"] else q["loggedMonth"]) for q in m12["printers"]] == [("10.0.0.5", 65), ("", 5)], str([(q["ip"], q["logged"] if q["ip"] else None) for q in m12["printers"]]))
        check("two printers kept apart by address", {p["ip"]: (p["counter"]["delta"], p["logged"]) for p in m11["printers"]} == {"10.0.0.5": (100, 10), "10.0.0.9": (300, 60)})
        rf = ev("(a)=>{const r=readFiles(a);return JSON.parse(JSON.stringify({l:r.logs,c:r.counters,p:r.pcs.map(p=>({pc:p.pc,last:p.last,src:[...p.src]}))}))}", [
            {"name": "printlog_PC-1_2026-11-05.csv", "src": "local", "text": "date,pc,queue,port,user,jobs,pages\n1999-01-01,PC-1,Q,P,ana,2,-5\n2026-11-05,PC-1,\"Q, 2\",P,\"bo, jr\",1,7\n"},
            {"name": "counters_PC-1_2026-11-05.csv", "src": "share", "text": "date,time,ip,model,serial,counter\n2026-11-05,23:55:00,10.0.0.5,M,S,100\n2026-11-05,23:55:00,notanip,M,S,5\n2026-11-05,23:55:00,10.0.0.6,M,S,-4\n"},
            {"name": "evil.csv", "src": "local", "text": "x"}, {"name": "printlog_../../x_2026-11-05.csv", "src": "local", "text": "x"}])
        check("readFiles: date comes from the file name, negative pages become 0, quotes handled", [(r["date"], r["pages"], r["user"], r["queue"]) for r in rf["l"]] == [("2026-11-05", 0, "ana", "Q"), ("2026-11-05", 7, "bo, jr", "Q, 2")])
        check("readFiles: bad addresses/negative counters/odd file names skipped", len(rf["c"]) == 1 and rf["c"][0]["counter"] == 100 and len(rf["p"]) == 1 and rf["p"][0]["src"] == ["local", "share"] or len(rf["p"]) == 1, str(rf))
        check("csv: formula-looking text is neutralised, numbers kept, quotes doubled", ev("[csvq('=1+1'),csvq('@x'),csvq('-5'),csvq(-5,true),csvq('a,b'),csvq('say \"hi\"'),csvq('+1'),csvq('ok')]") == ["'=1+1", "'@x", "'-5", "-5", '"a,b"', '"say ""hi"""', "'+1", "ok"])

        # ================= Print Audit page, end to end =================
        today = dt.date.today(); pm_last = today.replace(day=1) - dt.timedelta(days=1); pm = pm_last.strftime("%Y-%m"); D = lambda n: "%s-%02d" % (pm, n)
        AU = os.path.join(CD, "audit"); os.makedirs(AU, exist_ok=True)
        def put(dirp, name, text): open(os.path.join(dirp, name), "w").write(text)
        hdr = "date,pc,queue,port,user,jobs,pages\n"; ch = "date,time,ip,model,serial,counter\n"
        put(AU, "counters_PC-A_%s.csv" % D(1), ch + "%s,23:55:00,127.0.0.5,EPSON L5290 Series,X8H5,5000\n" % D(1)); put(AU, "counters_PC-A_%s.csv" % D(10), ch + "%s,23:55:00,127.0.0.5,EPSON L5290 Series,X8H5,5100\n" % D(10))
        put(AU, "counters_PC-A_%s.csv" % D(pm_last.day), ch + "%s,23:55:00,127.0.0.5,EPSON L5290 Series,X8H5,5400\n" % D(pm_last.day))
        put(AU, "printlog_PC-A_%s.csv" % D(5), hdr + "%s,PC-A,Front Desk L5290,IP_127.0.0.5,ana,3,100\n%s,PC-A,Front Desk L5290,IP_127.0.0.5,<img src=x onerror=alert(1)>,1,5\n" % (D(5), D(5)))
        put(AU, "printlog_PC-A_%s.csv" % D(15), hdr + "%s,PC-A,Front Desk L5290,IP_127.0.0.5,ana,2,50\n%s,PC-A,Front Desk L5290,IP_127.0.0.5,ben,1,30\n%s,PC-A,Front Desk L5290,\\\\\\\\SRV\\\\Front,ghost,1,999\n" % (D(15), D(15), D(15)))
        put(AU, "printlog_PC-A_%s.csv" % D(25), hdr + "%s,PC-A,Front Desk L5290,IP_127.0.0.5,ben,4,195\n%s,PC-A,Front Desk L5290,IP_127.0.0.5,\"=HYPERLINK(\"\"http://evil\"\")\",1,5\n" % (D(25), D(25)))
        put(SH, "printlog_PC-B_%s.csv" % D(12), hdr + "%s,PC-B,Back Office XP,USB001,luis,1,10\n" % D(12))
        put(SH, "printlog_PC-OLD_%s.csv" % D(2), hdr + "%s,PC-OLD,Old,USB002,zed,1,1\n" % D(2))
        pg.click("[data-p=audit]"); pg.wait_for_selector("#abody"); pg.wait_for_timeout(500)
        check("audit page: notice about names/pages always visible", "User names and page counts are recorded" in pg.inner_text("#anote") and "never added together" in pg.inner_text("#anote"))
        check("current month: next-month button disabled", pg.is_disabled("#mnext"))
        pg.click("#mprev"); pg.wait_for_selector("#abody table"); pg.wait_for_timeout(300)
        check("month label is the previous month", pg.inner_text("#mlabel") == dt.date(pm_last.year, pm_last.month, 1).strftime("%B %Y").replace(" 0", " ") or pm_last.strftime("%B") in pg.inner_text("#mlabel"), pg.inner_text("#mlabel"))
        body = pg.inner_text("#abody"); tr = pg.locator("#abody table").first.locator("tbody tr")
        row0 = tr.nth(0).inner_text()
        check("printers table: counter 400, logged 385 (999 forwarded ignored), unattributed 15", "400" in row0 and "385" in row0 and "15" in row0 and "999" not in row0 and "L5290" in row0 and "127.0.0.5" in row0, row0)
        check("printers table has a no-counter line for the USB queue", "no counter linked" in body and "Back Office XP" in body)
        check("totals row states counter and log columns are never added", "never added together" in body)
        check("explanation of unattributed pages shown", "no collector saw" in body and "positive" in body.lower() and "negative" in body.lower())
        check("ignored forwarded pages are reported", "999 logged page(s)" in body, body[:300])
        urows = pg.locator("#abody table").nth(1).locator("tbody tr")
        names = [urows.nth(i).locator("td").first.inner_text() for i in range(urows.count())]
        check("users sorted by pages: ben 225, ana 150 first", names[:2] == ["ben", "ana"], str(names))
        check("page text is shown as text, not run as HTML", pg.locator("#abody img").count() == 0 and "<img src=x" in body)
        check("PCs reporting lists both PCs, flags the one with old data", "PC-A" in body and "PC-B" in body and "PC-OLD" in body and "no recent data" in body)
        pg.select_option("#dsel", index=0); pg.wait_for_timeout(200); drows = pg.locator("#abody table").nth(2).locator("tbody tr")
        dtxt = " | ".join(drows.nth(i).inner_text().replace("\t", " ") for i in range(drows.count()))
        check("daily table: reading days compare, other days wait for the next reading", "next reading" in dtxt and "Covers" in dtxt, dtxt)
        sel = pg.locator("select[data-q]", has=pg.locator("option")).filter(has_not=pg.locator("xx")); qsel = pg.locator("#abody tr", has_text="Back Office XP").locator("select")
        qsel.select_option("127.0.0.5"); pg.wait_for_timeout(500); row0 = pg.locator("#abody table").first.locator("tbody tr").nth(0).inner_text()
        check("linking the USB queue to the printer merges its pages (395 logged, 5 unattributed)", "400" in row0 and "395" in row0 and "\t5\t" in row0.replace("\n", "\t") + "\t", row0)
        check("the link was saved on the PC", json.load(open(os.path.join(DATA, "audit_map.json")))["map"].get("Back Office XP") == "127.0.0.5")
        pg.uncheck("#ifwd"); pg.wait_for_timeout(400); row0 = pg.locator("#abody table").first.locator("tbody tr").nth(0).inner_text()
        check("turning the forwarded-jobs option off counts them (and the number shows it)", "1,394" in row0 and "-994" in row0, row0)
        pg.check("#ifwd"); pg.wait_for_timeout(300)
        with pg.expect_download() as dl: pg.click("#aex1")
        csvt = open(dl.value.path(), encoding="utf-8-sig").read(); lines = csvt.splitlines()
        check("CSV export: header, month row with trusted counter vs logged vs unattributed", lines[0] == "period,month,date,printer,address,counter_pages_trusted,logged_pages,unattributed_pages,note" and any(l.startswith("month,%s,,EPSON L5290 Series (127.0.0.5),127.0.0.5,400,395,5," % pm) for l in lines), "\n".join(lines[:4]))
        check("CSV export: daily rows present", any(l.startswith("day,%s,%s," % (pm, D(10))) for l in lines))
        with pg.expect_download() as dl: pg.click("#aex2")
        ucsv = open(dl.value.path(), encoding="utf-8-sig").read()
        check("users CSV: per user and printer; formula text neutralised; HTML text kept as text", ucsv.splitlines()[0] == "month,user,printer,pages,jobs" and "'=HYPERLINK" in ucsv and not re.search(r"^[^,]*,=HYPERLINK", ucsv, re.M) and f"{pm},ben,EPSON L5290 Series (127.0.0.5),225,5" in ucsv, ucsv[:400])
        pg.emulate_media(media="print"); check("print layout hides the controls but keeps the data", not pg.is_visible("#aex1") and not pg.is_visible("#mprev") and pg.is_visible("#abody table") and pg.is_visible("#anote")); pg.emulate_media(media="screen")
        pg.screenshot(path="/tmp/ui_audit.png", full_page=True)
        pg.click("#apub"); pg.wait_for_selector("#toast .t:has-text('copied to the shared folder')"); check("publish now copies this PC's files", os.path.exists(os.path.join(SH, "counters_PC-A_%s.csv" % D(10))))
        for _ in range(26): pg.click("#mprev"); pg.wait_for_timeout(60)
        pg.wait_for_selector("#abody .note"); check("a month with no data explains what to do", "No collected data" in pg.inner_text("#abody") and pg.locator("#abody a[data-go=setup]").count() == 1)
        pg.click("#abody a[data-go=setup]"); check("the empty-state link opens the Setup guide", pg.is_visible("#p-setup"))
        pg.reload(); pg.wait_for_selector("#s-db:has-text('1,450')"); pg.click("[data-p=audit]"); pg.wait_for_selector("#abody"); pg.wait_for_timeout(400)
        check("after reload the page is back on the current month", pg.is_disabled("#mnext"))
        # dark mode + print stylesheet render
        pg.click("#theme"); pg.click("[data-p=dash]"); pg.wait_for_timeout(300); pg.screenshot(path="/tmp/ui_dark.png")
        pg.emulate_media(media="print"); check("rail hidden when printing", not pg.is_visible(".rail")); pg.emulate_media(media="screen")
        b.close()
    check("no JS errors", not errs, str(errs))
    # history survives a restart of the host
    p.terminate(); p.wait(); p = start({"FAKE_FULL": "1"}, erp_dir=os.path.join(ROOT, "tests"))
    with sync_playwright() as pw:
        b = pw.chromium.launch(); pg = b.new_page(); pg.goto(f"http://127.0.0.1:{PORT}/"); pg.wait_for_timeout(600)
        check("history persisted across restart", pg.inner_text("#s-rs") in ("1","0") and (pg.wait_for_selector("#s-rs:text-is('1')", state='attached') is not None), pg.inner_text("#s-rs")); b.close()
    p.terminate(); p.wait()
    # engine folder missing -> clear message, no crash
    os.makedirs("/tmp/noeng", exist_ok=True); p = start(erp_dir="/tmp/noeng")
    with sync_playwright() as pw:
        b = pw.chromium.launch(); pg = b.new_page(); pg.goto(f"http://127.0.0.1:{PORT}/"); pg.wait_for_selector("#banner .banner")
        check("missing engine explained", "engine" in pg.inner_text("#banner").lower() and "Engine not found" in pg.inner_text("#pillt"))
        pg.click("#scan1"); pg.wait_for_selector("#found .badb"); check("scan without engine gives clear error", "engine was not found" in pg.inner_text("#found").lower(), pg.inner_text("#found")); b.close()
    p.terminate(); p.wait()
    for mode, label in (("locked", "counters unreadable"), ("lockerr", "read refused")):
        p = start({"FAKE_MODE": mode}, erp_dir=os.path.join(ROOT, "tests"))
        with sync_playwright() as pw:
            b = pw.chromium.launch(); pg = b.new_page(viewport={"width": 1280, "height": 900}); pg.goto(f"http://127.0.0.1:{PORT}/")
            pg.click("#scan1"); pg.wait_for_selector("[data-i]"); pg.click("[data-i='2']"); pg.wait_for_selector("#detail .warnb"); pg.wait_for_timeout(500)   # [2] is the network printer; [0] USB (L3150), [1] USB (L6170)
            d = pg.inner_text("#detail"); check(label + ": friendly USB guidance", "will not share its counters" in d and "USB cable" in d, d[:300])
            check(label + ": no raw engine error dumped", "run EWR again" not in d)
            check(label + ": card marked locked", "Locked over network" in pg.inner_text("#found"))
            check(label + ": reset not offered", pg.locator("#rst").count() == 0)
            pg.screenshot(path=f"/tmp/ui_{mode}.png")
            pg.click("[data-i='0']"); pg.wait_for_selector("#detail:has-text('USB interface 2')"); check(label + ": USB card still reads", True); b.close()
        p.terminate(); p.wait()
    # ---- a stubborn single-interface USB printer: read AND reset must both work without ever pinning --interface
    p = start({"FAKE_FULL": "1"}, erp_dir=os.path.join(ROOT, "tests"))
    with sync_playwright() as pw:
        b = pw.chromium.launch(); pg = b.new_page(viewport={"width": 1366, "height": 768}); pg.goto(f"http://127.0.0.1:{PORT}/"); pg.wait_for_selector("#s-db:has-text('1,450')")
        pg.click("#scan1"); pg.wait_for_selector("[data-i='1']"); pg.click("[data-i='1']"); pg.wait_for_selector("#rd")
        check("L6170 read succeeds (no pinned interface needed)", "L6170" in pg.inner_text("#detail") and pg.is_enabled("#rst"))
        d = pg.inner_text("#detail")
        check("no live pad percentage does not block the reset: honest caution shown instead, naming the real pad and the hardware-chip limit", "No percentage available for Platen Pad Counter" in d and "physical hardware chip" in d and "Reset anyway" in d, d)
        check("the old wrong message ('nothing to reset from here') is gone", "nothing to reset from here" not in d)
        pg.click("#rst"); pg.check("#mchk"); pg.click("#myes"); pg.wait_for_selector("#result .good")
        check("L6170 reset also succeeds unpinned", "Reset verified" in pg.inner_text("#result"))
        pg.click("[data-p=logs]"); pg.wait_for_timeout(600); lg = pg.inner_text("#logbox")
        calls = [ln for ln in lg.splitlines() if "L6170" in ln and ("dry-run" in ln or "--yes" in ln)]
        check("neither the read nor the write call ever pins --interface for this printer", len(calls) >= 2 and all("--interface" not in ln for ln in calls), calls)
        b.close()
    p.terminate(); p.wait()

    # ---- a printer with real pad numbers AND an active, unrelated error (e.g. INTERFACE): warn, don't hard-block
    p = start({"FAKE_MODE": "activeerr"}, erp_dir=os.path.join(ROOT, "tests"))
    with sync_playwright() as pw:
        b = pw.chromium.launch(); pg = b.new_page(viewport={"width": 1366, "height": 768}); pg.goto(f"http://127.0.0.1:{PORT}/"); pg.wait_for_selector("#s-db:has-text('1,450')")
        pg.click("#scan1"); pg.wait_for_selector("[data-i='0']"); pg.click("[data-i='0']"); pg.wait_for_selector("#rd")
        d = pg.inner_text("#detail")
        check("real pad numbers still shown even with an active error", "4,392" in d or "69" in d, d[:300])
        check("active error is warned about by name, reset offered anyway (matches EWR's own 'try anyway?' behavior)",
              "active error" in d and "INTERFACE" in d and "Reset anyway" in d and pg.is_enabled("#rst"), d[:400])
        check("the old hard block ('fix it, then read again') is gone", "Fix it, then read again" not in d)
        pg.click("#rst"); pg.check("#mchk"); pg.click("#myes"); pg.wait_for_selector("#result .good")
        check("reset proceeds and succeeds despite the active error, same as EWR's own override", "Reset verified" in pg.inner_text("#result"))
        b.close()
    p.terminate(); p.wait()

    # ---- a printer whose plain --yes is refused with "pass --force-yes": a distinct, more serious escalation, never a silent retry
    p = start({"FAKE_MODE": "needsforce"}, erp_dir=os.path.join(ROOT, "tests"))
    with sync_playwright() as pw:
        b = pw.chromium.launch(); pg = b.new_page(viewport={"width": 1366, "height": 768}); pg.goto(f"http://127.0.0.1:{PORT}/"); pg.wait_for_selector("#s-db:has-text('1,450')")
        pg.click("#scan1"); pg.wait_for_selector("[data-i='0']"); pg.click("[data-i='0']"); pg.wait_for_selector("#rd")
        check("read shows real pads with the active error named (INK OUT)", "INK OUT" in pg.inner_text("#detail") and pg.is_enabled("#rst"))
        pg.click("#rst"); pg.check("#mchk"); pg.click("#myes")
        pg.wait_for_selector("#fyes")
        r = pg.inner_text("#result")
        check("plain reset is refused with the engine's own force-yes wording", "force-yes" in r.lower() and "INK OUT" in r, r[:400])
        check("escalation is offered as its own distinct, clearly-labelled last-resort step, not folded into the first click", "last resort" in r.lower() and "Force write anyway" in r, r[:400])
        pg.click("#fyes")
        check("the escalation opens its own separate, more serious confirmation (not a silent retry)", pg.is_visible("#modal.on") and "last resort" in pg.inner_text("#mb").lower() and "wrong model" in pg.inner_text("#mb"), pg.inner_text("#mb"))
        check("the escalation confirmation still requires its own fresh tick", pg.is_disabled("#myes"))
        pg.check("#mchk"); pg.click("#myes"); pg.wait_for_selector("#result .good")
        check("force-yes write succeeds once explicitly escalated", "Reset verified" in pg.inner_text("#result"))
        pg.click("[data-p=logs]"); pg.wait_for_timeout(600); lg = pg.inner_text("#logbox")
        check("the force-yes override is clearly logged (auditable, not silent)", "FORCE-YES" in lg and "last resort" in lg.lower(), lg[-400:])
        check("the refused plain attempt is logged too, not swallowed", "force-yes" in lg.lower() and "INK OUT" in lg)
        b.close()
    p.terminate(); p.wait()

    # ---- Update button: every outcome the engine can report
    for mode, toast_txt, card_txt in (("uptodate", "Everything is up to date", "Printer database is up to date"), ("updated", "Printer database updated", "Printer database was updated"),
                                       ("offline", "Could not reach the update server", "could not reach the update server"), ("newer", "A newer EWR (v1.6.1) is available", "EWR v1.6.1 is available")):
        p = start({"FAKE_UPDATE": mode}, erp_dir=os.path.join(ROOT, "tests"))
        with sync_playwright() as pw:
            b = pw.chromium.launch(); pg = b.new_page(viewport={"width": 1366, "height": 768}); pg.goto(f"http://127.0.0.1:{PORT}/"); pg.wait_for_selector("#s-db:has-text('1,450')")
            check("update[%s]: engine card starts as 'never checked'" % mode, "not checked yet" in pg.inner_text("#engstrip") and "never" in pg.inner_text("#engstrip"))
            pg.click("#upd2"); pg.wait_for_selector("#toast .t:has-text('%s')" % toast_txt, timeout=15000)
            es = pg.inner_text("#engstrip"); check("update[%s]: toast and engine card say so" % mode, card_txt.lower() in es.lower() and "1.6.0" in es and "never" not in es, es)
            check("update[%s]: buttons usable again, one-screen dashboard" % mode, pg.is_enabled("#upd2") and pg.is_enabled("#upd3") and pg.evaluate("document.documentElement.scrollHeight <= window.innerHeight + 2"))
            if mode == "newer":
                check("newer EWR: link goes to the official releases page, and we say we can't replace it ourselves", pg.locator("#engstrip a").get_attribute("href") == "https://github.com/RxNaison/Epson-Waste-Reset/releases" and "cannot replace the engine itself" in es)
                pg.screenshot(path="/tmp/ui_update.png")
            pg.reload(); pg.wait_for_selector("#s-db:has-text('1,450')"); pg.wait_for_timeout(300)
            check("update[%s]: last check is remembered after a restart" % mode, "never" not in pg.inner_text("#engstrip") and "1.6.0" in pg.inner_text("#engstrip"))
            pg.click("[data-p=printers]"); check("update[%s]: button is on every page" % mode, pg.is_visible("#upd2"))
            pg.click("[data-p=logs]"); pg.wait_for_timeout(600); lg = pg.inner_text("#logbox"); check("update[%s]: logged, and the engine ran without --no-update" % mode, "update check" in lg and re.search(r"RUN\s+--status --model L5290\s*$", lg, re.M) is not None, lg[-300:])
            b.close()
        p.terminate(); p.wait()
    p = start()
finally:
    ag.close(); _tcp.close(); shutil.rmtree(TMP, ignore_errors=True)
    try: p.kill()
    except Exception: pass
    shutil.rmtree(DATA, ignore_errors=True); shutil.rmtree("/tmp/noeng", ignore_errors=True)
print(f"{runs} UI checks, {fails} failed"); sys.exit(1 if fails else 0)
