# fpvOS on a Caddx Ascent Lite

Checked on 2026-12-28 against gehee/fpvOS `57a0ec5`, gehee/fpvOS_companion `2f95f4f`, gehee/fpvOS_recovery
`1709fc1`, the published release files, and fpvOS issue 32. "Upstream says" means their documents or code say
it and nobody here has tried it. **Unverified** marks what could not be checked.

Nobody has published a run of this goggle mod with any Ascent air unit. Flashing the Lite is well trodden
upstream (their rating "4 Proven"); the goggle side with a Lite is new ground.

## Before you start

- Antennas on every port and a fan on the unit **before** it gets power. It transmits whenever it is powered,
  on stock and on fpvOS.
- Nothing backs up the stock firmware to your computer. Stock is kept on the unit's other flash bank.
- **There is no recovery tool for the Ascent Lite.** fpvOS Recovery covers the SteadyDigital and BETAFPV P1
  units only, and runs on macOS and Windows. A unit left dead by an interrupted flash has no documented way
  back.

## The file

From release **2026.12.beta1** (tag `2026.12.beta1`, published 2026-12-24):
<https://github.com/gehee/fpvOS/releases/tag/2026.12.beta1>

| File | SHA-256 |
|---|---|
| `Ascent_H_Sky_18_21_10.img` (17,085,345 bytes) | `b4990cbd1b00b04420f7872ec27b834c377f7e3cfe960b19d4ceaaf497d71e16` |
| `SHA256SUMS` | lists the same value |

```sh
mkdir -p ~/g3-bench/fpvos && cd ~/g3-bench/fpvos
gh release download 2026.12.beta1 -R gehee/fpvOS -p Ascent_H_Sky_18_21_10.img -p SHA256SUMS   # or download in the browser
sha256sum -c --ignore-missing SHA256SUMS
```

Keep the file name. Upstream's install guide links `releases/latest`; every release is marked pre-release, so
that link only shows the release list. Do not take the `.fwu` or `.img.xz` files: they are for other devices.

The downloaded image was checked here: the SHA-256 matches, its header says H_Sky 18.21.10, its CRC is
right, and it contains `open8030.img`. The Lite build ships Open8030 as the radio firmware
(`BR2_PACKAGE_OPEN8030_AIR_DEFAULT=y`), which is the radio protocol the goggle mod speaks.

**The Companion's "Install fpvOS" button installs a different build.** Since 2026-12-28 the live page offers
2026.12.beta2 from a gist (sha256 `9e7f11b37564adfd822b8aee5b95fb1be0ee0702e4f87c86e9540e76661898d5`), before it
is a release. To get beta1, drop the file on the page yourself (step 5). Difference that matters: beta1's own
updater writes over the stock bank when you later update fpvOS with it; beta2's keeps stock. The Companion
refuses such an update and asks you to switch to stock first. The first install from stock is not affected.

## The companion tool on Fedora

It is a web page, <https://gehee.github.io/fpvOS_companion/#flasher>, and needs Web Serial: Chrome or Chromium.
Upstream says not Firefox. Upstream has flashed a Lite from stock 18.21.10 on Linux (2026-11-23).
A desktop build (AppImage, .deb) is also published in that repository's releases; it was not looked at here.

```sh
sudo dnf install chromium
sudo usermod -aG dialout $USER     # then log out and in
```

**Unverified:** a Flatpak browser may not see `/dev/ttyACM*`, so use the Fedora package. If Connect fails
right after plugging in, ModemManager may be holding the port (`sudo systemctl stop ModemManager`).

## Steps

1. Antennas and fan on. Connect the unit by USB. **Unverified** whether USB alone powers the Lite well enough
   for a flash; power it the way you normally do for the Caddx PC tool, and do not let the power drop.
2. Close any serial terminal and the Caddx tool.
3. Open the Companion, click **Connect**, pick the port (USB id `1d76:0101`).
4. **Write down the stock version** it shows (`Ascent_H_Sky_18_21_XX`) and hardware string. Then use this table.

   | Stock version | What to do |
   |---|---|
   | 18.21.10 | Go on. Upstream tried it on Linux. |
   | 17.5.3 | Go on. Upstream says it works; not tried by them on a recorded host. |
   | 18.21.17 | Go on. The page sends the image under the name `..._18_21_17.img` by itself (`airUploadName`, since 2026-12-15). Confirm the log says so. |
   | 18.21.18 | **Stop.** The page does not handle it. See below. |
   | anything else | Upstream does not list it. Stop and ask. |

5. Open **More options**, drop `Ascent_H_Sky_18_21_10.img` on the page, read the checks. Stop on any error.
6. Click **Flash this file**. The unit restarts twice. Do not unplug until the page says it is done.
7. Press **Connect** again and check it reports fpvOS 2026.12.beta1. Keep the page's log (Diagnostics >
   Save a report).

## Error -6 ("version number is too low")

The stock updater compares the version **in the file name** with its own and refuses a lower one. It refuses
at `install: 0%`, before anything is written (fpvOS issue 32, from disassembly of the stock updater by a
contributor; the Caddx PC tool gives the same error). Power cycle the unit and it starts normally.

- **18.21.17:** handled by the Companion, as above. One contributor verified on a Lite that the image goes on
  under the `_17` name.
- **18.21.18:** not handled (`STOCK_ALLOW` in `devices/ascent-air.js` is `18.21.10` and `18.21.17`), and
  renaming the file does not help because the page builds the name from the image header. One user report
  (issue 32, a Lite+, not confirmed by anyone else): with the **Caddx PC tool** (Windows), flash Caddx's
  18.21.10 renamed to `Ascent_H_Sky_18_21_19.img`, then install fpvOS with the Companion. That writes stock
  twice on your unit on one person's word. **Unverified**, and there is no verified way from Linux.

## Back to stock

- Companion > Connect > **Tools > Switch to stock**. The unit restarts into the stock firmware on the other bank.
  Installing fpvOS from the Companion brings fpvOS back.
- If it says it holds no stock: flash Caddx's own Ascent air unit update on the same page (drop their `.zip`).
  Get it from Caddx; **unverified** which download and version they currently publish. Error -6 applies here
  too if the file is older than what is on the unit.
- With SSH on fpvOS, `touch /usrdata/fpv/air/disable` starts the stock app from the next boot without flashing
  (upstream says).

## What can go wrong

| Symptom | Meaning, and what to do |
|---|---|
| No port, or Connect fails | `dialout` group, another cable, something else holding the port |
| Page rejects the file | renamed, truncated or wrong file: download again, check the SHA-256 |
| status -6 at 0% | version check, nothing written: power cycle, see above |
| Flash stops half way | keep it powered; if the page can still connect, flash again. If the unit no longer shows up: no recovery tool exists; ask on upstream's Discord |
| "went away at NN%" | it may still be writing: leave it powered 10 minutes, then replug and Connect |
| Unit left in update mode | power cycle it |
| Gets very hot | fan. fpvOS turns camera and then radio off when overheated on the bench |

## Air unit log (fpvOS only)

In the Companion, **Diagnostics** saves the unit's logs into a zip. Upstream also offers SSH at `192.168.2.1`
(`root`/`root`) after switching the USB link to network mode; the log is `/tmp/air.log`.
