/*
 * SPDX-FileCopyrightText: Copyright (c) 2027 Galih Tama <galpt@v.recipes>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "flow_vram.h"

#include <stdlib.h>

#define NR_BUCKETS		1024	/* a power of two */

#define SWAPPINESS		60	/* the default of Linux */

/* Memory that was used within this time is never given up. */
#define MIN_TTL_MS		1000

/*
 * A new generation starts this often. Linux leaves that to user space, and else
 * waits until memory runs short. What the program used last would not be known then.
 */
#define AGING_INTERVAL_MS	1200

/* This much is on its way at a time. */
#define MAX_MOVING_BYTES	(256ull << 20)

/*
 * Each move holds up the pictures, and a longer one more so. They go one at a time,
 * with a pause after each.
 */
#define MIN_PAUSE_MS		25
#define PAUSE_PER_MB_MS		2

/* What should stay free. The driver does not move anything into the last 64 MB. */
#define RESERVE_BYTES		(96ull << 20)

/* How long the driver gets to move a piece in, and how long to wait after that */
#define MOVE_TIMEOUT_MS		2000
#define MAX_BACKOFF_SHIFT	5

/* After this many pieces were refused in a row, it is not about the single pieces. */
#define MAX_REFUSALS		3

/*
 * A piece that came back stays at least this long. If it was needed again soon after
 * it left, it stays longer, and twice as long each further time. To bring back a page
 * costs Linux little, but a piece here holds up the pictures.
 */
#define STAY_MS			3000
#define BOUNCED_STAY_MS		10000
#define MAX_BOUNCES		6
#define BOUNCE_MS		30000

/* What the driver could not take is not offered again for this long, doubled each time. */
#define KEEP_MS			30000
#define MAX_KEEP_SHIFT		6

/*
 * MGLRU looks at pages, and a piece has many. Flow calls it in use if more than one of
 * this many parts is, as the kernel judges a table of pages (suitable_to_scan()). The
 * kernel takes 8, but the card tells the use of 2 MB at a time, and a piece shares its
 * first and last 2 MB with others.
 */
#define IN_USE_SHARE		4

#define PRIORITY_OUT		0.0f
#define PRIORITY_NORMAL		0.5f	/* of what the GPU only reads */
#define PRIORITY_RAISE		0.1f

struct flow_vram_piece {
	struct flow_piece lru;			/* must come first */
	struct flow_vram_piece *next_by_memory;
	struct flow_vram_piece *next_by_address;
	struct flow_vram_piece *next_wanted;	/* from the hottest to the coldest */
	struct flow_vram_piece *next_queued;
	uint64_t memory;
	uint64_t address;
	uint64_t size;
	float app_priority;			/* what the program asked for */
	float priority;				/* what the driver was told last */

	uint64_t left_at;			/* when it was moved out last, or 0 */
	uint64_t stays_until;
	unsigned int bounces;

	uint64_t requested_at;			/* 0 if it was not asked to come back */
	uint64_t retry_at;
	unsigned int refusals;

	uint64_t kept_until;			/* not offered again before that */
	bool barely_used;			/* by less than IN_USE_SHARE asks for */
	unsigned int keeps;			/* how often the driver left it where it is */
};

struct flow_vram {
	struct flow_lru lru;
	struct flow_vram_piece *by_memory[NR_BUCKETS];
	struct flow_vram_piece *by_address[NR_BUCKETS];
	struct flow_vram_piece *queue;		/* asked for, but the driver was not told yet */
	uint64_t next_step_at;
	flow_vram_set_priority_fn set_priority;
	void *context;
	uint64_t updated_at;
	uint64_t aged_at;
	int reclaim_priority;			/* of the next pass */
	float highest_wanted;			/* the priority of what needs room */
	bool passed_over;			/* the driver took what was not offered */
	uint64_t retry_at;
	unsigned int refusals;			/* since the last success */
	struct flow_vram_stats stats;
};

static size_t bucket_of(uint64_t key)
{
	return (key * 0x9E3779B97F4A7C15ull) >> 54;
}

static struct flow_vram_piece *find_by_memory(const struct flow_vram *vram, uint64_t memory)
{
	struct flow_vram_piece *piece = vram->by_memory[bucket_of(memory)];

