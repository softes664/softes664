/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/* Host test fake of the es_config.h accessors (see fake_config.h). */
#include <stddef.h>
#include <string.h>
#include "es_config.h"
#include "fake_config.h"

es_cfg_global_t fake_cfg_global;
es_cfg_vl_t fake_cfg_vl[FAKE_CFG_VLS];
es_cfg_port_t fake_cfg_port[FAKE_CFG_PORTS];
es_cfg_entry_t fake_cfg_entry[FAKE_CFG_ENTRIES];
bool fake_cfg_valid;

void fake_config_reset(void)
{
    memset(&fake_cfg_global, 0, sizeof fake_cfg_global);
    memset(fake_cfg_vl, 0, sizeof fake_cfg_vl);
    memset(fake_cfg_port, 0, sizeof fake_cfg_port);
    memset(fake_cfg_entry, 0, sizeof fake_cfg_entry);
    fake_cfg_global.ticks_per_ms = 3000u;
    fake_cfg_global.speed_mbps = 100u;
    fake_cfg_global.mac_const = 0x03000000u;
    fake_cfg_global.late_reaction = (uint8_t)ES_CFG_LATE_CONTINUE;
    fake_cfg_global.late_m = 3u;
    fake_cfg_global.accident_limit = 5u;
    fake_cfg_global.ip_ttl = 1u;
    fake_cfg_valid = true;
}

const es_cfg_global_t *es_config_global(void)
{
    return fake_cfg_valid ? &fake_cfg_global : NULL;
}

const es_cfg_vl_t *es_config_vl(uint32_t index)
{
    return (fake_cfg_valid && (index < fake_cfg_global.vl_count)) ? &fake_cfg_vl[index] : NULL;
}

const es_cfg_port_t *es_config_port(uint32_t index)
{
    return (fake_cfg_valid && (index < fake_cfg_global.port_count)) ? &fake_cfg_port[index] : NULL;
}

const es_cfg_entry_t *es_config_entry(uint32_t index)
{
    return (fake_cfg_valid && (index < fake_cfg_global.sched_count)) ? &fake_cfg_entry[index] :
           NULL;
}
