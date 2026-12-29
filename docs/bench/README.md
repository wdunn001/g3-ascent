# Bench test: Ascent Lite with Goggles 3 (firmware 01.00.1600)

Order: [flash the air unit](flashing.md), then the scripts below, filling in the [checklist](checklist.md).
Run everything from a clone of this repository on the Linux laptop. Each script says what it will do and asks
before it installs or transmits; `--dry-run` prints without doing anything. Nothing is compiled on the laptop.

These scripts have been run against stand-ins for adb and tg only, never against goggles.

## Rules

- **The procedure ends at `04-receive.sh` for now.** Nothing measures the transmitter's temperatures, so the mod refuses to transmit
  ([why](../tx_power_and_cal.md#3-thermal-protection--duty-cycle-guard)): `03-audit.sh` fails at 1/5, 4/5 and 5/5, and `05-pair.sh` and `06-link.sh` do not start. Do not use an
  earlier build to get around it. `09-temps.sh` checks the finding on your goggles without transmitting.
- Do not update the goggles to 01.00.1700. There is no known way to reflash a Goggles 3.
- **Never choose FPVOS in Select Aircraft, or "fpvOS" (channels) or "Pair fpvOS" under Mods, during this
  procedure.** The menu starts `fpvos_view session`, which always passes `--live-tx`
  (`child_start()` in `service/fpvos_session.c`), so it transmits. Receive only is possible from the command
  line alone: `fpvos_view join` without `--live-tx`, which is what `04-receive.sh` runs.
- Antennas on every port and a fan on the air unit before power. Check what you may transmit where you are.
  The mod's channels are CH 23/24/25/15 (5740/5770/5805/5839 MHz), and it asks for +12.5 dBm by default.
- Props off. No armed O4 aircraft nearby.

## What the laptop needs

`git`, `openssh`, `rsync`, Node 24 or newer, `adb` (`android-tools`), membership in `dialout`, a udev rule for
USB id `2ca3`, Chromium for flashing. SSH access to the lab host and the `forgejo-mz` alias.

```sh
sudo dnf install git openssh-clients rsync nodejs24 nodejs24-bin android-tools chromium
```

Fedora 44's default `node` may be 22; the scripts use `node-24` if it is there.

## Procedure

```sh
cd docs/bench/scripts
./00-check-laptop.sh        # says what is missing
./01-build-kit.sh           # builds on the lab host, fetches into ~/g3-bench/kit
```

Goggles on, USB to the laptop.

```sh
./02-install.sh             # asks before enabling ADB, before previewing, before installing
./09-temps.sh               # does anything measure the temperatures? transmits nothing
./03-audit.sh               # tx-safe audit, power amplifier off; must say ALL PASS
```

Air unit flashed with fpvOS, antennas on, fan on, powered, 1 to 2 m away.

```sh
./04-receive.sh             # receive only: expect "DRYRUN (RF OFF)", "rhythm LOCKED", no video
CHANNEL=23 ./04-receive.sh  # if nothing is heard on 15, try 23, 24, 25
```

Power cycle the air unit, leave it in its normal mode. Then:

```sh
./05-pair.sh                # TRANSMITS. When "rhythm LOCKED, ... pairing" appears, hold the air unit's
                            # bind button until its LED turns red
./06-link.sh                # TRANSMITS. 20 s at 5 MHz; video should be on the panel
WIDTH=auto:20 ./06-link.sh  # as the menu would, up to 20 MHz
SECONDS_RUN=120 ./06-link.sh
./07-collect.sh             # one archive in ~/g3-bench, also after any failure
./08-rollback.sh            # stock radio firmware, temporary install ended; then power cycle
```

The air unit must already be powered when `05-pair.sh` starts: the run looks for it for some seconds only.
If it prints `air unit is in 2.5 MHz BIND MODE`, the button was pressed before the run had locked: power cycle
the air unit and start again.

Run `07-collect.sh` **before** restarting the goggles when something failed.

## What the install changes

`02-install.sh` installs tinkerglass 0.5.0 (commit `eb2565f9`) and this mod into RAM
(`tg mod apply --temporary`); a restart removes them. Not undone by a restart: ADB was enabled if it was off
(a DUML command, as `tg adb` does), an empty mount point directory on `/vendor` and files under
`/data/tinkerglass` may remain (tinkerglass `docs/safety.md`), and the pair file. SELinux is permissive and
the radio runs the mod's firmware only until a restart. `./08-rollback.sh --uninstall` runs `tg uninstall`,
which also removes a permanent tinkerglass you had before, so use it only if you had none.

## Not known

- Whether an unpaired Ascent Lite on fpvOS is heard on CH 15 by the receive-only run. The mod was tried with a
  BETAFPV P1 only. The lock is made from the air unit's bursts, so it is expected.
- Whether the pairing, rate control and video work with the Lite's kestrel-air.
- Whether `pkill` on the goggles stops a run on Ctrl-C. Every run is bounded by `SECONDS_RUN` anyway.
