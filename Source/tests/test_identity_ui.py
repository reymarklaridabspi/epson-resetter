#!/usr/bin/env python3
"""Browser checks for serial-based USB identity and a lost reset response."""
import contextlib
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess
import tempfile
import time
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
ART = ROOT / "out/review"
ART.mkdir(parents=True, exist_ok=True)
checks = 0


def check(label, condition):
    global checks
    checks += 1
    assert condition, label


@contextlib.contextmanager
def host(mode, **extra):
    with tempfile.TemporaryDirectory(prefix="erp-identity-ui-") as folder:
        root = Path(folder); (root / "engine").mkdir()
        for name, source in [("ewr", ROOT / "tests/engine/ewr"), ("database.json", ROOT.parent / "engine/database.json")]:
            shutil.copy2(source, root / "engine" / name)
        (root / "engine/ewr").chmod(0o755)
        sock = socket.socket(); sock.bind(("127.0.0.1", 0)); port = sock.getsockname()[1]; sock.close()
        env = dict(os.environ, ERP_DIR=folder, ERP_NOUI="1", ERP_PORT=str(port), FAKE_MODE=mode, FAKE_FULL="1")
        env.update(extra)
        proc = subprocess.Popen(["/tmp/erp_test"], env=env, stderr=subprocess.PIPE)
        try:
            for _ in range(100):
                try:
                    with socket.create_connection(("127.0.0.1", port), .1): break
                except OSError: time.sleep(.05)
            yield root, f"http://127.0.0.1:{port}/"
        finally:
            proc.terminate(); proc.wait(timeout=5)
            diagnostic = proc.stderr.read().decode()
            check("no sanitizer error", "ERROR: AddressSanitizer" not in diagnostic and "runtime error:" not in diagnostic)


