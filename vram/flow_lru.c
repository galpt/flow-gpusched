/*
 * SPDX-FileCopyrightText: Copyright (c) 2027 Galih Tama <galpt@v.recipes>
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * Based on the multi-gen LRU of Linux 7.3 by Yu Zhao and others.
 */

#include "flow_lru.h"

#include <string.h>

#define MAX_REFS	((1u << LRU_REFS_WIDTH) - 1)

static unsigned long max_ul(unsigned long a, unsigned long b)
{
	return a > b ? a : b;
}

static unsigned long min_ul(unsigned long a, unsigned long b)
{
	return a < b ? a : b;
}

/*
 * Lists: new entries go to the head, and the scan starts at the tail.
 */

static void link_init(struct flow_link *head)
{
	head->prev = head->next = head;
}

static bool link_empty(const struct flow_link *head)
{
	return head->next == head;
}

static void link_insert(struct flow_link *link, struct flow_link *prev,
			struct flow_link *next)
{
	link->prev = prev;
	link->next = next;
	prev->next = link;
	next->prev = link;
}

static void link_add_head(struct flow_link *link, struct flow_link *head)
{
	link_insert(link, head, head->next);
}

static void link_add_tail(struct flow_link *link, struct flow_link *head)
{
	link_insert(link, head->prev, head);
}

static void link_del(struct flow_link *link)
{
	link->prev->next = link->next;
	link->next->prev = link->prev;
}

static struct flow_piece *last_piece(const struct flow_link *head)
{
	return (struct flow_piece *)head->prev;
}

/*
 * Generations, tiers and sizes
 */

static int lru_gen_from_seq(unsigned long seq)
{
	return seq % MAX_NR_GENS;
}

static int get_nr_gens(const struct flow_lru *lru, int type)
{
	return (int)(lru->max_seq - lru->min_seq[type]) + 1;
}

static int min_type(unsigned int swappiness)
{
	return swappiness ? FLOW_LRU_WRITTEN : FLOW_LRU_LOADED;
}

static unsigned long evictable_min_seq(const struct flow_lru *lru,
				       unsigned int swappiness)
{
	return min_ul(lru->min_seq[min_type(swappiness)],
		      lru->min_seq[FLOW_LRU_LOADED]);
}

static unsigned int piece_lru_refs(const struct flow_piece *piece)
{
	return piece->referenced ? piece->refs + 1 : 0;
}

static int lru_tier_from_refs(unsigned int refs, bool workingset)
{
	int order = 0;

	if (workingset)
		return MAX_NR_TIERS - 1;

	while ((1u << order) < refs)
		order++;

	return order;
}

static int piece_tier(const struct flow_piece *piece)
{
	return lru_tier_from_refs(piece_lru_refs(piece), piece->workingset);
}

/* All references are used up: move it on without protecting its tier. */
static bool piece_lazily_promoted(const struct flow_piece *piece)
{
	return piece_lru_refs(piece) + piece->workingset == (1u << LRU_REFS_WIDTH) + 1;
}

static void clear_refs(struct flow_piece *piece)
{
	piece->refs = 0;
	piece->referenced = false;
}

static void lru_gen_update_size(struct flow_lru *lru, const struct flow_piece *piece,
				int old_gen, int new_gen)
{
	if (old_gen >= 0)
		lru->nr_pages[old_gen][piece->type] -= piece->nr_pages;
	if (new_gen >= 0)
		lru->nr_pages[new_gen][piece->type] += piece->nr_pages;
}

static unsigned long lru_gen_piece_seq(const struct flow_lru *lru,
				       const struct flow_piece *piece)
{
	int gen;

	if (piece->active)
		gen = MIN_NR_GENS - piece->workingset;
	else if (piece->type == FLOW_LRU_WRITTEN)
		gen = MIN_NR_GENS;
	else
		gen = MAX_NR_GENS - (piece->workingset || piece->referenced);

	return max_ul(lru->max_seq - gen + 1, lru->min_seq[piece->type]);
}

static void lru_gen_add_piece(struct flow_lru *lru, struct flow_piece *piece)
{
	piece->gen = lru_gen_from_seq(lru_gen_piece_seq(lru, piece));
	piece->active = false;

	lru_gen_update_size(lru, piece, -1, piece->gen);
	link_add_head(&piece->link, &lru->pieces[piece->gen][piece->type]);
}

