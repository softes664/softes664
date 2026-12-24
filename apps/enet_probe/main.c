/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * ENET readback probe (bench image, not airborne, a prototype). Readback after
 * board_init(): prints, without changing the ENET or PHY configuration, the clock gate, pin mux,
 * pad, select input and GPIO registers of the RGMII/MDIO pins and the PHY reset pin, the ENET MAC
 * registers and the KSZ9021 registers over MDIO, as left by the driver init of board_init()
 * (netif_init(): network initialised, transmission not enabled, so ECR ETHEREN reads clear; MSCR
 * as set by the driver). The state U-Boot leaves is not shown, because
 * board_init() sets up the network.
 * The only writes are MDIO frames (MMFR), the W1C clear of EIR MII and the KSZ9021 extended
 * register control (register 11, read select). The PHY configuration is not changed.
 * References: i.MX6DQ RM Rev. 6 ch. 18 (CCM), 23 (ENET), 28 (GPIO), 36 (IOMUXC);
 * KSZ9021RN data sheet DS00003050A (register map, extended registers);
 * SABRE Lite rev D schematic sheets 6 and 13 (PHY reset on EIM_D23, MDIO, RGMII).
 * The schedule and RX levels are not used: es_sched_handler() and es_rx_service() are empty.
 */
#include <stdbool.h>
#include <stdint.h>
#include "board.h"
#include "console.h"
#include "regs.h"
#include "timer.h"

/* Register block bases (i.MX6DQ RM ch. 2 memory map). */
#define ENET_BASE       0x02188000u
#define GPIO1_BASE      0x0209C000u
#define GPIO3_BASE      0x020A4000u
#define GPIO6_BASE      0x020B0000u

#define CCM_CCGR1       0x020C406Cu
#define CCGR1_ENET_MASK 0x00000C00u         /* CG5 enet_clk_enable (RM 18.6) */
#define ENET_SIZE       0x00004000u

/* GPIO register offsets (RM 28.5). */
#define GPIO_DR         0x00u
#define GPIO_GDIR       0x04u
#define GPIO_PSR        0x08u

/* ENET register offsets and fields (RM 23.5). */
#define ENET_EIR        0x004u
#define ENET_EIMR       0x008u
#define ENET_TDAR       0x014u
#define ENET_ECR        0x024u
#define ENET_MMFR       0x040u
#define ENET_MSCR       0x044u
#define ENET_RCR        0x084u
#define ENET_TCR        0x0C4u
#define ENET_PALR       0x0E4u
#define ENET_PAUR       0x0E8u
#define ENET_OPD        0x0ECu
#define ENET_TFWR       0x144u
#define ENET_RDSR       0x180u
#define ENET_TDSR       0x184u
#define ENET_MRBR       0x188u
#define ENET_EIR_MII    0x00800000u         /* EIR bit 23: MII frame done (W1C) */
#define MMFR_ST_C22     0x40000000u         /* ST = 01 (clause 22) */
#define MMFR_OP_READ    0x20000000u         /* OP = 10 */
#define MMFR_OP_WRITE   0x10000000u         /* OP = 01 */
#define MMFR_TA         0x00020000u         /* TA = 10 */
#define MMFR_PA_SHIFT   23u
#define MMFR_RA_SHIFT   18u
#define MMFR_DATA_MASK  0x0000FFFFu
#define MDIO_TIMEOUT_US 1000u

/* KSZ9021 (data sheet register map). */
#define PHY_ADDR_COUNT  32u
#define PHY_REG_COUNT   32u
#define PHY_REG_ID1     2u
#define PHY_ID1_KSZ9021 0x0022u
#define PHY_REG_EXT_CTL 11u
#define PHY_REG_EXT_RD  13u
#define PHY_EXT_FIRST   0x100u              /* extended registers 256..262 */
#define PHY_EXT_LAST    0x106u
#define PHY_NONE        0xFFFFFFFFu

