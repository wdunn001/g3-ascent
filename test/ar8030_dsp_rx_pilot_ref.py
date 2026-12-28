#!/usr/bin/env python3
"""Independent AR8030 5 MHz pilot comb checks (no numpy)."""

AR8030_WIDE_PILOTS = 24
AR8030_WIDE_DATA_TONES = 384
AR8030_DL_DATA_SYMBOLS = 24
AR8030_TONES_5M = 432


def tone_5m(i: int) -> int:
    return (i - 216) if i < 216 else (i - 215)


def gen_pilots_signs_only():
    seq = [0, 1, 0, 1, 1, 0, 1, 1, 1, 1, 0]
    for n in range(11, 2047):
        seq.append(seq[n - 2] ^ seq[n - 3] ^ seq[n - 10] ^ seq[n - 11])
    pilots = []
    signs = []
    data = []
    for s in range(AR8030_DL_DATA_SYMBOLS):
        j = s + 2
        p = j // 2
        if (j & 1) == 0:
            phi = 1903 + (1364 * p) // 3
            parity = 1 if (p % 3 != 2) else 0
        else:
            phi = 1903 + (1364 * (p - 1)) // 3 - (1 if (p % 3 == 1) else 0)
            parity = 1 if (p % 3 == 2) else 0
        want9 = (8 + 3 * p) % 9
        m = 0
        np = 0
        nd = 0
        for t in range(-216, 217):
            if t == 0:
                continue
            idx = (t + 216) if t < 0 else (t + 215)
            tmod9 = ((t % 9) + 9) % 9
            if tmod9 == want9:
                if (t & 1) == parity and np < AR8030_WIDE_PILOTS:
                    pilots.append(idx)
                    signs.append(1 if seq[(phi + 144 + m) % 2047] else -1)
                    np += 1
                m += 1
            elif nd < AR8030_WIDE_DATA_TONES:
                data.append(idx)
                nd += 1
    return pilots, signs, data


def main() -> None:
    pilots, signs, data = gen_pilots_signs_only()
    assert len(pilots) == AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS
    assert len(signs) == len(pilots)
    assert len(data) == AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_DATA_TONES
    assert tone_5m(pilots[0]) == -205
    assert tone_5m(pilots[AR8030_WIDE_PILOTS - 1]) == 209
    for s in range(AR8030_DL_DATA_SYMBOLS):
        seen = set()
        for j in range(AR8030_WIDE_PILOTS):
            idx = pilots[s * AR8030_WIDE_PILOTS + j]
            assert 0 <= idx < AR8030_TONES_5M
            assert idx not in seen
            seen.add(idx)
            assert signs[s * AR8030_WIDE_PILOTS + j] in (-1, 1)
            if j > 0:
                assert tone_5m(idx) - tone_5m(pilots[s * AR8030_WIDE_PILOTS + j - 1]) == 18
        for j in range(AR8030_WIDE_DATA_TONES):
            idx = data[s * AR8030_WIDE_DATA_TONES + j]
            assert idx not in seen
            seen.add(idx)
    print("ok")


if __name__ == "__main__":
    main()