#!/usr/bin/env bash
# lane/a-test-osdlink host tests — run from repo root (cc only).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

OSD_CC=(cc -std=c11 -Wall -Wextra -Werror -Iinclude -Igen)
OSD_OBJ=(service/fpvos_osd_link.c -lpthread)
OSD_TIMEOUT=(timeout "${OSD_TEST_DEADLINE_SEC:-120}")

"${OSD_CC[@]}" test/fpvos_osd_link_wire_test.c "${OSD_OBJ[@]}" -o /tmp/fpvos_osd_link_wire_test
"${OSD_TIMEOUT[@]}" /tmp/fpvos_osd_link_wire_test

"${OSD_CC[@]}" test/fpvos_osd_link_session_test.c "${OSD_OBJ[@]}" -o /tmp/fpvos_osd_link_session_test
"${OSD_TIMEOUT[@]}" /tmp/fpvos_osd_link_session_test

"${OSD_CC[@]}" test/fpvos_osd_link_boundary_test.c "${OSD_OBJ[@]}" -o /tmp/fpvos_osd_link_boundary_test
"${OSD_TIMEOUT[@]}" /tmp/fpvos_osd_link_boundary_test

"${OSD_CC[@]}" test/fpvos_osd_link_disconnect_test.c "${OSD_OBJ[@]}" -o /tmp/fpvos_osd_link_disconnect_test
"${OSD_TIMEOUT[@]}" /tmp/fpvos_osd_link_disconnect_test

# --wrap needs a GNU-style linker, as test/lane-a-leaks.sh does
"${OSD_CC[@]}" test/fpvos_osd_link_close_guard_test.c "${OSD_OBJ[@]}" \
  -Wl,--wrap=pthread_mutex_init -Wl,--wrap=pthread_mutex_lock -Wl,--wrap=pthread_mutex_destroy \
  -Wl,--wrap=socket -o /tmp/fpvos_osd_link_close_guard_test
"${OSD_TIMEOUT[@]}" /tmp/fpvos_osd_link_close_guard_test

"${OSD_CC[@]}" test/fpvos_osd_link_fault_test.c "${OSD_OBJ[@]}" \
  -Wl,--wrap=sendto -Wl,--wrap=clock_gettime -o /tmp/fpvos_osd_link_fault_test
"${OSD_TIMEOUT[@]}" /tmp/fpvos_osd_link_fault_test