	while (piece && piece->memory != memory)
		piece = piece->next_by_memory;

	return piece;
}

static struct flow_vram_piece *find_by_address(const struct flow_vram *vram, uint64_t address)
{
	struct flow_vram_piece *piece = vram->by_address[bucket_of(address)];

	while (piece && piece->address != address)
		piece = piece->next_by_address;

	return piece;
}

static void tell_priority(struct flow_vram *vram, struct flow_vram_piece *piece, float priority)
{
	if (piece->priority == priority)
		return;

	piece->priority = priority;
	vram->set_priority(vram->context, piece->memory, priority);
}

static void unqueue(struct flow_vram *vram, struct flow_vram_piece *piece)
{
	struct flow_vram_piece **link = &vram->queue;

	while (*link && *link != piece)
		link = &(*link)->next_queued;
	if (*link)
		*link = piece->next_queued;
}

/*
 * Pieces that come and go
 */

struct flow_vram *flow_vram_create(flow_vram_set_priority_fn set_priority, void *context,
				   uint64_t now)
{
	struct flow_vram *vram = calloc(1, sizeof(*vram));

	if (!vram)
		return NULL;

	flow_lru_init(&vram->lru, now);
	vram->set_priority = set_priority;
	vram->context = context;
	vram->updated_at = vram->aged_at = now;
	vram->reclaim_priority = DEF_PRIORITY;

	return vram;
}

void flow_vram_destroy(struct flow_vram *vram)
{
	if (!vram)
		return;

	for (size_t i = 0; i < NR_BUCKETS; i++) {
		struct flow_vram_piece *piece = vram->by_memory[i];

		while (piece) {
			struct flow_vram_piece *next = piece->next_by_memory;

			free(piece);
			piece = next;
		}
	}

	free(vram);
}

bool flow_vram_add(struct flow_vram *vram, uint64_t memory, uint64_t address, uint64_t size,
		   float priority)
{
	struct flow_vram_piece *piece = calloc(1, sizeof(*piece));
	struct flow_vram_piece **bucket;

	if (!piece)
		return false;

	flow_lru_init_piece(&piece->lru,
			    priority > PRIORITY_NORMAL ? FLOW_LRU_WRITTEN : FLOW_LRU_LOADED,
			    (size + FLOW_LRU_PAGE_SIZE - 1) / FLOW_LRU_PAGE_SIZE);
	piece->memory = memory;
	piece->address = address;
	piece->size = size;
	piece->app_priority = piece->priority = priority;

	bucket = &vram->by_memory[bucket_of(memory)];
	piece->next_by_memory = *bucket;
	*bucket = piece;

	bucket = &vram->by_address[bucket_of(address)];
	piece->next_by_address = *bucket;
	*bucket = piece;

	return true;
}

void flow_vram_remove(struct flow_vram *vram, uint64_t memory)
{
	struct flow_vram_piece *piece = find_by_memory(vram, memory);
	struct flow_vram_piece **link;

	if (!piece)
		return;

	for (link = &vram->by_memory[bucket_of(memory)]; *link != piece;)
		link = &(*link)->next_by_memory;
	*link = piece->next_by_memory;

	for (link = &vram->by_address[bucket_of(piece->address)]; *link != piece;)
		link = &(*link)->next_by_address;
	*link = piece->next_by_address;

	unqueue(vram, piece);
	flow_lru_remove(&vram->lru, &piece->lru);
	free(piece);
}

void flow_vram_set_written(struct flow_vram *vram, uint64_t memory)
{
	struct flow_vram_piece *piece = find_by_memory(vram, memory);

	if (piece)
		flow_lru_set_type(&vram->lru, &piece->lru, FLOW_LRU_WRITTEN);
}

void flow_vram_set_app_priority(struct flow_vram *vram, uint64_t memory, float priority)
{
	struct flow_vram_piece *piece = find_by_memory(vram, memory);

	if (piece)
		piece->app_priority = piece->priority = priority;
}

/*
 * Moving
 */

static bool evict(void *context, struct flow_piece *lru_piece)
{
	struct flow_vram *vram = context;
	struct flow_vram_piece *piece = (struct flow_vram_piece *)lru_piece;

	if (vram->updated_at < piece->stays_until || vram->updated_at < piece->kept_until ||
	    piece->app_priority > vram->highest_wanted)
		return false;

	piece->left_at = vram->updated_at;
	tell_priority(vram, piece, PRIORITY_OUT);
	vram->stats.moved_out++;

	return true;
}