static void lru_gen_del_piece(struct flow_lru *lru, struct flow_piece *piece)
{
	lru_gen_update_size(lru, piece, piece->gen, -1);
	link_del(&piece->link);
	piece->gen = -1;
}

/*
 * References
 */

void flow_lru_mark_accessed(struct flow_piece *piece)
{
	if (!piece->referenced) {
		piece->referenced = true;
		piece->refs = 0;
	} else if (piece->refs == MAX_REFS) {
		piece->workingset = true;
	} else {
		piece->refs++;
	}
}

/* Returns true if the piece has earned its place. */
static bool lru_gen_set_refs(struct flow_piece *piece)
{
	if (!piece->referenced && !piece->workingset) {
		piece->referenced = true;
		piece->refs = 0;
		return false;
	}

	if (piece_lru_refs(piece) > 1) {
		clear_refs(piece);
		piece->workingset = true;
	} else {
		flow_lru_mark_accessed(piece);
	}

	return true;
}

/*
 * The feedback loop: compares how much of what was moved out came back.
 */

struct ctrl_pos {
	unsigned long refaulted;
	unsigned long total;
	unsigned int gain;
};

static void read_ctrl_pos(const struct flow_lru *lru, int type, int tier,
			  unsigned int gain, struct ctrl_pos *pos)
{
	pos->gain = gain;
	pos->refaulted = pos->total = 0;

	/* MAX_NR_TIERS stands for the sum of all tiers. */
	for (int i = tier % MAX_NR_TIERS; i <= tier && i < MAX_NR_TIERS; i++) {
		pos->refaulted += lru->avg_refaulted[type][i] +
				  lru->refaulted[type][i];
		pos->total += lru->avg_total[type][i] +
			      lru->protected[type][i] + lru->evicted[type][i];
	}
}

/* Carry the results of the oldest generation over into the averages. */
static void reset_ctrl_pos(struct flow_lru *lru, int type)
{
	for (int tier = 0; tier < MAX_NR_TIERS; tier++) {
		lru->avg_refaulted[type][tier] =
			(lru->avg_refaulted[type][tier] + lru->refaulted[type][tier]) / 2;
		lru->avg_total[type][tier] =
			(lru->avg_total[type][tier] + lru->protected[type][tier] +
			 lru->evicted[type][tier]) / 2;

		lru->refaulted[type][tier] = 0;
		lru->evicted[type][tier] = 0;
		lru->protected[type][tier] = 0;
	}
}

static bool positive_ctrl_err(const struct ctrl_pos *sp, const struct ctrl_pos *pv)
{
	return pv->refaulted < MIN_LRU_BATCH ||
	       pv->refaulted * (sp->total + MIN_LRU_BATCH) * sp->gain <=
	       (sp->refaulted + 1) * pv->total * pv->gain;
}

static int get_tier_idx(const struct flow_lru *lru, int type)
{
	struct ctrl_pos sp, pv;
	int tier;

	/* The gains of 2:3 leave a margin for fluctuations. */
	read_ctrl_pos(lru, type, 0, 2, &sp);
	for (tier = 1; tier < MAX_NR_TIERS; tier++) {
		read_ctrl_pos(lru, type, tier, 3, &pv);
		if (!positive_ctrl_err(&sp, &pv))
			break;
	}

	return tier - 1;
}

static int get_type_to_scan(const struct flow_lru *lru, unsigned int swappiness)
{
	struct ctrl_pos sp, pv;

	if (swappiness <= 1)
		return FLOW_LRU_LOADED;
	if (swappiness >= MAX_SWAPPINESS)
		return FLOW_LRU_WRITTEN;

	read_ctrl_pos(lru, FLOW_LRU_WRITTEN, MAX_NR_TIERS, swappiness, &sp);
	read_ctrl_pos(lru, FLOW_LRU_LOADED, MAX_NR_TIERS, MAX_SWAPPINESS - swappiness, &pv);

	return positive_ctrl_err(&sp, &pv) ? FLOW_LRU_LOADED : FLOW_LRU_WRITTEN;
}