with sync_playwright() as pw:
    browser = pw.chromium.launch()
    try:
        with host("same-model") as (root, url):
            pg = browser.new_page(viewport={"width": 1440, "height": 900}); errors = []
            pg.on("pageerror", lambda e: errors.append(str(e)))
            pg.goto(url); pg.wait_for_function("() => dbMap !== null"); pg.evaluate("document.documentElement.dataset.theme='dark'"); pg.wait_for_timeout(300); pg.screenshot(path=str(ART / "dashboard-dark.png"), full_page=True)
            pg.click("#scan1"); pg.wait_for_selector("#found [data-i='3']")
            cards = pg.locator("#found .pc").filter(has_text="L3150")
            check("two physical same-model printers stay separate", cards.count() == 2 and "USB-ONE" in cards.nth(0).inner_text() and "USB-TWO" in cards.nth(1).inner_text())
            cards.nth(1).locator("button").click(); pg.wait_for_selector("#detail:has-text('USB-TWO')")
            check("selected printer serial and connection displayed", "USB interface 2" in pg.inner_text("#detail"))
            check("health summary calls out full pads and reports the lowest ink", "Waste pad service required" in pg.inner_text("#service-overview") and "72%" in pg.inner_text("#service-overview") and "Black" in pg.inner_text("#service-overview"))
            check("health snapshot has a read time and four guide steps", bool(pg.inner_text(".health-time")) and pg.locator(".guide-step").count() == 4)
            pg.screenshot(path=str(ART / "printer-dark.png"), full_page=True)
            check("selected printer highlighted", pg.locator("#found .is-selected").count() == 1 and "USB-TWO" in pg.inner_text("#found .is-selected"))
            pg.click("#theme"); pg.wait_for_timeout(300); pg.screenshot(path=str(ART / "printer-light.png"), full_page=True)
            pg.set_viewport_size({"width":390,"height":844})
            check("small-window printer layout stays inside viewport", pg.evaluate("document.documentElement.scrollWidth <= innerWidth"))
            pg.screenshot(path=str(ART / "printer-mobile.png"), full_page=True)
            pg.set_viewport_size({"width":1440,"height":900}); pg.click("#theme")
            pg.click("#rst"); check("fresh maintenance confirmation required", pg.is_disabled("#myes")); pg.check("#mchk")
            check("review explains physical servicing and restart", "does not remove waste ink" in pg.inner_text("#mb") and "turn the printer off and on" in pg.inner_text("#mb"))
            # Complete the backend operation, then simulate losing its HTTP response.
            def drop_response(route): route.fetch(); route.abort()
            pg.route("**/api/reset", drop_response)
            pg.click("#myes"); pg.wait_for_selector("#result:has-text('before another reset')")
            check("lost response is not reported as success", "Reset verified" not in pg.inner_text("#result"))
            check("lost response requires a fresh read and keeps outcome unconfirmed", pg.is_disabled("#rst") and "Outcome unconfirmed" in pg.inner_text("#service-overview") and "Read again before further service" in pg.inner_text("#service-overview"))
            pg.click("[data-p=reports]"); pg.wait_for_selector("#hist:has-text('Reset verified')")
            pg.screenshot(path=str(ART / "reports-dark.png"), full_page=True)
            pg.fill("#histsearch", "NONEXISTENT"); check("report search filters records", pg.locator("#hist tbody tr").count() == 0)
            pg.fill("#histsearch", "USB-TWO"); pg.select_option("#histtype", "reset"); check("report filters find the selected printer reset", pg.locator("#hist tbody tr").count() == 1)
            records = [json.loads(p.read_text()) for p in (root / "data/attempts").glob("*.json")]
            check("backend completes and saves independently of browser response", len(records) == 1 and records[0]["ok"] and records[0]["serial"] == "USB-TWO" and records[0]["via"] == "USB interface 2")
            check("no browser exception", not errors)
            pg.close()
        with host("composite") as (_, url):
            pg = browser.new_page(); pg.goto(url); pg.click("#scan1"); pg.wait_for_selector("#found [data-i='2']")
            cards = pg.locator("#found .pc").filter(has_text="L3150")
            check("same serial interfaces form one physical printer", cards.count() == 1 and "2 interfaces" in cards.inner_text() and "USB-ONE" in cards.inner_text())
            pg.close()
        with host("noserial") as (_, url):
            pg = browser.new_page(); pg.goto(url); pg.click("#scan1"); pg.wait_for_selector("#found [data-i='3']")
            pg.click("[data-i='3']"); pg.wait_for_selector("#detail:has-text('did not provide a serial number')")
            check("missing serial visibly blocks reset", pg.locator("#rst").count() == 0 and pg.locator("#detail button:has-text('Reset waste pad')").is_disabled())
            check("guide does not claim a missing serial was checked", "Serial number unavailable" in pg.inner_text(".guide-step:first-child") and "done" not in pg.locator(".guide-step:first-child").get_attribute("class"))
            pg.close()
        for mode, expected in (("nearfull", "Approaching the service limit"), ("missinghealth", "Some readings are unavailable"), ("activeerr", "Printer needs attention")):
            with host(mode, FAKE_FULL="") as (_, url):
                pg = browser.new_page(); pg.goto(url); pg.click("#scan1"); pg.wait_for_selector("#found [data-i='2']")
                pg.click("[data-i='0']"); pg.wait_for_selector(".health-card")
                check("health classification: " + mode, expected in pg.inner_text("#service-overview"))
                if mode == "missinghealth":
                    check("missing measurements stay unknown, not zero or healthy", pg.inner_text("#service-overview").count("Not reported") == 2 and "0%" not in pg.inner_text("#service-overview") and "0%" not in pg.inner_text(".ring") and "below the limit" not in pg.inner_text("#service-overview"))
                pg.close()
        with host("") as (_, url):
            pg = browser.new_page(); pg.goto(url); pg.click("#scan1"); pg.wait_for_selector("#found [data-i='2']")
            pg.click("[data-i='0']"); pg.wait_for_selector(".health-card"); pg.click("#rst"); pg.check("#mchk"); pg.click("#myes")
            pg.wait_for_selector("#result:has-text('Reset verified')")
            check("verified write is separate from final fresh readings", "Write verified" in pg.inner_text("#service-overview") and "Power cycle, then read again" in pg.inner_text("#service-overview") and "Before reset attempt" in pg.inner_text("#service-overview"))
            pg.click("#rd"); pg.wait_for_selector("#detail:has-text('No reset needed yet')")
            check("fresh post-service read completes guide", "Read refreshed after service" in pg.inner_text(".guide-step:last-child") and "done" in pg.locator(".guide-step:last-child").get_attribute("class") and "Read again before further service" not in pg.inner_text("#service-overview"))
            pg.close()
        with host("") as (_, url):
            pg = browser.new_page(viewport={"width":1366,"height":768}); requests=[]; errors=[]
            pg.on("pageerror", lambda error: errors.append(str(error)))
            def engine_route(route):
                action=route.request.url.rsplit("/",1)[-1]
                if action == "status": result={"ok":True,"supported":True,"update":None}
                else:
                    requests.append(action)
                    result={"ok":True,"currentVersion":"1.6.2" if action == "install" else "1.6.0","latestVersion":"1.6.2","available":action != "install","state":{"check":"available","stage":"ready","install":"installed"}[action],"message":{"check":"A new printer engine is available.","stage":"Engine download verified. Ready to install.","install":"Printer engine updated. Read the printer again before service."}[action]}
                route.fulfill(content_type="application/json",body=json.dumps(result))
            pg.route("**/api/engineupdate/**",engine_route)
            pg.goto(url);pg.wait_for_selector("#engine-check:not([disabled])");pg.wait_for_function("() => dbMap !== null")
            check("engine update controls are separate from database refresh", "Refresh database" in pg.inner_text("#upd3") and pg.locator("#engine-install").count() == 0)
            pg.click("#engine-check");pg.wait_for_selector("#engine-download")
            check("engine check offers a download without installing", requests == ["check"] and "Update available" in pg.inner_text("#engstrip") and pg.locator("#engine-install").count() == 0)
            pg.evaluate("document.documentElement.dataset.theme='dark'");pg.wait_for_timeout(300);pg.screenshot(path=str(ART / "engine-update-dark.png"),full_page=True)
            pg.click("#theme");pg.wait_for_timeout(300);pg.screenshot(path=str(ART / "engine-update-light.png"),full_page=True)
            pg.set_viewport_size({"width":390,"height":844})
            check("engine update controls fit a narrow window", pg.evaluate("document.documentElement.scrollWidth <= innerWidth"))
            pg.screenshot(path=str(ART / "engine-update-mobile.png"),full_page=True)
            pg.set_viewport_size({"width":1366,"height":768})
            pg.click("#engine-download");pg.wait_for_selector("#engine-install")
            check("verified download waits for explicit installation", requests == ["check","stage"] and "Ready to install" in pg.inner_text("#engstrip"))
            pg.click("#engine-install");pg.wait_for_selector("#engine-update-result:has-text('Printer engine updated')")
            check("engine installation refreshes version and requests a printer read", requests == ["check","stage","install"] and "EWR 1.6.2" in pg.inner_text("#engstrip") and "read the printer again" in pg.inner_text("#detail").lower() and pg.locator("#engine-install").count() == 0)
            check("engine update UI has no browser errors", not errors)
            pg.close()
        with host("") as (_, url):
            pg=browser.new_page(viewport={"width":1366,"height":768});errors=[]
            pg.on("pageerror",lambda error:errors.append(str(error)))
            pg.goto(url);pg.wait_for_function("() => dbMap !== null")
            check("dashboard counters show actual values immediately", pg.inner_text("#s-db") == pg.evaluate("dbCount.toLocaleString()"))
            for theme in ("dark","light"):
                pg.evaluate("theme => document.documentElement.dataset.theme=theme",theme);pg.wait_for_timeout(250)
                pg.screenshot(path=str(ART / ("workspace-dashboard-"+theme+".png")),full_page=True)
            for target in ("printers","network","setup","audit","logs","reports","updates"):
                pg.click(".nav[data-p='"+target+"']");pg.wait_for_timeout(150)
                check("desktop page has context and stays within window: "+target, bool(pg.inner_text("#page-description")) and pg.evaluate("document.documentElement.scrollWidth <= innerWidth"))
                if target in ("network","setup","updates","reports"):
                    pg.screenshot(path=str(ART / ("workspace-"+target+".png")),full_page=True)
            check("optional token settings start collapsed", not pg.locator("#app-token").is_visible())
            pg.click(".advanced-access summary");check("advanced access is available when needed", pg.locator("#app-token").is_visible())
            pg.click(".nav[data-p='network']");pg.fill("#ip","bad-address");pg.press("#ip","Enter");pg.wait_for_selector("#ipres .badb")
            check("Enter validates a printer address and restores its action", "valid IPv4" in pg.inner_text("#ipres") and pg.is_enabled("#chk"))
            pg.click(".nav[data-p='logs']");pg.focus(".tab[data-t='act']");pg.keyboard.press("ArrowRight")
            check("log tabs support arrow keys and selected tab semantics", pg.locator(".tab[data-t='trace']").get_attribute("aria-selected") == "true" and pg.locator("#logbox").get_attribute("aria-labelledby") == "log-tab-trace")
            pg.keyboard.press("Home");check("Home returns to first log tab", pg.locator(".tab[data-t='act']").get_attribute("aria-selected") == "true")
            pg.click(".nav[data-p='dash']");pg.click("#scan1");pg.wait_for_selector("#found [data-i='2']");pg.click("[data-i='0']");pg.wait_for_selector("#rst");pg.click("#rst")
            check("reset confirmation starts with maintenance acknowledgement", pg.evaluate("document.activeElement.id") == "mchk")
            pg.keyboard.press("Shift+Tab");check("reset dialog traps reverse tab", pg.evaluate("document.activeElement.id") == "mno")
            pg.keyboard.press("Tab");check("reset dialog traps forward tab", pg.evaluate("document.activeElement.id") == "mchk")
            pg.keyboard.press("Escape");check("Escape cancels and restores reset trigger focus", not pg.locator("#modal").is_visible() and pg.evaluate("document.activeElement.id") == "rst")
            pg.click(".nav[data-p='reports']");pg.wait_for_selector("#hist table");pg.fill("#histsearch","NO-MATCH")
            check("filtered empty history explains why and offers recovery", "No matching records" in pg.inner_text("#hist"))
            pg.click("#history-empty-action");check("clear filters restores the saved reading", pg.locator("#hist tbody tr").count() == 1 and pg.input_value("#histsearch") == "")
            pg.set_viewport_size({"width":390,"height":844});pg.click("#menu-toggle")
            check("small-window navigation expands accessibly", pg.locator("#menu-toggle").get_attribute("aria-expanded") == "true" and pg.locator("#primary-navigation").is_visible())
            pg.screenshot(path=str(ART / "workspace-mobile-menu.png"),full_page=True)
            pg.keyboard.press("Escape");check("navigation Escape closes and restores focus", not pg.locator("#primary-navigation").is_visible() and pg.evaluate("document.activeElement.id") == "menu-toggle")
            for target in ("dash","printers","network","setup","audit","logs","reports","updates"):
                pg.click("#menu-toggle");pg.click(".nav[data-p='"+target+"']");pg.wait_for_timeout(150)
                check("small-window page fits and navigation closes: "+target, pg.evaluate("document.documentElement.scrollWidth <= innerWidth") and pg.locator("#menu-toggle").get_attribute("aria-expanded") == "false" and not pg.locator("#primary-navigation").is_visible())
                if target in ("dash","network","updates","reports"):
                    pg.screenshot(path=str(ART / ("workspace-mobile-"+target+".png")),full_page=True)
            check("workspace interactions have no browser errors", not errors)
            pg.close()
        for update in ("uptodate", "updated", "offline", "newer"):
            with host("", FAKE_UPDATE=update) as (_, url):
                pg = browser.new_page(viewport={"width":1366,"height":768})
                pg.goto(url); pg.wait_for_function("() => dbMap !== null")
                pg.click("#upd2"); pg.wait_for_selector("#toast .t"); pg.wait_for_selector("#upd3:not([disabled])")
                dimensions = pg.evaluate("({height:document.documentElement.scrollHeight,viewport:innerHeight,hero:document.querySelector('.hero').offsetHeight,engine:document.querySelector('.dgrid').offsetHeight})")
                check("compact dashboard fits after " + update + ": " + str(dimensions), dimensions["height"] <= dimensions["viewport"] + 2)
                if update == "newer":
                    pg.screenshot(path=str(ART / "dashboard-update-light.png"), full_page=True)
                    pg.set_viewport_size({"width":390,"height":844})
                    check("small-window dashboard stays inside viewport", pg.evaluate("document.documentElement.scrollWidth <= innerWidth"))
                pg.close()
    finally: browser.close()
print(f"{checks} USB identity/browser recovery checks passed")
