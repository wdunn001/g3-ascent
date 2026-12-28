# Ascent Lite against the P1

The receiver has only been run with a BETAFPV P1 (fpvOS, kestrel-air). This lists where a Caddx Ascent Lite on fpvOS differs, from
reading the air unit's source against ours. **Nothing here has been run with an Ascent Lite.** "Tested" means a host test.

Read: this tree at ec09536, fpvOS 57a0ec5, kestrel-air a2bbeb6 (fpvOS pins 248da6ef), Open8030 c57b7bb (as fpvOS pins it).
`ka/` is kestrel-air's `src/`, `o8/` Open8030's. The Lite must run fpvOS: with stock's air app a picture has too many errors
(fpvOS `docs/HARDWARE.md`).

## Fixed here

| What | Lite | P1 | Evidence | Fix | Test |
|---|---|---|---|---|---|
| Camera IMU in the video | After each picture's last slice, in the same record, H.265 suffix SEI units (type 40) with its samples, about 155 kbit/s | None: its camera has no IMU | `ka/video/video.c` (`imu_sei`), `ka/imu/imu.c`; the Lite's launcher starts `kestrel-air --imu` | Type 40 is left out of what DJI's decoder gets, as fpvOS's receiver does. Whether that decoder would have minded is not known | `ar8030_codecs_test`: the same picture, byte count for byte count, with and without |
| Camera off for heat | From 95 C, disarmed, always: camera off, on again below 87 C | Only if the unit has the script to unload its drivers | `ka/app/thermal.h`, `ka/ground/reports.c` (`send_period`, byte 29 bit 3), both `platform_camera_can_power_off` | The bit is read. We no longer ask for the camera to start anew meanwhile, and the goggles say "Air unit hot (95 C): camera off to cool" | `ar8030_codecs_test`, `fpvos_air_test` |
| Radio firmware | Open8030 by default, but Caddx's when `open8030/always` is removed; it then says `radiofw=stock` | Open8030 | fpvOS `board/ascent-lite/.../start.sh`; `ka/ground/reports.c`: a goggle keeps such a radio at 20 MHz | 20 MHz at most then, whatever the setting | `ar8030_codecs_test`, `fpvos_width_test` |
| Power in the message | Takes "up to 200" or "up to 500 mW" from another receiver, says so, and sends 19 dBm | Sends 23 dBm | `ka/radio/power_levels.h`, `ka/unit/model.c` (`model_max_dbm`) | The message names what the model can send. What is asked for has not changed | `fpvos_air_test` |
| Samples kept "at full power" (bench) | 19 dBm never passed the 20 dBm mark, so all counted as low power | Passes it | `fpvos_peek`, `join_air()` | The mark is 3 dB under the most of a model that has 20 dBm or less | `fpvos_air_test` |

One more was found on the way and concerns every air unit, the P1 too:

- **OSD screens longer than one message were lost.** The length of an MSP message counts its type byte (`ka/ground/frame.c`), and we read one byte
  too many. That put a 0 between the pieces, and the checksum failed. kestrel-air sends 172 bytes at most in one. Found and fixed first by
  apoorv1in (5ac427f in his fork, AGPL-3.0). `fpvos_osd_test` has a screen of 18 rows. Two older tests built the message with the length
  one short; they now build it as the air unit does.

## The same, or already right

| What | Finding |
|---|---|
| Name | The Lite says `model=Ascent Lite`, the Lite+ `Ascent Lite+` (`ka/unit/model.c`). `fpvos_air_can()` looks for the longer one first. A unit whose board type cannot be read calls itself a Lite, a Lite+ too: it is then held to 19 dBm, which is the safe way round |
| Power list | 25 and up to 100 mW. The modem asks for 19 dBm at most once the model is known (`fpvos_air_most()`). Before that it may ask for the setting's level; the unit itself stops at 19 |
| Automatic power | Works between 16 and 19 dBm only, so a Lite close to the goggles is turned down by 3 dB at most (P1: 7). The goggles' own gain has to do the rest |
| Heat in flight | The cap at 20 dBm from 95 C never bites on a Lite. Radio off at 100 C (disarmed), restart at 110 C. The link is then lost and comes back by itself below 92 C |
| Video modes | It sends no `modes=`, which counts as the usual four and 864p at 120. Its `4x3=` and `50fps=` have rows in `fpvos_video.h`. No 720p90, 1080p120, 864p144 |
| 720p at "120" | Runs at 100 a second while its record header goes on saying 120. Both count as the mode asked for |
| Strips | It has none and says nothing of them. "Strips 2" then falls back to whole pictures once its first info is here (every 2 s), after 5 s without one: the first picture can come that much later than a P1's |
| Slices | Four a picture up to 60 a second, two above. `ar8030_stream.c` puts any number together |
| Refresh | Rolling intra refresh. A keyframe only when asked for, with its parameter sets. As the P1 |
| Camera settings | All, Scene, Focus and Lock included, listed in `cam_ctrl=`. The P1 has fewer |
| Pairing | The same exchange, always on CH 15 (5839 MHz) |
| Frame on the air | One antenna, 5 MHz to start with, as the P1. Open8030 refuses a Lite configuration of another shape |
| Power calibration | On the unit: `/usrdata/mp_cfg.json` or `/factory/user_cfg.json` (P1: `/factory/ar8030_pwr.json`, without it 14 dBm). Nothing for a receiver to do |
| Info message | 1024 bytes at most, we take 1152 |

The forks: earlynerd's has nothing for an Ascent. apoorv1in's reads the board number and the camera's IMU (for a HUD that leans with the
aircraft), has the OSD fix above and reads the heat bit, but says that only the P1 has been tried. His higher threshold of the receive gain
(8c6cba3) was not taken over: it is not specific to the Lite and wants a measurement.

## For the bench

Load or antennas on the air unit before power, and a fan on it: a Lite without air gets to 95 C. Power at 25 mW, low power on.

1. **Which channel it starts on.** Its radio settings are Caddx's own file on the unit, which we do not have. fpvOS gives the P1 5805 MHz to start
   on; the Lite may start elsewhere, also outside the four channels we offer, or hop. If it does not appear after pairing: read
   `init_chan`, `channel.mode` and the list in its `bb_config_sky.json`, and compare the list with ours: we count on 5839 MHz being number 15.
2. **What it says of itself.** Keep the log line of its info: `model`, `board`, `radiofw`, `4x3`, `camlock`, `cam_ctrl`. A `board` of 482 is a Lite.
3. **DJI's decoder with its pictures.** 1080p60 (four slices), then 100 a second (two), full-range BT.601 colour, prefix SEI (type 39) before a
   refresh's first slice, which we pass on. Look for errors, a colour cast, and how long the first picture takes.
4. **Measured power.** The TSSI was compared with a meter on a P1 only (0.75 dB off at 19 dBm). On the Lite it is not known, and the modem goes by it.
5. **Signal.** 4 dB less than a P1 at the most. The steps for rate and width go by what arrives, so no threshold was changed.
6. **Heat.** Let it reach 95 C on the bench, disarmed: the message should come, "camera off" in the log, no request for a new start, and
   the picture back below 87 C. At 100 C the link ends; see that the session finds it again.
7. **OSD** with a flight controller and more than about 170 bytes on the screen.
8. **Caddx's radio firmware** (`open8030/always` removed): only if wanted. Rate, automatic power and the 20 MHz limit are untried there.