/*
 * The aging
 */

/* The piece stays on its old list until the scan sorts it. */
static void piece_update_gen(struct flow_lru *lru, struct flow_piece *piece, int gen)
{
	if (!piece->referenced && !piece->workingset) {
		piece->referenced = true;
		piece->refs = 0;
		return;
	}

	if (piece->gen != gen)
		lru_gen_update_size(lru, piece, piece->gen, gen);
	clear_refs(piece);
	piece->workingset = true;
	piece->gen = gen;
}

static int piece_inc_gen(struct flow_lru *lru, struct flow_piece *piece)
{
	int old_gen = lru_gen_from_seq(lru->min_seq[piece->type]);

	if (piece->gen != old_gen)
		return piece->gen;

	piece->gen = (old_gen + 1) % MAX_NR_GENS;
	clear_refs(piece);
	lru_gen_update_size(lru, piece, old_gen, piece->gen);

	return piece->gen;
}

static void protect_piece(struct flow_lru *lru, struct flow_piece *piece, bool to_tail)
{
	const int tier = piece_tier(piece);
	const bool counted = !piece_lazily_promoted(piece);
	struct flow_link *head;

	head = &lru->pieces[piece_inc_gen(lru, piece)][piece->type];
	link_del(&piece->link);
	if (to_tail)
		link_add_tail(&piece->link, head);
	else
		link_add_head(&piece->link, head);

	if (counted)
		lru->protected[piece->type][tier] += piece->nr_pages;
}

static void inc_min_seq(struct flow_lru *lru, int type, unsigned int swappiness)
{
	struct flow_link *head = &lru->pieces[lru_gen_from_seq(lru->min_seq[type])][type];

	/* Keep what is left in the oldest generation older than the rest. */
	if (type == FLOW_LRU_LOADED || swappiness) {
		while (!link_empty(head))
			protect_piece(lru, last_piece(head), true);
	}

	reset_ctrl_pos(lru, type);
	lru->min_seq[type]++;
}

static void try_to_inc_min_seq(struct flow_lru *lru, unsigned int swappiness)
{
	unsigned long min_seq[FLOW_LRU_NR_TYPES];
	bool seq_inc_flag = false;
	int type;

	memcpy(min_seq, lru->min_seq, sizeof(min_seq));

	for (type = min_type(swappiness); type < FLOW_LRU_NR_TYPES; type++) {
		while (min_seq[type] + MIN_NR_GENS <= lru->max_seq &&
		       link_empty(&lru->pieces[lru_gen_from_seq(min_seq[type])][type])) {
			min_seq[type]++;
			seq_inc_flag = true;
		}
	}

	if (!seq_inc_flag)
		return;

	/* The types may only drift apart so far. */
	if (swappiness) {
		const unsigned long seq = lru->max_seq - MIN_NR_GENS;

		if (min_seq[FLOW_LRU_WRITTEN] > seq && min_seq[FLOW_LRU_LOADED] < seq)
			min_seq[FLOW_LRU_WRITTEN] = seq;
		else if (min_seq[FLOW_LRU_LOADED] > seq && min_seq[FLOW_LRU_WRITTEN] < seq)
			min_seq[FLOW_LRU_LOADED] = seq;
	}

	for (type = min_type(swappiness); type < FLOW_LRU_NR_TYPES; type++) {
		if (min_seq[type] <= lru->min_seq[type])
			continue;

		reset_ctrl_pos(lru, type);
		lru->min_seq[type] = min_seq[type];
	}
}

static void inc_max_seq(struct flow_lru *lru, unsigned int swappiness, uint64_t now)
{
	for (int type = 0; type < FLOW_LRU_NR_TYPES; type++) {
		if (get_nr_gens(lru, type) == MAX_NR_GENS)
			inc_min_seq(lru, type, swappiness);
	}

	lru->timestamps[lru_gen_from_seq(lru->max_seq + 1)] = now;
	lru->max_seq++;
}