/*
 * Gives up idle memory as kswapd does, in passes that try harder each time. Once a
 * pass has started a new generation, the next one has to wait for a new list: Without
 * news of what is in use, it would take all that the last pass looked at for idle.
 * Returns the bytes that were given up.
 */
static uint64_t make_room(struct flow_vram *vram, uint64_t bytes, uint64_t now)
{
	const unsigned long max_seq = vram->lru.max_seq;
	struct flow_lru_control sc = {
		.now = now,
		.swappiness = SWAPPINESS,
		.priority = vram->reclaim_priority,
		.nr_to_reclaim = (bytes + FLOW_LRU_PAGE_SIZE - 1) / FLOW_LRU_PAGE_SIZE,
		.evict = evict,
		.context = vram,
	};

	flow_lru_set_initial_priority(&vram->lru, &sc);
	do {
		if (flow_lru_is_reclaimable(&vram->lru, &sc, MIN_TTL_MS))
			flow_lru_shrink(&vram->lru, &sc);
	} while (sc.nr_reclaimed < sc.nr_to_reclaim && vram->lru.max_seq == max_seq &&
		 --sc.priority > 0);

	/* The next look goes on where this one ended, unless all was tried. */
	if (sc.priority < 1 || sc.nr_reclaimed >= sc.nr_to_reclaim) {
		vram->reclaim_priority = DEF_PRIORITY;
		vram->stats.nothing_idle += sc.nr_reclaimed < sc.nr_to_reclaim;
	} else {
		vram->reclaim_priority = sc.priority;
	}

	return (uint64_t)sc.nr_reclaimed * FLOW_LRU_PAGE_SIZE;
}

/* The time to wait after this many refusals */
static uint64_t backoff(unsigned int refusals)
{
	const unsigned int shift = refusals < MAX_BACKOFF_SHIFT ? refusals : MAX_BACKOFF_SHIFT;

	return (uint64_t)MOVE_TIMEOUT_MS << shift;
}

static void end_request(struct flow_vram_piece *piece)
{
	piece->requested_at = 0;
	piece->refusals = 0;
	piece->retry_at = 0;
}

static void check_refusal(struct flow_vram *vram, struct flow_vram_piece *piece, uint64_t now)
{
	if (!piece->requested_at || now - piece->requested_at < MOVE_TIMEOUT_MS)
		return;

	unqueue(vram, piece);
	tell_priority(vram, piece, piece->app_priority);
	piece->requested_at = 0;
	/* One that is refused again and again says nothing about the others. */
	if (!piece->refusals)
		vram->refusals++;
	piece->retry_at = now + backoff(piece->refusals++);
	if (vram->refusals > MAX_REFUSALS)
		vram->retry_at = now + backoff(vram->refusals - MAX_REFUSALS);
	vram->stats.refused++;
}

/*
 * Is this piece worth more than the other one? Programs and the layers for Windows
 * games give a higher priority to what the GPU draws into, which is far slower in
 * system memory than what it only reads.
 */
static bool is_hotter(const struct flow_vram_piece *piece, const struct flow_vram_piece *other)
{
	if (piece->barely_used != other->barely_used)
		return other->barely_used;
	if (piece->app_priority != other->app_priority)
		return piece->app_priority > other->app_priority;
	if (piece->lru.type != other->lru.type)
		return piece->lru.type == FLOW_LRU_WRITTEN;
	if (piece->lru.shadow_workingset != other->lru.shadow_workingset)
		return piece->lru.shadow_workingset;

	return piece->size < other->size;
}

static void add_wanted(struct flow_vram_piece **wanted, struct flow_vram_piece *piece)
{
	while (*wanted && !is_hotter(piece, *wanted))
		wanted = &(*wanted)->next_wanted;

	piece->next_wanted = *wanted;
	*wanted = piece;
}

static uint64_t stay(const struct flow_vram_piece *piece)
{
	return piece->bounces ? (uint64_t)BOUNCED_STAY_MS << (piece->bounces - 1) : STAY_MS;
}

