/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET transmit DMA memory (see enet_dma.h). i.MX6DQ RM Rev. 6 23.5.20 (TDSR alignment),
 * 23.6.14.2 (enhanced TxBD, 32 bytes). This file must hold exactly one object, enet_dma_mem: the
 * linker script puts this file's .bss first into the output section .dma at the start of the DMA
 * region, ending at __enet_dma_end, and checks start, size and alignment (link.ld).
 */
#include <stdint.h>
#include <stddef.h>
#include "enet_dma.h"
#include "mmu.h"

/* Descriptors first (ENET_TX_RING_SIZE x 32 bytes), then the buffers; all sizes are
 * multiples of 16 bytes. */
typedef struct {
    enet_ring_bd_t desc[ENET_TX_RING_SIZE];
    uint8_t buf[ENET_TX_RING_SIZE][ENET_TX_BUF_BYTES];
} enet_dma_mem_t;

/* Implements: LLR-ENET-030 */
static volatile enet_dma_mem_t enet_dma_mem __attribute__((aligned(16)));

/* Implements: LLR-ENET-030 */
volatile enet_ring_bd_t *enet_dma_desc(void)
{
    return enet_dma_mem.desc;
}

/* Implements: LLR-ENET-030 */
uint32_t enet_dma_desc_bus(void)
{
    return MMU_DMA_BASE + (uint32_t)offsetof(enet_dma_mem_t, desc);
}

/* Implements: LLR-ENET-030 */
volatile uint8_t *enet_dma_buf(uint32_t index)
{
    return enet_dma_mem.buf[index];
}

/* Implements: LLR-ENET-030 */
uint32_t enet_dma_buf_bus(uint32_t index)
{
    return MMU_DMA_BASE + (uint32_t)offsetof(enet_dma_mem_t, buf) + (index * ENET_TX_BUF_BYTES);
}