/* What the page table walk does in the original */
static void promote_accessed(struct flow_lru *lru, unsigned int swappiness)
{
	const int new_gen = lru_gen_from_seq(lru->max_seq);

	for (int type = min_type(swappiness); type < FLOW_LRU_NR_TYPES; type++) {
		for (int gen = 0; gen < MAX_NR_GENS; gen++) {
			struct flow_link *head = &lru->pieces[gen][type];

			for (struct flow_link *link = head->next; link != head; link = link->next) {
				struct flow_piece *piece = (struct flow_piece *)link;

				if (!piece->accessed)
					continue;
				piece->accessed = false;
				piece_update_gen(lru, piece, new_gen);
			}
		}
	}
}

void flow_lru_age(struct flow_lru *lru, unsigned int swappiness, uint64_t now)
{
	promote_accessed(lru, swappiness);
	inc_max_seq(lru, swappiness, now);
}

static bool should_run_aging(const struct flow_lru *lru, const struct flow_lru_control *sc)
{
	const unsigned long min_seq = evictable_min_seq(lru, sc->swappiness);

	/* Nothing can be moved out anymore. */
	if (min_seq + MIN_NR_GENS > lru->max_seq)
		return true;

	if (sc->priority == DEF_PRIORITY)
		return false;

	return min_seq + MIN_NR_GENS == lru->max_seq;
}

/*
 * The eviction
 */

/* Returns true if the piece was moved on to another generation. */
static bool sort_piece(struct flow_lru *lru, struct flow_piece *piece, int tier_idx)
{
	/* promoted by the aging */
	if (piece->gen != lru_gen_from_seq(lru->min_seq[piece->type])) {
		link_del(&piece->link);
		link_add_head(&piece->link, &lru->pieces[piece->gen][piece->type]);
		return true;
	}

	if (piece_tier(piece) > tier_idx || piece_lazily_promoted(piece)) {
		protect_piece(lru, piece, false);
		return true;
	}

	return false;
}

static void isolate_piece(struct flow_lru *lru, struct flow_piece *piece)
{
	if (!piece->referenced)
		piece->refs = 0;

	lru_gen_del_piece(lru, piece);
}

static unsigned long scan_pieces(struct flow_lru *lru, unsigned long nr_to_scan, int type,
				 int tier, struct flow_link *list, unsigned long *isolated)
{
	struct flow_link *head = &lru->pieces[lru_gen_from_seq(lru->min_seq[type])][type];
	unsigned long scanned = 0;

	*isolated = 0;
	if (get_nr_gens(lru, type) == MIN_NR_GENS)
		return 0;

	while (!link_empty(head)) {
		struct flow_piece *piece = last_piece(head);

		scanned += piece->nr_pages;
		if (!sort_piece(lru, piece, tier)) {
			isolate_piece(lru, piece);
			link_add_head(&piece->link, list);
			*isolated += piece->nr_pages;
		}

		if (!--nr_to_scan || *isolated >= MIN_LRU_BATCH)
			break;
	}

	return scanned;
}

static unsigned long isolate_pieces(struct flow_lru *lru, unsigned long nr_to_scan,
				    unsigned int swappiness, struct flow_link *list)
{
	unsigned long total_scanned = 0;
	int type = get_type_to_scan(lru, swappiness);

	for (int i = min_type(swappiness); i < FLOW_LRU_NR_TYPES; i++) {
		unsigned long isolated;
		unsigned long scanned = scan_pieces(lru, nr_to_scan, type,
						    get_tier_idx(lru, type), list, &isolated);

		total_scanned += scanned;
		if (isolated)
			break;
		if (!scanned)
			type = !type;
	}

	return total_scanned;
}

static void lru_gen_eviction(struct flow_lru *lru, struct flow_piece *piece)
{
	const unsigned int refs = piece_lru_refs(piece);

	lru->evicted[piece->type][piece_tier(piece)] += piece->nr_pages;

	piece->shadow_token = (lru->min_seq[piece->type] << LRU_REFS_WIDTH) |
			      (refs ? refs - 1 : 0);
	piece->shadow_workingset = piece->workingset;
	piece->has_shadow = true;

	clear_refs(piece);
	piece->workingset = false;
	piece->active = false;
}