/* It is needed after it was moved out. Was that too soon? */
static void note_return(struct flow_vram_piece *piece, uint64_t now)
{
	if (!piece->left_at || now - piece->left_at > BOUNCE_MS)
		piece->bounces = 0;
	else if (piece->bounces < MAX_BOUNCES)
		piece->bounces++;
}

/* A piece that did not last in video memory before has to wait as long as it stays. */
static bool may_return(const struct flow_vram_piece *piece, uint64_t now)
{
	return !piece->bounces || now - piece->left_at >= stay(piece);
}

static float raised_priority(const struct flow_vram_piece *piece)
{
	const float raised = piece->app_priority + PRIORITY_RAISE;

	return raised > 1.0f ? 1.0f : raised;
}

static void request(struct flow_vram *vram, struct flow_vram_piece *piece, uint64_t now)
{
	struct flow_vram_piece **link = &vram->queue;

	while (*link)
		link = &(*link)->next_queued;

	piece->next_queued = NULL;
	*link = piece;
	piece->requested_at = now;
}

static uint64_t pause_after(const struct flow_vram_piece *piece)
{
	const uint64_t pause = (piece->size >> 20) * PAUSE_PER_MB_MS;

	return pause > MIN_PAUSE_MS ? pause : MIN_PAUSE_MS;
}

void flow_vram_step(struct flow_vram *vram, uint64_t now)
{
	struct flow_vram_piece *piece = vram->queue;

	if (!piece || now < vram->next_step_at)
		return;

	vram->queue = piece->next_queued;
	vram->next_step_at = now + pause_after(piece);
	tell_priority(vram, piece, raised_priority(piece));
}

/*
 * Asks for as much as may move at a time, or for one piece if it is larger. Room is
 * what is free, or was offered to the driver before.
 */
/* The bytes that the driver would move out for a piece of this priority. */
static uint64_t worth_less(const struct flow_vram *vram, float priority)
{
	uint64_t bytes = 0;

	for (size_t i = 0; i < NR_BUCKETS; i++)
		for (const struct flow_vram_piece *piece = vram->by_memory[i]; piece;
		     piece = piece->next_by_memory)
			if (piece->lru.gen >= 0 && !piece->keeps && piece->app_priority < priority)
				bytes += piece->size;

	return bytes;
}

static void request_wanted(struct flow_vram *vram, struct flow_vram_piece *wanted,
			   uint64_t moving, uint64_t room, uint64_t now)
{
	struct flow_vram_piece *piece;
	uint64_t total = moving;

	if (!wanted)
		return;
	vram->highest_wanted = wanted->app_priority;

	for (piece = wanted; piece && (!total || total + piece->size <= MAX_MOVING_BYTES);
	     piece = piece->next_wanted) {
		/* No room is made for what is barely used. */
		if (piece->barely_used && room < total + piece->size + RESERVE_BYTES)
			break;
		total += piece->size;
	}
	if (total == moving)
		return;

	if (room < total + RESERVE_BYTES)
		room += make_room(vram, total + RESERVE_BYTES - room, now);
	if (room >= total + RESERVE_BYTES)
		vram->reclaim_priority = DEF_PRIORITY;

	for (piece = wanted; piece && moving < total; piece = piece->next_wanted) {
		moving += piece->size;
		/* Without room, the driver moves out something that is worth less. */
		if (room < moving + RESERVE_BYTES &&
		    room + worth_less(vram, piece->app_priority) < moving + RESERVE_BYTES)
			break;
		if (!piece->refusals)
			note_return(piece, now);
		request(vram, piece, now);
	}
}

/*
 * The list
 */

/* It was offered to the driver, which has left it in video memory so far. */
static bool is_offered(const struct flow_vram_piece *piece)
{
	return piece->lru.gen < 0 && piece->lru.has_shadow && !piece->requested_at &&
	       piece->priority == PRIORITY_OUT;
}

