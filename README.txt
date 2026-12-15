EPSON RESETTER PRO 1.8.0   (Refreshed workspace and accessible navigation)

GIVING THIS APP TO ANOTHER USER
  Download EpsonResetterPro-1.8.0-win-x64.zip from GitHub Releases, extract the entire ZIP
  into a writable folder, then run EpsonResetterPro.exe. Do not run it from inside the ZIP.
  Keep the engine folder beside the EXE: engine/ewr.exe and engine/database.json are required.
  The standalone EXE release asset is for updating an existing installation, not a fresh install.
  Distribute the release ZIP, not your working folder, logs, service history or printer backups.

WORKSPACE DESIGN AND ACCESSIBILITY
  Pages include task descriptions, visible field labels and consistent action buttons.
  Small windows use the navigation menu at the top left; Escape closes it.
  Reset confirmations keep keyboard focus inside the dialog and restore it when cancelled.
  Use Enter to check a printer IP address, and arrow keys to switch between log tabs.
  Service history distinguishes an empty history from a search with no matches.

PRINTER HEALTH AND GUIDED SERVICE
  After a read, the health summary shows the highest reported waste counter, lowest reported ink,
  reset readiness, connection used and reading time. Missing readings remain explicitly unknown.
  The guided steps cover reading, maintenance review, reset verification and a fresh read after
  restarting the printer. The backend owns the actual backup/write/verification transaction.
  A verified or unconfirmed reset marks the displayed figures as old and requires another read.
  Resetting a counter does not clean or replace the physical waste ink pad.

UPDATING THE PRINTER ENGINE
  This portable release includes EWR v1.6.2.
  Engine updates are separate from app and printer database updates. In Engine and database,
  choose Check engine release, Download engine, then Install engine. An internet connection is needed.
  The app downloads the upstream RxNaison/Epson-Waste-Reset Windows ZIP and verifies its SHA-256
  against GitHub's asset digest. Only EWR/ewr.exe is extracted; the ZIP's database is ignored.
  Installation waits for current printer operations, retains engine/ewr.exe.previous, and checks
  the installed engine's help/version output. A failed startup check restores the previous engine.
  No reset or printer write is performed by the engine updater. Read the printer again afterward.