/* The last look before a piece is moved out. Returns true if it is gone. */
static bool shrink_piece(struct flow_lru *lru, struct flow_piece *piece,
			 struct flow_lru_control *sc)
{
	if (piece->accessed) {
		piece->accessed = false;
		if (lru_gen_set_refs(piece))
			piece->active = true;
		return false;
	}

	if (!sc->evict(sc->context, piece))
		return false;

	lru_gen_eviction(lru, piece);
	sc->nr_reclaimed += piece->nr_pages;

	return true;
}

static void putback_piece(struct flow_lru *lru, struct flow_piece *piece)
{
	/* Do not offer it again right away. */
	if (lru_gen_piece_seq(lru, piece) == lru->min_seq[piece->type]) {
		clear_refs(piece);
		piece->active = true;
	}

	lru_gen_add_piece(lru, piece);
}

static unsigned long evict_pieces(struct flow_lru *lru, unsigned long nr_to_scan,
				  struct flow_lru_control *sc)
{
	struct flow_link list, rejected;
	unsigned long scanned;

	link_init(&list);
	link_init(&rejected);

	try_to_inc_min_seq(lru, sc->swappiness);
	scanned = isolate_pieces(lru, nr_to_scan, sc->swappiness, &list);
	if (scanned)
		try_to_inc_min_seq(lru, sc->swappiness);

	while (!link_empty(&list)) {
		struct flow_piece *piece = last_piece(&list);

		link_del(&piece->link);
		if (!shrink_piece(lru, piece, sc))
			link_add_head(&piece->link, &rejected);
	}

	while (!link_empty(&rejected)) {
		struct flow_piece *piece = last_piece(&rejected);

		link_del(&piece->link);
		putback_piece(lru, piece);
	}

	return scanned;
}

static unsigned long evictable_size(const struct flow_lru *lru, unsigned int swappiness)
{
	unsigned long total = 0;

	for (int type = min_type(swappiness); type < FLOW_LRU_NR_TYPES; type++) {
		for (unsigned long seq = lru->min_seq[type]; seq <= lru->max_seq; seq++) {
			const long size = lru->nr_pages[lru_gen_from_seq(seq)][type];

			if (size > 0)
				total += size;
		}
	}

	return total;
}

void flow_lru_shrink(struct flow_lru *lru, struct flow_lru_control *sc)
{
	long nr_to_scan = evictable_size(lru, sc->swappiness) >> sc->priority;

	while (nr_to_scan > 0) {
		const bool should_age = should_run_aging(lru, sc);
		unsigned long delta;

		if (should_age)
			flow_lru_age(lru, sc->swappiness, sc->now);

		delta = evict_pieces(lru, min_ul(nr_to_scan, MIN_LRU_BATCH), sc);
		if (!delta || sc->nr_reclaimed >= sc->nr_to_reclaim || should_age)
			break;

		nr_to_scan -= delta;
	}
}

static int fls_ul(unsigned long value)
{
	return value ? 8 * (int)sizeof(value) - __builtin_clzl(value) : 0;
}

void flow_lru_set_initial_priority(const struct flow_lru *lru, struct flow_lru_control *sc)
{
	unsigned long reclaimable = 0;

	if (sc->priority != DEF_PRIORITY || sc->nr_to_reclaim < MIN_LRU_BATCH)
		return;

	/* the generations that the original calls inactive */
	for (int type = min_type(sc->swappiness); type < FLOW_LRU_NR_TYPES; type++) {
		for (unsigned long seq = lru->min_seq[type]; seq + MIN_NR_GENS <= lru->max_seq; seq++) {
			const long size = lru->nr_pages[lru_gen_from_seq(seq)][type];

			if (size > 0)
				reclaimable += size;
		}
	}

	sc->priority = fls_ul(reclaimable) - 1 - fls_ul(sc->nr_to_reclaim - 1);
	if (sc->priority < DEF_PRIORITY / 2)
		sc->priority = DEF_PRIORITY / 2;
	if (sc->priority > DEF_PRIORITY)
		sc->priority = DEF_PRIORITY;
}

bool flow_lru_is_reclaimable(const struct flow_lru *lru, const struct flow_lru_control *sc,
			     uint64_t min_ttl)
{
	const unsigned long min_seq = evictable_min_seq(lru, sc->swappiness);

	if (!(evictable_size(lru, sc->swappiness) >> sc->priority))
		return false;

	return lru->timestamps[lru_gen_from_seq(min_seq)] + min_ttl < sc->now;
}