/* Status codes of the MDIO helpers. */
#define PROBE_RC_OK             ((int32_t)0)
#define PROBE_RC_MDIO_TIMEOUT   ((int32_t)-1)   /* MDIO frame not done in MDIO_TIMEOUT_US */

/* main() exit values (outcome of the run, not status codes). */
#define PROBE_EXIT_DONE     ((int32_t)0)
#define PROBE_EXIT_NO_PHY   ((int32_t)2)    /* no KSZ9021 answered on MDIO */
#define PROBE_EXIT_NO_CLOCK ((int32_t)3)    /* ENET clock gate off */
#define PROBE_EXIT_NET_INIT ((int32_t)4)    /* board_init(): network init failed */

typedef struct {
    const char *name;
    uint32_t addr;
} probe_reg_t;

/* Text through the console buffer, sent at once: nothing waits for this image, and no RX level
 * drains the buffer. */
static void out(const char *s)
{
    console_put(s);
    console_flush();
}

/* The same for "0x" and 8 hexadecimal digits. */
static void out_hex(uint32_t value)
{
    console_puthex(value);
    console_flush();
}

static void print_value(const char *name, uint32_t addr, uint32_t value)
{
    out("probe: ");
    out(name);
    out(" ");
    out_hex(addr);
    out(" = ");
    out_hex(value);
    out("\n");
}

/* One MDIO frame: write MMFR, wait for EIR MII (bounded). Returns PROBE_RC_OK or
 * PROBE_RC_MDIO_TIMEOUT. */
static int32_t mdio_frame(uint32_t mmfr, uint32_t *data)
{
    const uint32_t t0 = timer_ticks();
    const uint32_t limit = MDIO_TIMEOUT_US * (TIMER_HZ / 1000000u);
    int32_t rc = PROBE_RC_MDIO_TIMEOUT;

    reg_write(ENET_BASE + ENET_EIR, ENET_EIR_MII);
    reg_write(ENET_BASE + ENET_MMFR, mmfr);
    while ((timer_ticks() - t0) < limit) {
        if ((reg_read(ENET_BASE + ENET_EIR) & ENET_EIR_MII) != 0u) {
            rc = PROBE_RC_OK;
            break;
        }
    }
    reg_write(ENET_BASE + ENET_EIR, ENET_EIR_MII);
    *data = reg_read(ENET_BASE + ENET_MMFR) & MMFR_DATA_MASK;
    return rc;
}

static uint32_t mdio_read(uint32_t phy, uint32_t reg)
{
    uint32_t data = 0u;
    const uint32_t mmfr = MMFR_ST_C22 | MMFR_OP_READ | MMFR_TA | (phy << MMFR_PA_SHIFT)
                          | (reg << MMFR_RA_SHIFT);

    if (mdio_frame(mmfr, &data) != PROBE_RC_OK) {
        data = PHY_NONE;
    }
    return data;
}

/* Returns PROBE_RC_OK or PROBE_RC_MDIO_TIMEOUT. */
static int32_t mdio_write(uint32_t phy, uint32_t reg, uint32_t value)
{
    uint32_t data = 0u;
    const uint32_t mmfr = MMFR_ST_C22 | MMFR_OP_WRITE | MMFR_TA | (phy << MMFR_PA_SHIFT)
                          | (reg << MMFR_RA_SHIFT) | (value & MMFR_DATA_MASK);

    return mdio_frame(mmfr, &data);
}

/* First PHY address whose register 2 reads the KSZ9021 OUI part, or PHY_NONE. */
static uint32_t phy_find(void)
{
    uint32_t addr;
    uint32_t found = PHY_NONE;

    for (addr = 0u; addr < PHY_ADDR_COUNT; addr++) {
        if ((found == PHY_NONE) && (mdio_read(addr, PHY_REG_ID1) == PHY_ID1_KSZ9021)) {
            found = addr;
        }
    }
    return found;
}

