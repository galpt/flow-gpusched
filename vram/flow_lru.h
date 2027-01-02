/*
 * SPDX-FileCopyrightText: Copyright (c) 2027 Galih Tama <galpt@v.recipes>
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The multi-gen LRU of Linux 7.3 (mm/vmscan.c, mm/workingset.c, mm/folio.c and
 * include/linux/mm_inline.h), applied to the pieces of video memory that one
 * program owns. Functions keep the names of their originals where they have one.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FLOW_LRU_PAGE_SIZE	65536ull	/* the big page of the GPU */

#define MIN_NR_GENS		2
#define MAX_NR_GENS		4
#define MAX_NR_TIERS		4
#define LRU_REFS_WIDTH		(MAX_NR_TIERS - 2)
#define MIN_LRU_BATCH		64
#define MAX_LRU_BATCH		(MIN_LRU_BATCH * 64)
#define DEF_PRIORITY		12
#define MAX_SWAPPINESS		200

enum flow_lru_type {
	FLOW_LRU_WRITTEN,	/* the GPU writes to it; anon in the original */
	FLOW_LRU_LOADED,	/* only loaded data; file in the original */
	FLOW_LRU_NR_TYPES,
};

struct flow_link {
	struct flow_link *prev, *next;
};

struct flow_piece {
	struct flow_link link;		/* must come first */
	enum flow_lru_type type;
	unsigned long nr_pages;
	bool accessed;			/* the accessed bit, set by the sampler */

	/* what the original keeps in folio->flags */
	int gen;			/* -1 while not on a list */
	unsigned int refs;		/* 0 to 3, beyond the first reference */
	bool referenced;
	bool workingset;
	bool active;

	/* what the original keeps in the shadow entry of an evicted folio */
	bool has_shadow;
	bool shadow_workingset;
	unsigned long shadow_token;
};

struct flow_lru {
	unsigned long max_seq;
	unsigned long min_seq[FLOW_LRU_NR_TYPES];
	uint64_t timestamps[MAX_NR_GENS];	/* in ms */
	struct flow_link pieces[MAX_NR_GENS][FLOW_LRU_NR_TYPES];
	long nr_pages[MAX_NR_GENS][FLOW_LRU_NR_TYPES];
	unsigned long avg_refaulted[FLOW_LRU_NR_TYPES][MAX_NR_TIERS];
	unsigned long avg_total[FLOW_LRU_NR_TYPES][MAX_NR_TIERS];
	unsigned long protected[FLOW_LRU_NR_TYPES][MAX_NR_TIERS];
	unsigned long evicted[FLOW_LRU_NR_TYPES][MAX_NR_TIERS];
	unsigned long refaulted[FLOW_LRU_NR_TYPES][MAX_NR_TIERS];
};

/* Moves a piece out of video memory. Returns false if that failed. */
typedef bool (*flow_lru_evict_fn)(void *context, struct flow_piece *piece);

struct flow_lru_control {
	uint64_t now;			/* in ms */
	unsigned int swappiness;	/* 0 to MAX_SWAPPINESS */
	int priority;			/* 0 to DEF_PRIORITY, lower scans more */
	unsigned long nr_to_reclaim;	/* in pages */
	unsigned long nr_reclaimed;	/* in pages, filled in */
	flow_lru_evict_fn evict;
	void *context;
};

void flow_lru_init(struct flow_lru *lru, uint64_t now);

void flow_lru_init_piece(struct flow_piece *piece, enum flow_lru_type type,
			 unsigned long nr_pages);

/* A piece came into video memory because it is being used. */
void flow_lru_add(struct flow_lru *lru, struct flow_piece *piece);

/*
 * A piece in video memory was used in a way that leaves no accessed bit, as
 * accesses through file descriptors do in the original.
 */
void flow_lru_mark_accessed(struct flow_piece *piece);

/* It turned out what the program does with a piece. */
void flow_lru_set_type(struct flow_lru *lru, struct flow_piece *piece,
		       enum flow_lru_type type);

/* The program freed a piece that may or may not be in video memory. */
void flow_lru_remove(struct flow_lru *lru, struct flow_piece *piece);

/* A piece that was moved out is in use again. Call it before flow_lru_add(). */
void flow_lru_refault(struct flow_lru *lru, struct flow_piece *piece);

/* The estimate of the priority that frees enough at once */
void flow_lru_set_initial_priority(const struct flow_lru *lru,
				   struct flow_lru_control *sc);

/* Is there memory that went unused for at least min_ttl ms? */
bool flow_lru_is_reclaimable(const struct flow_lru *lru,
			     const struct flow_lru_control *sc, uint64_t min_ttl);

/* Starts a new generation now, without waiting until memory runs short. */
void flow_lru_age(struct flow_lru *lru, unsigned int swappiness, uint64_t now);

/*
 * The same for regular use. With all generations in use, the original joins the
 * oldest one to the next, turns its order around and forgets which pieces were
 * referenced. That is rare there, but would happen each time here, so this joins
 * them without such a loss.
 */
void flow_lru_age_early(struct flow_lru *lru, unsigned int swappiness, uint64_t now);

/* One pass at the given priority. It stops early once enough was moved out. */
void flow_lru_shrink(struct flow_lru *lru, struct flow_lru_control *sc);

/* A piece was moved out by somebody else. */
void flow_lru_moved_out(struct flow_lru *lru, struct flow_piece *piece);
