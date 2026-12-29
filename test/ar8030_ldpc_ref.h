/*
 * IEEE 802.16e QC-LDPC reference for host tests (standard base matrices; parity via H·c=0).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef AR8030_LDPC_REF_H
#define AR8030_LDPC_REF_H

#include "ar8030_phy.h"

typedef struct {
    int          rows;
    const int8_t (*base)[AR8030_LDPC_COLS];
} ar8030_ldpc_ref_mat;

const ar8030_ldpc_ref_mat *ar8030_ldpc_ref_code(ar8030_ldpc_rate rate);

void ar8030_ldpc_ref_syndrome(const ar8030_ldpc_ref_mat *code,
                              const uint8_t              bits[AR8030_LDPC_N],
                              uint8_t                     out[AR8030_LDPC_CHECKS]);

int ar8030_ldpc_ref_syndrome_fails(const ar8030_ldpc_ref_mat *code,
                                   const uint8_t              bits[AR8030_LDPC_N],
                                   const uint8_t              *target,
                                   uint8_t                     *out_sum);

/* Syndrome-based systematic encoder: info in word[0 .. k-1], parity at word[k .. N-1]. */
void ar8030_ldpc_ref_encode(const ar8030_ldpc_ref_mat *code, uint8_t word[AR8030_LDPC_N]);

/* Rate-1/2 short block (scaled z <= 96); parity via the same IEEE base matrix, short-block scheduling. */
void ar8030_ldpc_ref_encode_short(const uint8_t *info, int n, int z, uint8_t *parity);

#endif