/*
 * Copyright (c) 2025, Max.Zheng
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Change Logs:
 * Date             Author   		Notes
 * 2025-06-21       Max.Zheng    	first add
 */
#ifndef _RTT_VIEW_H_
#define _RTT_VIEW_H_
#include "stdint.h"
#include "stdbool.h"

void rtt_view_init(uint32_t start_addr, uint32_t size);
bool rtt_view_is_initialized(void);
void rtt_view_uninit(void);
bool rtt_view_read_rtt_header(void);
bool rtt_view_is_connected(void);
uint32_t rtt_view_read(uint8_t *buffer, uint32_t size);
uint32_t rtt_view_write(const uint8_t *data, uint32_t size);

#endif