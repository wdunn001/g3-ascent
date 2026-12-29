/* The modem's USB device controller, as far as the bridge sees it: two endpoints, one transfer each. gog/usb.c has the other end.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef S2_DWC3_H
#define S2_DWC3_H
#include <stdint.h>
#define S2_DWC3_DMA_POOL_BASE 0x61128000u
#define S2_DWC3_BULK_RX_CAP   20480u
#define S2_DWC3_BULK_TX_CAP   4096u
struct s2_dwc3_dma_area {
    uint8_t bulk_rx_buf[S2_DWC3_BULK_RX_CAP];
    uint8_t bulk_tx_buf[S2_DWC3_BULK_TX_CAP];
};
struct s2_dwc3_dev {
    volatile struct s2_dwc3_dma_area *dma;
    uint32_t bulk_mps, configured;
    volatile uint32_t ep1_out_busy, ep1_out_done, ep1_out_len, ep1_in_busy, ep1_in_done, ep1_in_need_zlp;
};
int      s2_dwc3_init(struct s2_dwc3_dev *d, uint32_t pool);
uint32_t s2_dwc3_poll(struct s2_dwc3_dev *d);
int      s2_dwc3_bulk_rx_arm(struct s2_dwc3_dev *d, uint32_t max_len);
int      s2_dwc3_bulk_tx_start_zlp(struct s2_dwc3_dev *d, uint32_t axi_addr, uint32_t len, int zlp);
static inline int s2_dwc3_bulk_tx_start(struct s2_dwc3_dev *d, uint32_t axi_addr, uint32_t len) { return s2_dwc3_bulk_tx_start_zlp(d, axi_addr, len, 0); }
void     s2_dwc3_bulk_tx_abort(struct s2_dwc3_dev *d);
#endif
