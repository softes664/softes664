/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET transmit DMA memory: the static descriptor ring and transmit buffers in the non-cacheable
 * DMA region (mmu.h MMU_DMA_BASE). The linker script places this module's only object at the
 * start of the DMA region (output section .dma, link-time ASSERTs), so bus addresses are computed
 * from MMU_DMA_BASE and the object layout, without pointer-to-integer conversion.
 * The MMU map is flat (identity), so a CPU address in the DMA region is also its bus address.
 */
#ifndef BSP_ENET_DMA_H
#define BSP_ENET_DMA_H

#include <stdint.h>
#include "enet.h"
#include "enet_ring.h"

/* Descriptor array of ENET_TX_RING_SIZE entries (CPU access). */
volatile enet_ring_bd_t *enet_dma_desc(void);

/* Bus address of the first descriptor (for TDSR). */
uint32_t enet_dma_desc_bus(void);

/* Transmit buffer index (ENET_TX_BUF_BYTES bytes, CPU access).
 * Precondition: index < ENET_TX_RING_SIZE (a ring index from enet_ring.c). */
volatile uint8_t *enet_dma_buf(uint32_t index);

/* Bus address of transmit buffer index. Precondition: index < ENET_TX_RING_SIZE. */
uint32_t enet_dma_buf_bus(uint32_t index);

#endif /* BSP_ENET_DMA_H */