static void update_in_video(struct flow_vram *vram, struct flow_vram_piece *piece, bool used,
			    uint64_t now)
{
	if (is_offered(piece) && !used)
		return;

	if (piece->lru.gen < 0) {
		if (piece->requested_at) {
			vram->stats.moved_in++;
			vram->refusals = 0;
		}
		if (piece->lru.has_shadow || piece->requested_at)
			piece->stays_until = now + stay(piece);
		unqueue(vram, piece);
		end_request(piece);
		flow_lru_refault(&vram->lru, &piece->lru);
		flow_lru_add(&vram->lru, &piece->lru);
	}

	/* While it stays, the driver should rather move out something else, too. */
	tell_priority(vram, piece, now < piece->stays_until ? raised_priority(piece) :
							      piece->app_priority);

	if (used)
		piece->lru.accessed = true;
}

static void update_in_system(struct flow_vram *vram, struct flow_vram_piece *piece, bool used,
			     uint64_t now)
{
	if (piece->lru.gen >= 0) {
		flow_lru_moved_out(&vram->lru, &piece->lru);
		piece->left_at = now;
		vram->passed_over = true;
	}
	piece->keeps = 0;

	check_refusal(vram, piece, now);

	/* Otherwise the driver would put it where room was made for something else. */
	if (!used && !piece->requested_at)
		tell_priority(vram, piece, PRIORITY_OUT);
}

/*
 * The driver took something else, although this was offered before, by flow or by the
 * game. So it cannot take this, and this makes no room. Like a page that could not be
 * reclaimed, it goes back.
 */
static void keep(struct flow_vram *vram, struct flow_vram_piece *piece, uint64_t now)
{
	piece->kept_until = now + ((uint64_t)KEEP_MS << piece->keeps);
	if (piece->keeps < MAX_KEEP_SHIFT)
		piece->keeps++;
	if (piece->lru.gen >= 0)
		return;

	piece->lru.has_shadow = false;
	flow_lru_add(&vram->lru, &piece->lru);
	tell_priority(vram, piece, piece->app_priority);
}

/* Returns the bytes that do not make room after all. */
static uint64_t keep_passed_over(struct flow_vram *vram, const struct flow_listed *listed,
				 size_t count, uint64_t last_update, uint64_t now)
{
	uint64_t bytes = 0;

	for (size_t i = 0; i < count; i++) {
		struct flow_vram_piece *piece = find_by_address(vram, listed[i].address);

		if (!piece || !listed[i].is_video || piece->priority != PRIORITY_OUT ||
		    piece->left_at >= last_update || now < piece->kept_until)
			continue;
		if (is_offered(piece))
			bytes += piece->size;
		keep(vram, piece, now);
	}

	return bytes;
}

static bool is_in_use(const struct flow_listed *listed)
{
	return listed->used_bytes > listed->size / IN_USE_SHARE;
}

void flow_vram_update(struct flow_vram *vram, const struct flow_listed *listed, size_t count,
		      uint64_t free_bytes, uint64_t now)
{
	const uint64_t last_update = vram->updated_at;
	const uint64_t elapsed = now - last_update;
	struct flow_vram_piece *wanted = NULL;
	uint64_t room = free_bytes;
	uint64_t moving = 0;

	vram->updated_at = now;
	vram->passed_over = false;

	for (size_t i = 0; i < count; i++) {
		struct flow_vram_piece *piece = find_by_address(vram, listed[i].address);
		const bool touched = listed[i].has_age && listed[i].age_ms <= elapsed;
		const bool used = touched && is_in_use(&listed[i]);

		if (!piece)
			continue;
		piece->barely_used = touched && !used;

		if (listed[i].is_video) {
			update_in_video(vram, piece, used, now);
			if (is_offered(piece))
				room += piece->size;
			continue;
		}

		update_in_system(vram, piece, touched, now);
		if (piece->requested_at)
			moving += piece->size;
		else if (touched && now >= piece->retry_at && may_return(piece, now))
			add_wanted(&wanted, piece);
	}

	if (vram->passed_over)
		room -= keep_passed_over(vram, listed, count, last_update, now);

	if (now >= vram->retry_at)
		request_wanted(vram, wanted, moving, room, now);

	/* This comes last, as it clears what the list told about the use. */
	if (now - vram->aged_at >= AGING_INTERVAL_MS) {
		vram->aged_at = now;
		flow_lru_age_early(&vram->lru, SWAPPINESS, now);
	}
}

const struct flow_vram_stats *flow_vram_get_stats(const struct flow_vram *vram)
{
	return &vram->stats;
}