static void phy_dump(uint32_t phy)
{
    uint32_t reg;
    uint32_t ext;

    for (reg = 0u; reg < PHY_REG_COUNT; reg++) {
        print_value("PHY_REG", reg, mdio_read(phy, reg));
    }
    for (ext = PHY_EXT_FIRST; ext <= PHY_EXT_LAST; ext++) {
        if (mdio_write(phy, PHY_REG_EXT_CTL, ext) == PROBE_RC_OK) {
            print_value("PHY_EXT", ext, mdio_read(phy, PHY_REG_EXT_RD));
        } else {
            print_value("PHY_EXT", ext, PHY_NONE);
        }
    }
}

/* ENET registers are read only when the ENET clock is on (a gated block does not answer).
 * Exception (function length): the body is long only by its register table (data, no logic).
 * Exception (constant): the CCM_ANALOG and IOMUXC entries are absolute addresses named by the RM
 * register name next to them (one table entry per register, read only; the values were compared
 * with those the factory U-Boot of the board leaves). ENET entries use the named offsets. */
static void regs_dump(bool enet_clocked)
{
    /* Registers read back (absolute addresses, RM ch. 18, 23, 28, 36). */
    static const probe_reg_t probe_regs[] = {
        { "CCM_CCGR1", CCM_CCGR1 },
        { "CCM_ANALOG_PLL_ENET", 0x020C80E0u },
        { "IOMUXC_GPR1", 0x020E0004u },
        { "MUX_RGMII_TXC", 0x020E0058u },
        { "MUX_RGMII_TD0", 0x020E005Cu },
        { "MUX_RGMII_TD1", 0x020E0060u },
        { "MUX_RGMII_TD2", 0x020E0064u },
        { "MUX_RGMII_TD3", 0x020E0068u },
        { "MUX_RGMII_RX_CTL", 0x020E006Cu },
        { "MUX_RGMII_RD0", 0x020E0070u },
        { "MUX_RGMII_TX_CTL", 0x020E0074u },
        { "MUX_RGMII_RD1", 0x020E0078u },
        { "MUX_RGMII_RD2", 0x020E007Cu },
        { "MUX_RGMII_RD3", 0x020E0080u },
        { "MUX_RGMII_RXC", 0x020E0084u },
        { "MUX_EIM_DATA23", 0x020E00ACu },
        { "MUX_ENET_MDIO", 0x020E01D0u },
        { "MUX_ENET_REF_CLK", 0x020E01D4u },
        { "MUX_ENET_TX_EN", 0x020E01E8u },
        { "MUX_ENET_MDC", 0x020E01F4u },
        { "MUX_GPIO16", 0x020E0248u },
        { "PAD_RGMII_TXC", 0x020E036Cu },
        { "PAD_RGMII_TD0", 0x020E0370u },
        { "PAD_RGMII_TD1", 0x020E0374u },
        { "PAD_RGMII_TD2", 0x020E0378u },
        { "PAD_RGMII_TD3", 0x020E037Cu },
        { "PAD_RGMII_RX_CTL", 0x020E0380u },
        { "PAD_RGMII_RD0", 0x020E0384u },
        { "PAD_RGMII_TX_CTL", 0x020E0388u },
        { "PAD_RGMII_RD1", 0x020E038Cu },
        { "PAD_RGMII_RD2", 0x020E0390u },
        { "PAD_RGMII_RD3", 0x020E0394u },
        { "PAD_RGMII_RXC", 0x020E0398u },
        { "PAD_EIM_DATA23", 0x020E03C0u },
        { "PAD_ENET_MDIO", 0x020E04E4u },
        { "PAD_ENET_REF_CLK", 0x020E04E8u },
        { "PAD_ENET_TX_EN", 0x020E04FCu },
        { "PAD_ENET_MDC", 0x020E0508u },
        { "PAD_GPIO16", 0x020E0618u },
        { "GRP_DDR_TYPE_RGMII", 0x020E0790u },
        { "GRP_RGMII_TERM", 0x020E07ACu },
        { "SEL_ENET_REF_CLK", 0x020E083Cu },
        { "SEL_ENET_MAC0_MDIO", 0x020E0840u },
        { "SEL_ENET_MAC0_RX_CLK", 0x020E0844u },
        { "SEL_ENET_MAC0_RX_DATA0", 0x020E0848u },
        { "SEL_ENET_MAC0_RX_DATA1", 0x020E084Cu },
        { "SEL_ENET_MAC0_RX_DATA2", 0x020E0850u },
        { "SEL_ENET_MAC0_RX_DATA3", 0x020E0854u },
        { "SEL_ENET_MAC0_RX_EN", 0x020E0858u },
        { "GPIO1_GDIR", GPIO1_BASE + GPIO_GDIR },
        { "GPIO1_PSR", GPIO1_BASE + GPIO_PSR },
        { "GPIO3_DR", GPIO3_BASE + GPIO_DR },
        { "GPIO3_GDIR", GPIO3_BASE + GPIO_GDIR },
        { "GPIO3_PSR", GPIO3_BASE + GPIO_PSR },
        { "GPIO6_DR", GPIO6_BASE + GPIO_DR },
        { "GPIO6_GDIR", GPIO6_BASE + GPIO_GDIR },
        { "GPIO6_PSR", GPIO6_BASE + GPIO_PSR },
        { "ENET_EIR", ENET_BASE + ENET_EIR },
        { "ENET_EIMR", ENET_BASE + ENET_EIMR },
        { "ENET_TDAR", ENET_BASE + ENET_TDAR },
        { "ENET_ECR", ENET_BASE + ENET_ECR },
        { "ENET_MSCR", ENET_BASE + ENET_MSCR },
        { "ENET_RCR", ENET_BASE + ENET_RCR },
        { "ENET_TCR", ENET_BASE + ENET_TCR },
        { "ENET_PALR", ENET_BASE + ENET_PALR },
        { "ENET_PAUR", ENET_BASE + ENET_PAUR },
        { "ENET_OPD", ENET_BASE + ENET_OPD },
        { "ENET_TFWR", ENET_BASE + ENET_TFWR },
        { "ENET_RDSR", ENET_BASE + ENET_RDSR },
        { "ENET_TDSR", ENET_BASE + ENET_TDSR },
        { "ENET_MRBR", ENET_BASE + ENET_MRBR },
    };
    const uint32_t count = (uint32_t)(sizeof(probe_regs) / sizeof(probe_regs[0]));
    uint32_t i;

    for (i = 0u; i < count; i++) {
        const uint32_t addr = probe_regs[i].addr;
        if (enet_clocked || (addr < ENET_BASE) || (addr >= (ENET_BASE + ENET_SIZE))) {
            print_value(probe_regs[i].name, addr, reg_read(addr));
        }
    }
}

/* Schedule level: not used by this image (no value is armed). */
void es_sched_handler(void)
{
}

/* RX level: not used by this image (never raised). */
void es_rx_service(void)
{
}

int main(void)
{
    const int32_t board_rc = board_init();
    bool enet_clocked;
    int32_t rc = PROBE_EXIT_DONE;

    out("\nenet_probe: readback after board_init()\n");
    print_value("BOARD_INIT_RC", 0u, (uint32_t)board_rc);
    enet_clocked = (reg_read(CCM_CCGR1) & CCGR1_ENET_MASK) != 0u;
    regs_dump(enet_clocked);
    if (!enet_clocked) {
        out("probe: ENET clock gated\n");
        rc = PROBE_EXIT_NO_CLOCK;
    } else {
        const uint32_t phy = phy_find();

        print_value("PHY_ADDR", 0u, phy);
        if (phy == PHY_NONE) {
            rc = PROBE_EXIT_NO_PHY;
        } else {
            phy_dump(phy);
        }
    }
    if ((rc == PROBE_EXIT_DONE) && (board_rc != BOARD_RC_OK)) {
        rc = PROBE_EXIT_NET_INIT;
    }
    out("enet_probe: readback done\n");
    return rc;
}
