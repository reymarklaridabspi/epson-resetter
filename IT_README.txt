EPSON RESETTER PRO 1.2 - IT NOTES FOR PRINT AUDIT
=================================================

WHAT IT DOES
  1. Records who printed how many pages, per day, per printer, from the Windows print log.
  2. Reads each tracked network printer's own lifetime page counter once a day over SNMP.
  3. The Print Audit page shows daily and monthly totals per printer and per user, and compares the
     printer's counter with the logged pages ("unattributed pages").

TELL STAFF FIRST
  User names and page counts are recorded. Document names are never read or stored (the program
  skips that field of the log event). Staff must be told before the collector is installed. The
  Setup guide has a notice text you can copy, and the install button stays locked until you confirm
  that staff have been told. Copy of the wording:
    "Print activity is recorded on this computer: the date, the printer, your user name and the
     number of pages. Document names are NOT recorded. Each printer's own page counter is also read
     once a day. This is used for printing totals and to check that the printers' counters match
     what was printed."

THE ONE RULE FOR THE NUMBERS
  The printer's own counter is the trusted total. Logged pages are only compared with it, never added
  to it. "Unattributed" = counter total minus logged pages for the same period.
    positive = pages nobody logged (a PC without the collector, copies/prints from the printer panel, phones)
    negative = logs show more than the counter (a job logged on two PCs, cancelled jobs, a missed reading)
  Daily figures are approximate (readings are taken at different times of day). Use the monthly figure.

SETUP, PER PC THAT PRINTS (about 5 minutes)
  1. Put the whole EpsonResetterPro folder somewhere permanent (for example C:\EpsonResetterPro).
     The scheduled task points at EpsonResetterPro.exe in that folder. If you move it, install again.
  2. Open the program > Setup guide. Tell staff. Tick the confirmation box.
  3. Enter the printers whose counters should be read (one address per line; "Use printers found"
     fills them from a scan). Press "Check printers": reachable / answers SNMP / has a page counter.
  4. Press "Install / update collector". Windows asks for administrator permission. This:
       - enables Microsoft-Windows-PrintService/Operational and sets it to 50 MB (oldest events overwritten)
       - creates task "EpsonResetterPro Print Collector": daily 23:55, SYSTEM
       - creates task "EpsonResetterPro Print Collector (startup)": at start-up, catches up if the PC was off
       - runs one collection immediately
  5. The "This PC" checks should all show PASS.
  Only PCs that actually spool print jobs need the collector: every PC that prints directly to a
  printer, and any PC that shares a printer to others.

FILES
  C:\ProgramData\EpsonResetterPro\collector.conf      settings the SYSTEM task uses
  C:\ProgramData\EpsonResetterPro\collector.log       what each run did (no document names)
  C:\ProgramData\EpsonResetterPro\status.txt          last run, one line
  C:\ProgramData\EpsonResetterPro\audit\printlog_<PC>_<date>.csv   date,pc,queue,port,user,jobs,pages
  C:\ProgramData\EpsonResetterPro\audit\counters_<PC>_<date>.csv   date,time,ip,model,serial,counter
  Remove the collector: Setup guide > Remove collector (files are kept). Delete the audit folder to erase data.

PRINTERS
  SNMP v1 must be on (UDP 161) with a read community (default "public"; change it under Printers >
  SNMP settings). Across a router (for example from the 172.16.x hotspot to 10.10.x.x or 172.40.1.x)
  allow UDP 161 from the PC to the printers and the replies back, and TCP 9100/631/80 if you want the
  "reachable" check to pass. The collector reads the counter OID 1.3.6.1.2.1.43.10.2.1.4.1.1
  (prtMarkerLifeCount). A printer that answers SNMP but not this OID shows "gives no page counter".

SEVERAL PCs
  Set the same shared folder on every PC (Setup guide, step 4). Each PC copies its daily files there;
  Print Audit merges local and shared files (one file per PC per day, never added twice).
  - Domain: the SYSTEM task writes to the share as the computer account (DOMAIN\PCNAME$). Give those
    accounts write access, or one group that contains them.
  - Workgroup: SYSTEM has no network credentials. Use "Publish now" on the Print Audit page (it copies
    with the logged-in user's permissions), or run it from time to time.
  Every PC that prints needs the collector, or its pages show up as "unattributed".

SHARED PRINTERS (known uncertainty)
  A job sent to a printer shared by another PC can be logged on both PCs. By default the audit ignores
  logged jobs whose port begins with two backslashes (a forwarded job) so it is not counted twice.
  Check the "unattributed" column for a few days: if it is strongly negative, jobs are counted twice;
  if strongly positive and the other PC has no collector, turn the option off (Print Audit > Print queues).

COMMAND LINE (used by the tasks; also usable by hand, elevated)
  EpsonResetterPro.exe --collect [--days N]      read the last N days (default 3) and write the daily files
  EpsonResetterPro.exe --remove-collector        delete both scheduled tasks
