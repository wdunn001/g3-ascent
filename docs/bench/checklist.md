# Pass/fail checklist

Date ______  Commit (`~/g3-bench/kit/VERSIONS`) ______

## Record once

| Item | Value |
|---|---|
| Goggles firmware / build (must be 01.00.1600 / 38460) | |
| Ascent Lite hardware string (Companion) | |
| Stock version before flashing | |
| Image flashed, SHA-256 checked | |
| fpvOS version reported after flashing | |
| Antennas, fan, distance, room | |
| `REGION` used, and what `tx-safe audit` printed for it (`region=N cc=XX`) | |

## Steps

Stop at the first FAIL, run `07-collect.sh`, send the archive.

| # | Step | Pass when | Record | P/F |
|---|---|---|---|---|
| 1 | Flash | Companion says done; reports fpvOS 2026.12.beta1 | stock version, any error code, flash log | |
| 2 | Back to stock and again (recommended once) | Switch to stock starts stock; fpvOS installs again | | |
| 3 | `00`, `01` | "all there", "kit ready" | | |
| 4 | `02-install` | "installed"; stock menu back and usable | warnings in the plan | |
| 4a | `09-temps` | a result; `NOT MEASURED` is expected | the temperatures left, the result | |
| 5 | `03-audit` | `AUDIT COMPLETE: ALL PASS (errors=0)`, all five `[audit n/5]` PASS | temperatures, IRR and LO of audit 5 | |
| 6 | `04-receive` | `DRYRUN (RF OFF)`, `rhythm LOCKED`; no video; O4 radio "is back" | channel, strongest signal if it failed | |
| 7 | `05-pair` | `air unit XXXXXXXX took us` | seconds from button to "took us" | |
| 8 | `06-link` (5 MHz) | video on the panel; `errors=` small against `decoded=` | pictures received / decoded / errors | |
| 9 | `06-link` again, air unit untouched | links without pairing again | | |
| 10 | `WIDTH=auto:20` | video, no hunting between rates | `join: rate:` and `join: width:` lines, latency line | |
| 11 | `SECONDS_RUN=120` | picture for the whole run | `tx-safety final` temperatures and `duty_rej` (want 0) | |
| 12 | Air unit off and on during a run | note what happens (the run ends 5 s after the air unit is lost) | | |
| 13 | `08-rollback`, power cycle | stock menu, no FPVOS row, O4 works as before | | |

Only after 1 to 13 pass: the FPVOS row in Select Aircraft (it transmits). That is not covered here: with a
temporary install, run `02-install.sh` again and follow `docs/status.md`.

For each failure note what was on the panel, the time, and whether the goggles restarted by themselves.