==========================================================================================
Standalone Windows program. Front end for the official EWR engine (engine\ewr.exe, Apache-2.0).
USB + network detection, ink and waste-pad readings, verified waste-pad reset,
printable activity log, engine trace and service records.
NEW in 1.4: refreshed dashboard with printer artwork and CMYK accents, a separate selected-printer
panel, light/dark themes, responsive layouts, and service-record search and filters.
NEW in 1.5: background checks for this app's GitHub releases, verified downloads, install/restart
with rollback, and an automatic build/test/release workflow after code is pushed.
NEW in 1.2: Scan address ranges (printers on other subnets), Setup guide and Print Audit (who printed how many
pages, checked against each printer's own counter). IT staff: read IT_README.txt.

START
  1. Extract this whole folder anywhere (Desktop, D:\Tools, a USB stick).
  2. Double-click EpsonResetterPro.exe. It opens in its own window (needs Microsoft Edge or Chrome,
     already on Windows 10/11). Closing the window closes the program.
  3. Scan -> pick the printer -> Read counters.
  Keep EpsonResetterPro.exe and the "engine" folder together. Do not open anything in Source\ to run the app.

WHERE THINGS ARE SAVED   (folder "data" next to the exe; if that is read-only: %LocalAppData%\EpsonResetterPro)
  activity.log   every action, every engine command and its raw output (Logs page: view, copy, save, print)
  history.json   every reading and reset (Reports page: print or CSV)
  attempts\     separate server-owned reset records, including refusals and unconfirmed outcomes
  settings.json  SNMP community, last scanned ranges, tracked printers, shared folder (plain text; the community is never written to the log)
  audit_map.json which Windows print queue belongs to which printer counter (Print Audit page)
  Collected print-audit files are in C:\\ProgramData\\EpsonResetterPro\\audit (see IT_README.txt).
  engine\backups EWR's own counter backups, made before every reset

USING A NEWER ENGINE
  Replace engine\ewr.exe and engine\database.json with newer official ones. Nothing else changes.

SAFETY
  - A reset only zeroes the counters. Clean or replace the physical waste ink pad, otherwise ink can leak.
  - Reset is offered when the pad limit is reached. "Reset anyway" needs an explicit tick.
  - Every reset re-checks the printer's model and serial number, including USB resets.
  - Same-model USB interfaces are probed separately and grouped only when their serial numbers match.
    Interfaces that cannot be identified remain separate candidates; they are never silently merged.
  - The backend locks the complete check/write/verify sequence. Another window cannot insert an engine
    request between those steps. Direct engine writes through the general command endpoint are refused.
  - Every valid reset attempt is saved before printer operations begin, then updated with its outcome.
    If an attempt cannot be saved, no reset runs. Interrupted/uncertain writes are never labeled verified.
  - Reports include errors, attempt IDs and the engine backup folder. The attempt JSON also preserves
    preflight data and the exact engine result. Existing history is kept; browser windows append readings.
  - Duplicate request IDs cannot run twice. Force write still needs a separate confirmation, and the
    backend requires a matching recent normal-reset refusal; that escalation can only be consumed once.
  - Every reset is read back and verified. Turn the printer off and on, then read it again afterward.
  - The program only listens on 127.0.0.1 and refuses requests without its per-launch key.
  Use only on printers you own or service.

SCANNING OTHER SUBNETS   (Printers page > "Scan address ranges")
  The normal scan only sees printers on this PC's own subnet. To find printers elsewhere (a router in between),
  type the ranges, one per line:   10.10.1.0/24     172.40.1.0/24     10.10.2.5     10.10.3.10-10.10.3.50
  - Up to 1,000 addresses per scan (a /24 is 254). Bigger ranges are refused; scan in parts.
  - The program sends a standard SNMP read request (UDP port 161) to each address, asks silent addresses a second time,
    then asks each answer for its model name. Only Epson devices become printer cards; other devices that answer are
    just counted. Results are added to the cards already on screen. Nothing is written to any printer.
  - SNMP community: printers normally use "public". If yours is different, open "SNMP settings" and save it.
  - It only reaches what this PC can reach. Across a router (for example from a hotspot subnet) the router/firewall must
    allow UDP 161 from this PC to the printer subnets and the replies back. If a printer answers "Check by IP"
    but not the range scan, the printer's SNMP community is the first thing to look at.
  - Not Epson-only knowledge: a device with no answer can mean SNMP is off, a firewall, or a different community.
  - The scan is only a finder. Reading counters still uses the EWR engine and the same rules as before: a printer that
    locks EEPROM reads over the network still has to be read over USB.

UPDATING THE PRINTER DATABASE AND THE ENGINE   (Update button, top right of every page; also on the Dashboard)
  The engine (EWR) keeps its own printer database. The program normally runs it offline. "Update" lets it check once:
  - If a newer printer database exists, EWR downloads it into engine\database.json and the model count refreshes.
  - If a newer EWR version exists, the Dashboard says so and links to the official releases page. The program cannot
    replace ewr.exe itself: download the new ewr.exe yourself and put it in the engine folder.
  - With no internet it says so and keeps using the database on disk. Nothing is written to any printer.
  After an update, database.json no longer matches SHA256SUMS.txt. That is expected.

UPDATING THIS APP FROM GITHUB   (App update button, or App updates in the sidebar)
  1. App updates are separate from EWR engine/database updates. The app checks in the background
     when it starts; turn this off under App updates > Update preferences if you prefer manual checks.
  2. This repository is public: reymarklaridabspi/epson-resetter. Update checks and downloads do not
     require a GitHub sign-in or token. Optional saved access is stored only in Windows Credential
     Manager for your Windows account, never in source, settings, logs or the executable.
  3. Choose Download update. Only a newer stable release is accepted. Its executable must match
     SHA256SUMS.txt and GitHub's asset digest when supplied. An incomplete/bad download is not installed.
  4. Choose Install and restart after finishing printer work. The backend waits for the current
     printer operation, then restarts the app on the same local port so the window reconnects.
     Only EpsonResetterPro.exe is replaced. Engine files, settings, history and printer backups remain.
  5. The old executable is retained as EpsonResetterPro.exe.previous. If the new executable cannot
     start and report its expected app version, the installer restores the old one and restarts it.
     A read-only installation folder needs a manual replacement; no administrator elevation is requested.
  6. Downloads and updater status are kept under the data folder. No release token is distributed.
     The first move from v1.4 to v1.5 is a manual executable replacement; later versions use this flow.

GITHUB DEVELOPMENT AND RELEASES
  AGENTS.md instructs the coding agent to commit and push verified changes to origin/main after tasks.
  The GitHub Actions workflow checks native code, reset safeguards, browser UI and Windows updater,
  then publishes v<VERSION> if that release does not already exist. Increment VERSION for a new app
  release. Existing published assets are preserved. The package includes only explicit application,
  engine, database, license and README files; logs and runtime data are excluded.

PRINT AUDIT   (Setup guide and Print Audit pages; details for IT in IT_README.txt)
  User names and page counts are recorded. TELL STAFF FIRST (the Setup guide has the wording and locks the install
  button until you confirm). Document names are never read or stored.
  - Setup guide: in-app PASS/FAIL checks for this PC (print log on, collector tasks, last collection, shared folder) and
    for each printer (reachable, answers SNMP, reports a page counter).
  - Collector: an administrator installs it from the Setup guide. It enables the Windows print log (50 MB) and creates
    a daily SYSTEM task (23:55, plus one at start-up). Each run writes one small CSV per day and reads the tracked
    printers' lifetime page counters over SNMP.
  - Print Audit page: month view with totals per printer and per user, daily rows, an "unattributed pages" check,
    PCs reporting, CSV export, print. Several PCs: give them all the same shared folder and the pages merge.
  - THE PRINTER'S OWN COUNTER IS THE TRUSTED TOTAL. Logged pages are compared with it, never added to it.
    Unattributed = counter minus logged for the same period.

TROUBLESHOOTING
  "refused every EEPROM read over the network"
                           Not a bug. Many recent Epson models lock their counters over the network
                           (firmware) but allow them over USB. Nothing is written. Connect the printer
                           by USB cable, Scan again and use the card marked USB.
  "Engine not found"       engine\ewr.exe and engine\database.json must sit next to the exe.
  Windows SmartScreen      The exe is not code-signed. Choose More info > Run anyway (or sign it, see below).
  Antivirus blocks ewr.exe Add this folder to the exclusions.
  No network printer       Same network as the printer, SNMP enabled in its web settings, VPN/firewall off.
                           Try Network tools > Check by IP.
  Anything else            Logs page > tick "Engine output" > Save, and send that file.

DEPLOYING TO MANY PCS
  Copy the folder; nothing is installed and no admin rights are needed. For a fleet, code-sign
  EpsonResetterPro.exe with your certificate so SmartScreen/AV trust it. Verify files with SHA256SUMS.txt.

BUILD FROM SOURCE   (Linux/WSL with gcc, binutils, Python 3 + Pillow)
  python3 Source/tools/gen_ui.py && python3 Source/tools/build_win.py   -> Source/out/EpsonResetterPro.exe
  Full verification (Linux/WSL): sh Source/tools/verify.sh
  The verification script uses a cached Python environment for Pillow and Playwright, builds the native
  test host, runs SNMP/collector/host/reset/browser checks, and builds Source/out/EpsonResetterPro.exe.
  If Chromium reports missing Linux libraries: run playwright install-deps chromium in that environment.
  Windows executable smoke test (after building):
    powershell -NoProfile -ExecutionPolicy Bypass -File Source\tests\test_windows.ps1
  This runs in an isolated temporary folder with no engine and cannot contact a printer.
    powershell -NoProfile -ExecutionPolicy Bypass -File Source\tests\test_app_update.ps1
  The updater test stages isolated copies, checks integrity/path guards, and tests restart and rollback.
    (test_ui.py also needs: pip install playwright && playwright install chromium)
    The automated reset tests use a fake engine and fake SNMP agents. They do not establish real-printer
    compatibility. Test the finished Windows build with the printers you service before fleet deployment.
