/*
 * SPDX-FileCopyrightText: Copyright (c) 2027 Galih Tama <galpt@v.recipes>
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Decides which memory of a program belongs in video memory. The multi-gen LRU
 * picks what can leave, and the priorities of the memory tell the driver.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "flow_lru.h"

/* A line of the list that the driver keeps */
struct flow_listed {
	uint64_t address;
	uint64_t size;
	uint64_t age_ms;
	bool is_video;
	bool has_age;
	uint64_t used_bytes;	/* within the last second */
};

struct flow_vram;
struct flow_vram_piece;

/* Tells the driver how important a piece is, from 0 to 1. */
typedef void (*flow_vram_set_priority_fn)(void *context, uint64_t memory, float priority);

struct flow_vram_stats {
	unsigned long moved_in;		/* pieces that came back at our request */
	unsigned long moved_out;	/* pieces that were offered to the driver */
	unsigned long refused;		/* requests that the driver did not follow */
	unsigned long nothing_idle;	/* times that all passes gave up too little */
};

/* Returns NULL if there is not enough memory. */
struct flow_vram *flow_vram_create(flow_vram_set_priority_fn set_priority, void *context,
				   uint64_t now);
void flow_vram_destroy(struct flow_vram *vram);

/* A piece of memory was allocated. Returns false if there is no memory to track it. */
bool flow_vram_add(struct flow_vram *vram, uint64_t memory, uint64_t address, uint64_t size,
		   float priority);
void flow_vram_remove(struct flow_vram *vram, uint64_t memory);

/* The GPU will write to a piece, and not only read what was loaded into it. */
void flow_vram_set_written(struct flow_vram *vram, uint64_t memory);

/* The program chose a priority itself. */
void flow_vram_set_app_priority(struct flow_vram *vram, uint64_t memory, float priority);

/* Look at the newest list and act on it. */
void flow_vram_update(struct flow_vram *vram, const struct flow_listed *listed, size_t count,
		      uint64_t free_bytes, uint64_t now);

/* Ask the driver for the next piece that should move, once it is time. Call it often. */
void flow_vram_step(struct flow_vram *vram, uint64_t now);

const struct flow_vram_stats *flow_vram_get_stats(const struct flow_vram *vram);
