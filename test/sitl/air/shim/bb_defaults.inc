/* The baseband's 704 start values come out of the vendor's firmware and are not ours to keep: here every register starts at 0, but for the
 * frame's three preparation times (100 us each), which Open8030's sources name. SPDX-License-Identifier: AGPL-3.0-or-later */
#define D1(n)   (uint8_t)((n) * 4), (uint8_t)((n) * 4 >> 8), 0, 0, (n) * 4 == 0x984 ? 0x9c : 0, 0, 0, 0,
#define D4(n)   D1(n) D1((n) + 1) D1((n) + 2) D1((n) + 3)
#define D16(n)  D4(n) D4((n) + 4) D4((n) + 8) D4((n) + 12)
#define D64(n)  D16(n) D16((n) + 16) D16((n) + 32) D16((n) + 48)
static const uint8_t defaults[704 * 8] = {
    D64(0) D64(64) D64(128) D64(192) D64(256) D64(320) D64(384) D64(448) D64(512) D64(576) D64(640)
};
