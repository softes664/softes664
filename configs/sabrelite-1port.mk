# SPDX-FileCopyrightText: 2026 Konstantin Tarandevich
# SPDX-License-Identifier: Apache-2.0
# softes664: ARINC 664 Part 7 End System
# Hardware configuration sabrelite-1port: i.MX6Q SABRE Lite, one ENET MAC with a
# KSZ9021 PHY on network A; network B not configured. Selected with make CONFIG=sabrelite-1port.

BOARD := imx6q-sabrelite

# No link speed here: it is a value of the configuration table (HLR-TX-032), applied by
# netif_start(); the ES set of link speeds of this configuration is declared by its netif binding.

# No size and no limit here either: the capacities of the storage of core/ and the other parameters
# of the board are in bsp/$(BOARD)/include/board_config.h.

# Network drivers and the netif binding of this configuration.
NET_SRC := bsp/$(BOARD)/enet/enet.c bsp/$(BOARD)/enet/enet_phy.c bsp/$(BOARD)/enet/enet_tx_queue.c \
           bsp/$(BOARD)/enet/enet_tx_start.c bsp/$(BOARD)/enet/enet_dma.c bsp/$(BOARD)/enet/enet_ring.c \
           bsp/$(BOARD)/enet/ksz9021.c bsp/$(BOARD)/enet/mdio_frame.c bsp/$(BOARD)/enet/netif_1port_enet.c \
           bsp/$(BOARD)/enet/netif_1port_enet_tx_start.c