/*
 * Coming and going
 */

static bool lru_gen_test_recent(const struct flow_lru *lru, unsigned long token)
{
	const unsigned long seq = token >> LRU_REFS_WIDTH;
	const unsigned long distance = lru->max_seq > seq ? lru->max_seq - seq : seq - lru->max_seq;

	return distance < MAX_NR_GENS;
}

void flow_lru_refault(struct flow_lru *lru, struct flow_piece *piece)
{
	unsigned int refs;

	if (!piece->has_shadow)
		return;
	piece->has_shadow = false;

	if (!lru_gen_test_recent(lru, piece->shadow_token))
		return;

	refs = (piece->shadow_token & MAX_REFS) + 1;
	lru->refaulted[piece->type][lru_tier_from_refs(refs, piece->shadow_workingset)] +=
		piece->nr_pages;

	if (piece->shadow_workingset)
		piece->workingset = true;
	else
		piece->refs = refs - 1;
}

void flow_lru_add(struct flow_lru *lru, struct flow_piece *piece)
{
	if (piece->workingset)
		piece->active = true;
	else if (!piece->referenced)
		flow_lru_mark_accessed(piece);

	lru_gen_add_piece(lru, piece);
}

void flow_lru_remove(struct flow_lru *lru, struct flow_piece *piece)
{
	if (piece->gen >= 0)
		lru_gen_del_piece(lru, piece);
}

/*
 * Joins the oldest generation to the next one. Unlike inc_min_seq(), it keeps the
 * order and what is known about the use of each piece.
 */
static void join_oldest_gens(struct flow_lru *lru, int type)
{
	const int old_gen = lru_gen_from_seq(lru->min_seq[type]);
	const int next_gen = lru_gen_from_seq(lru->min_seq[type] + 1);
	struct flow_link *head = &lru->pieces[old_gen][type];

	while (!link_empty(head)) {
		struct flow_piece *piece = (struct flow_piece *)head->next;

		link_del(&piece->link);
		if (piece->gen != old_gen) {
			/* It was used and belongs to a newer one already. */
			link_add_head(&piece->link, &lru->pieces[piece->gen][type]);
			continue;
		}

		lru_gen_update_size(lru, piece, old_gen, next_gen);
		piece->gen = next_gen;
		link_add_tail(&piece->link, &lru->pieces[next_gen][type]);
	}

	reset_ctrl_pos(lru, type);
	lru->min_seq[type]++;
}

void flow_lru_age_early(struct flow_lru *lru, unsigned int swappiness, uint64_t now)
{
	for (int type = 0; type < FLOW_LRU_NR_TYPES; type++) {
		if (get_nr_gens(lru, type) == MAX_NR_GENS)
			join_oldest_gens(lru, type);
	}

	flow_lru_age(lru, swappiness, now);
}

void flow_lru_moved_out(struct flow_lru *lru, struct flow_piece *piece)
{
	isolate_piece(lru, piece);
	lru_gen_eviction(lru, piece);
}

void flow_lru_set_type(struct flow_lru *lru, struct flow_piece *piece, enum flow_lru_type type)
{
	const bool listed = piece->gen >= 0;

	if (piece->type == type)
		return;

	if (listed)
		lru_gen_del_piece(lru, piece);
	piece->type = type;
	if (listed)
		lru_gen_add_piece(lru, piece);
}

void flow_lru_init_piece(struct flow_piece *piece, enum flow_lru_type type,
			 unsigned long nr_pages)
{
	*piece = (struct flow_piece){ .type = type, .nr_pages = nr_pages, .gen = -1 };
}

void flow_lru_init(struct flow_lru *lru, uint64_t now)
{
	memset(lru, 0, sizeof(*lru));
	lru->max_seq = MIN_NR_GENS + 1;

	for (int gen = 0; gen < MAX_NR_GENS; gen++) {
		lru->timestamps[gen] = now;
		for (int type = 0; type < FLOW_LRU_NR_TYPES; type++)
			link_init(&lru->pieces[gen][type]);
	}
}
