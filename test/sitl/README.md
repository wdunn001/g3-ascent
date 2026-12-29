# The Ascent path in software

    test/sitl/run.sh                 # everything
    test/sitl/run.sh heat osd        # some of it
    test/sitl/run.sh crystal=3       # one that takes a number
    build/sitl/loop_test             # the scenarios' names

The programs of an Ascent Lite with fpvOS and of the goggles run against each other in one process, on a simulated clock, with a model of
the air between them. Nothing is transmitted: samples go from one array to another. A run is the same each time.

It needs gcc, git, perl, a checkout of tinkerglass (`TINKERGLASS=`, or `./tinkerglass`) and, the first time, access to the two repositories
of the air unit (`fetch.sh`). A simulated second takes 5 to 20 s at 20 MHz and more at 40. Output and both programs' logs: `build/sitl/out`.
`SITL_LOG=1` shows everything as it comes, `SITL_JOBS=` says how many scenarios run at a time.

## What is real

| Part | Code |
|---|---|
| The air unit's program | kestrel-air at a pinned commit: all of `src/` but the camera (`pipeline.c`, `image.c`), with its hisilicon board file, compiled as it is. Two changes: the size checks of the vendor's structures are off (64-bit), and one `__thread` buffer is a plain one |
| Its radio | Open8030 at a pinned commit, `profiles/ascent-lite.c`: all of it but the drivers of the bus, the flash and the registers' addresses. Its few RISC-V instructions are taken out |
| The goggles' receiver | `service/`: `fpvos_view join --session` with the arguments the session gives it, without a change |
| The bridge | `dsp/m7/ap_fpvos.c`: timing, replies, MAC, rate, width, orders, the choice of blocks. Its two copy loops in ARM code are written in C |

## What is a model

| Part | Model |
|---|---|
| The air (`chan.c`) | Loss, a gain for each antenna, one reflection, noise, carrier offset, lost bursts and replies. No Doppler, no moving echoes, no other transmitters |
| The air unit's transmitter and receiver (`phy_dl.c`, `phy_ul.c`) | Written from this repository's receiver and transmitter and from Open8030's registers. **An error that receiver and transmitter share does not show here**. How far off a carrier a real air unit still hears is not known: this one hears 70 kHz |
| The AR8030's registers, frame and interrupts (`air/radio.c`) | From Open8030's source. Its receive window, the baseband's defaults and what it does with a repeated block are inferred. So is that a header's own CRC reads as 0: if it does not, Open8030 drops nearly every request for its power |
| Bus, camera, encoder, IMU, flight controller, board (`air/`) | The encoder makes coded pictures of the right size, number of slices and timing, filled with noise. No picture is ever coded or decoded |
| The Sparrow2 (`gog/radio.c`) | Timer, sample rings, the L1C with its gain control and its transmitter with the checks and the limit on duty. From the bridge's source and `docs/` |
| The CEVA DSP (`gog/dsp.c`) | The C models that the host tests check the DSP's programs against. How long a job takes is a guess |
| The second M7 (CP) | Not there: `FPVOS_NO_CP_MRC` |
| libc (`posix.c`) | Threads, locks, clocks, files and devices on the simulated clock. The program's own work takes no time |
| The session (`gog/host.c`) | A loop that starts one receiver after the other by `fpvos_session.h`'s rules. `cmd_session()` itself, which forks, does not run |
| Decoder, panel, DJI's UI | A picture counts as shown when it is handed to the decoder; the UI's messages are checked as they are sent |

## What it cannot show

- Whether a real AR8030 and a real pair of goggles hear each other: levels, spectrum, spurs, the calibration of either, the radio chips' settling
  times, the antenna switches.
- That the DSP's machine code does what the C models do, or in time. That the L1C's program behaves as modelled.
- How much of the goggles' processors is left, and what DJI's own services do beside us.
- Decoding, colours, latency on the screen.
- Heat and power. The amplifier's temperature is a number here, and always measured. In the goggles nothing measures it yet, and the real L1C then refuses to transmit (`fpvos_l1c_temps_test`).
- Caddx's own radio firmware, which pairs at 2.5 MHz. Only Open8030 runs here.

## Licences

The air unit's sources are fetched, not kept here: kestrel-air is GPL-3.0 with an exception, Open8030 is MIT. The programs that this builds
contain them and are for running these checks, not for giving away. Everything in this directory is AGPL-3.0-or-later.
