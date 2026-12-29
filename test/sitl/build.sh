#!/usr/bin/env bash
# Builds the loop's programs into build/sitl. SITL_SRC: where fetch.sh put the air unit's sources. TINKERGLASS: that checkout.
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
OUT=${SITL_OUT:-build/sitl}
SRC=$(cd "${SITL_SRC:-build/sitl/src}" && pwd)
TG=${TINKERGLASS:-tinkerglass}
mkdir -p "$OUT/o"
OUT=$(cd "$OUT" && pwd)
JOBS=${SITL_JOBS:-4}
CC=${CC:-gcc}
BASE=(-g -O2 -fno-common -fno-pie -D_GNU_SOURCE)
WARN=(-Wall -Wextra)

# one object: cc_to <object> <source> <flags>; they run side by side, a failure of any is noticed in done_cc
PIDS=()
cc_to() {
    local o="$OUT/o/$1" c=$2; shift 2
    mkdir -p "$(dirname "$o")"
    "$CC" "${BASE[@]}" -c "$c" -o "$o" "$@" &
    PIDS+=($!)
    if [ ${#PIDS[@]} -ge "$JOBS" ]; then wait "${PIDS[0]}"; PIDS=("${PIDS[@]:1}"); fi
}
done_cc() { for p in "${PIDS[@]}"; do wait "$p"; done; PIDS=(); }

MOD=(-std=c11 -Iinclude -Igen -Itest/sitl)

# ---- the loop itself ----
for f in sim phy_dl phy_ul chan posix; do cc_to "$f.o" "test/sitl/$f.c" "${MOD[@]}" "${WARN[@]}" -O3; done
LIB=(ar8030_burst ar8030_rx_wide ar8030_dsp_rx ar8030_ldpc fpvos_reply open8030_mac ar8030_osd open8030_dev ar8030_tx)
for f in "${LIB[@]}"; do cc_to "lib/$f.o" "service/$f.c" "${MOD[@]}"; done
done_cc
L=("${LIB[@]/#/$OUT/o/lib/}"); L=("${L[@]/%/.o}")
"$CC" "${BASE[@]}" -no-pie "${MOD[@]}" "${WARN[@]}" test/sitl/phy_test.c service/fpvos_rx.c service/ar8030_stream.c "$OUT"/o/{phy_dl,phy_ul,chan,sim}.o "${L[@]}" -lm -o "$OUT/phy_test"

# ---- the air unit's radio: Open8030, all of it but its drivers for the bus and the flash ----
O8=$SRC/Open8030
AIR=(-std=gnu11 -DAR_RF_SIMULATED -DAR_ROLE_AP -DAR_BOOT_EMBEDDED -DCONFIG_SOC_AR8030_BRINGUP -Itest/sitl/air/shim -I"$O8/include" -I"$O8/bootstrap" -I"$O8" -Wno-int-to-pointer-cast -Wno-unused-function)
# main.c's few RISC-V instructions (caches, fault registers, three words tried out on the chip) have nothing to do here
perl -0pe 's/register uint32_t value __asm__\("\w+"\)/uint32_t value/g; s/__asm__ volatile\(.*?\);/(void)0;/gs' "$O8/src/main.c" > "$OUT/o/open8030_main.c"
cc_to air/main.o "$OUT/o/open8030_main.c" "${AIR[@]}" -Dmain=sitl_radio_main -Wno-maybe-uninitialized
cc_to air/rf.o test/sitl/air/fw_rf.c "${AIR[@]}"
cc_to air/profile.o "$O8/profiles/ascent-lite.c" "${AIR[@]}"
AO=(ap ap_hop pwr_auto dev_width frame_stamp mac dev binding dev_tx dev_mcs tx_mcs interleaver tx_irq fch_monitor channel_monitor power
    power_control ap_time command scan scan_scores tune phy_control phy_receive socket_rx boot config json power_config sfdp flash frame dispatch event telemetry flash_spi data_event data_framing)
for f in "${AO[@]}"; do cc_to "air/$f.o" "$O8/src/$f.c" "${AIR[@]}"; done
cc_to air/radio.o test/sitl/air/radio.c "${AIR[@]}" "${MOD[@]}" "${WARN[@]}" -std=gnu11
done_cc
AX=(main rf profile radio "${AO[@]}"); AX=("${AX[@]/#/$OUT/o/air/}"); AX=("${AX[@]/%/.o}")

# Each side by itself: only the names that the others need stay visible, and its data has sections of its own, so that it can be put back
# to how it was when the program began
side() { # name, what stays visible, objects...
    local name=$1 keep=$2; shift 2
    ld -r -o "$OUT/o/$name.all.o" "$@"
    local args=(--rename-section .data="${name}_data" --rename-section .bss="${name}_bss")
    for k in $keep; do args+=(--keep-global-symbol="$k"); done
    for r in ${SIDE_RENAME:-}; do args+=(--redefine-sym "$r"); done
    objcopy "${args[@]}" "$OUT/o/$name.all.o" "$OUT/o/$name.o"
}
side air_radio "air_radio_start air_radio_off air_radio_send air_radio_hear air_radio_ppm air_radio_write air_radio_read air_radio_told air_radio_backlog air_radio_look" "${AX[@]}"

CORE=("$OUT"/o/sim.o "$OUT"/o/phy_dl.o "$OUT"/o/phy_ul.o)
"$CC" "${BASE[@]}" -no-pie "${MOD[@]}" "${WARN[@]}" test/sitl/radio_test.c "${CORE[@]}" "$OUT/o/air_radio.o" "${L[@]}" -lm -o "$OUT/radio_test"

# ---- the goggles' radio: the bridge's firmware, with its two copy loops in ARM code written in C ----
perl -0pe 's/__asm__ volatile\(\s*"1:.*?\);/BODY/s; s/BODY/for (; dst < end; dst += 4u, src += 8u) REG32(dst) = REG32(src);/; s/__asm__ volatile\(\s*"1:.*?\);/for (; src_addr < end; src_addr += 4u, dst_addr += 4u) REG32(dst_addr) = REG32(src_addr);/s;
    s/"\.\.\/\.\.\/(include|gen)\//"/g; s/\bint main\(void\)/int gog_bridge_main(void)/' dsp/m7/ap_fpvos.c > "$OUT/o/ap_fpvos.c"
GOG=(-Itest/sitl/gog/shim "${MOD[@]}" -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast)
cc_to gog/ap_fpvos.o "$OUT/o/ap_fpvos.c" "${GOG[@]}"
for f in radio usb host; do cc_to "gog/$f.o" "test/sitl/gog/$f.c" "${GOG[@]}" "${WARN[@]}" -I"$TG/device/sdk" -O3; done
cc_to gog/dsp.o test/sitl/gog/dsp.c "${GOG[@]}" "${WARN[@]}" -O3
# ---- the goggles' Linux: fpvos_view's receiver ----
HOST=(fpvos_join fpvos_join_parse fpvos_join_reader fpvos_rx s2_loader fpvos_session fpvos_view fpvos_osd_link fpvos_tx_cal fpvos_cmd_txcal ar8030_stream)
for f in "${HOST[@]}"; do
    # (gog/host.c has the two that go to the boot loader of the real thing)
    cc_to "host/$f.o" "service/$f.c" "${GOG[@]}" -I"$TG/device/sdk" -D__ANDROID__=1 $([ $f = s2_loader ] && echo -Ds2_radio_load_volatile=real_load -Ds2_radio_stock=real_stock)
done
# ---- the air unit's Linux: kestrel-air, all of it but its camera, which camera.c is in place of ----
KA=$SRC/kestrel-air
# (_Static_assert: the vendor's structures, whose sizes are those of a 32-bit machine. __thread: a thread here is not one of libc's)
AH=(-std=gnu11 -w -D'_Static_assert(...)=' -DKA_VERSION='"sitl"' -Itest/sitl/air/ka -I"$KA/src" -I"$KA/protocol")
KO=()
for f in $(cd "$KA/src" && ls main.c */*.c backends/hisilicon/platform.c); do
    case $f in camera/pipeline.c | camera/image.c) continue ;; esac
    c=$KA/src/$f
    if [ "$f" = radio/client.c ]; then sed 's/static __thread //' "$c" > "$OUT/o/ka_client.c"; c=$OUT/o/ka_client.c; fi
    cc_to "ka/${f//\//_}.o" "$c" "${AH[@]}"
    KO+=("$OUT/o/ka/${f//\//_}.o")
done
cc_to ka/sitl_camera.o test/sitl/air/camera.c "${AH[@]}" -O3
cc_to ka/sitl_bus.o test/sitl/air/bus.c "${MOD[@]}" "${WARN[@]}" -Itest/sitl/air/ka
cc_to air_unit.o test/sitl/air/unit.c "${MOD[@]}" "${WARN[@]}"
KO+=("$OUT"/o/ka/sitl_{camera,bus}.o)
done_cc
side gog_bridge gog_bridge_main "$OUT/o/gog/ap_fpvos.o"
# What posix.c has in place of libc's
SH=(open close fopen fclose access stat unlink remove mkdir rename readlink opendir ioctl poll printf puts putchar perror clock_gettime time gettimeofday
    usleep sleep nanosleep clock_nanosleep pthread_create pthread_join pthread_detach pthread_self pthread_setname_np pthread_setschedparam pthread_sigmask
    pthread_mutex_init pthread_mutex_destroy pthread_mutex_lock pthread_mutex_trylock pthread_mutex_unlock pthread_cond_init pthread_cond_destroy
    pthread_cond_signal pthread_cond_broadcast pthread_cond_wait pthread_cond_timedwait sched_setscheduler setpriority sched_setaffinity
    getenv exit fork system waitpid signal sigaction read write lstat mkstemp select prctl syscall dlsym socket sendto)
SHR="kill=sh_kill_ _exit=sh__exit"; for f in "${SH[@]}"; do SHR+=" $f=sh_$f"; done
HO=("${HOST[@]/#/$OUT/o/host/}"); HO=("${HO[@]/%/.o}")
SIDE_RENAME="$SHR stdout=sh_goggle_out stderr=sh_goggle_err main=fpvos_view_main g_stop=gog_g_stop" side gog_host "fpvos_view_main fpvos_radio_claim gog_g_stop" "${HO[@]}" "${L[@]}"
SIDE_RENAME="$SHR stdout=sh_air_out stderr=sh_air_err main=kestrel_air_main mmap=air_mmap munmap=air_munmap" \
    side air_host "kestrel_air_main cam_ready bus_lost" "${KO[@]}"

ALL=("${CORE[@]}" "$OUT"/o/chan.o "$OUT"/o/posix.o "$OUT"/o/gog/{radio,usb,host,dsp}.o "$OUT"/o/{gog_bridge,gog_host,air_radio,air_host,air_unit}.o)
"$CC" "${BASE[@]}" -no-pie "${MOD[@]}" "${WARN[@]}" test/sitl/loop_test.c "${ALL[@]}" "${L[@]}" -lm -o "$OUT/loop_test"
