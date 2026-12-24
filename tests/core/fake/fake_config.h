/* SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
 * SPDX-License-Identifier: Apache-2.0
 * softes664: ARINC 664 Part 7 End System */
/*
 * Host test fake of the decoded configuration tables (es_config.h accessors): the test fills
 * fake_cfg_global, fake_cfg_vl[], fake_cfg_port[] and fake_cfg_entry[] and sets fake_cfg_valid;
 * the accessors return them like es_config.c does for a checked table (NULL while not valid or
 * for an index at or above the count). Sized below.
 */
#ifndef TESTS_CORE_FAKE_CONFIG_H
#define TESTS_CORE_FAKE_CONFIG_H

#include <stdbool.h>
#include "es_config.h"

/* Records of the fake tables (FAKE_CFG_VLS: larger in a build that needs it, Makefile). */
#ifndef FAKE_CFG_VLS
#define FAKE_CFG_VLS      4u
#endif
#define FAKE_CFG_PORTS    9u
#define FAKE_CFG_ENTRIES  16u

extern es_cfg_global_t fake_cfg_global;
extern es_cfg_vl_t fake_cfg_vl[FAKE_CFG_VLS];
extern es_cfg_port_t fake_cfg_port[FAKE_CFG_PORTS];
extern es_cfg_entry_t fake_cfg_entry[FAKE_CFG_ENTRIES];
extern bool fake_cfg_valid;

/* Empty valid table: header values of a typical table, no VL, no port, no entry. */
void fake_config_reset(void);

#endif /* TESTS_CORE_FAKE_CONFIG_H */
