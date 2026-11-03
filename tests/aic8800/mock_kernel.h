/* Host stand-in for the marked regions of aic8800_fdrv/rwnx_rx.c. */
#ifndef MOCK_KERNEL_H
#define MOCK_KERNEL_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef unsigned int gfp_t;

#define GFP_KERNEL 0u
#define GFP_ATOMIC 1u
#define KERNEL_VERSION(a, b, c) (((a) << 16) + ((b) << 8) + (c))
#define LINUX_VERSION_CODE KERNEL_VERSION(6, 12, 0)
#define MAC_ADDR_LEN 6
#define PF_DEFRAG_DEAD 0xff

#define roundup(x, y) ((((x) + ((y) - 1)) / (y)) * (y))
#define min_t(type, x, y) \
	({ type pf_min_a__ = (type)(x); type pf_min_b__ = (type)(y); \
	   pf_min_a__ < pf_min_b__ ? pf_min_a__ : pf_min_b__; })

#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))
#define from_timer(var, callback_timer, timer_fieldname) \
	container_of(callback_timer, typeof(*(var)), timer_fieldname)

static inline void mock_pr(const char *fmt, ...)
{
	(void)fmt;
}
#define pr_debug(...) mock_pr(__VA_ARGS__)
#define printk(...) mock_pr(__VA_ARGS__)
#define pr_warn_ratelimited(...) mock_pr(__VA_ARGS__)

struct list_head {
	struct list_head *next;
	struct list_head *prev;
};

static inline void INIT_LIST_HEAD(struct list_head *list)
{
	list->next = list;
	list->prev = list;
}

static inline void list_add_tail(struct list_head *entry, struct list_head *head)
{
	struct list_head *prev = head->prev;

	head->prev = entry;
	entry->next = head;
	entry->prev = prev;
	prev->next = entry;
}

static inline void list_del_init(struct list_head *entry)
{
	entry->next->prev = entry->prev;
	entry->prev->next = entry->next;
	INIT_LIST_HEAD(entry);
}

struct sk_buff {
	unsigned char *head;
	unsigned char *data;
	u32 len;
	u32 tail;
	u32 end;
	struct sk_buff *next;
};

struct sk_buff_head {
	struct sk_buff *first;
	u32 qlen;
};

typedef struct {
	int held;
} spinlock_t;

struct rwnx_hw {
	struct list_head defrag_list;
	spinlock_t defrag_lock;
};

struct timer_list {
	void (*function)(struct timer_list *t);
	unsigned long data;
	int pending;
	int firing;
};

struct defrag_ctrl_info {
	struct list_head list;
	u8 sta_idx;
	u8 tid;
	u16 sn;
	u8 next_fn;
	u16 frm_len;
	struct sk_buff *skb;
	struct timer_list defrag_timer;
	struct rwnx_hw *rwnx_hw;
};

struct rwnx_vif {
	int present;
};

enum { MOCK_SLOTS = 128 };

struct mock_slot {
	void *p;
	size_t n;
	int live;
};

struct mock_region {
	unsigned char *p;
	size_t n;
	int live;
};

static int mock_live_obj;
static int mock_live_skb;
static int mock_obj_frees;
static int mock_skb_frees;
static int mock_skb_allocs;
static int mock_skb_puts;
static int mock_touch_after_free;
static int mock_sync_ran;
static int mock_spins_held;
static int mock_vif_present = 1;
static struct rwnx_vif mock_vif = { 1 };
static struct list_head mock_poison = { &mock_poison, &mock_poison };
static struct timer_list *mock_deferred;
static struct mock_slot mock_objs[MOCK_SLOTS];
static struct mock_slot mock_skbs[MOCK_SLOTS];
static struct mock_region mock_regions[MOCK_SLOTS];
static void *mock_quar[MOCK_SLOTS];
static int mock_quar_n;
static int mock_quar_done;

static void mock_release(void)
{
	int i;

	if (mock_quar_done)
		return;
	mock_quar_done = 1;
	for (i = 0; i < mock_quar_n; i++)
		free(mock_quar[i]);
	mock_quar_n = 0;
}

static int mock_ptr_in_dead_obj(const void *p)
{
	const unsigned char *c = p;
	int i;

	for (i = 0; i < MOCK_SLOTS; i++) {
		const unsigned char *base;

		if (mock_objs[i].live || !mock_objs[i].p)
			continue;
		base = mock_objs[i].p;
		if (c >= base && c < base + mock_objs[i].n)
			return 1;
	}
	return 0;
}

static inline int list_empty(const struct list_head *head)
{
	if (mock_ptr_in_dead_obj(head))
		mock_touch_after_free++;
	return head->next == head;
}

static void mock_region_add(unsigned char *p, size_t n)
{
	int i;

	for (i = 0; i < MOCK_SLOTS; i++) {
		if (mock_regions[i].live)
			continue;
		mock_regions[i].p = p;
		mock_regions[i].n = n;
		mock_regions[i].live = 1;
		return;
	}
	fprintf(stderr, "region table full\n");
	abort();
}

static void mock_region_kill(unsigned char *p)
{
	int i;

	for (i = 0; i < MOCK_SLOTS; i++) {
		if (mock_regions[i].live && mock_regions[i].p == p) {
			mock_regions[i].live = 0;
			return;
		}
	}
}

static int mock_span_ok(const void *p, size_t n)
{
	const unsigned char *c = p;
	int i;

	if (n == 0)
		return 1;
	for (i = 0; i < MOCK_SLOTS; i++) {
		struct mock_region *r = &mock_regions[i];
		size_t off;

		if (!r->live || c < r->p)
			continue;
		off = (size_t)(c - r->p);
		if (off <= r->n && n <= r->n - off)
			return 1;
	}
	return 0;
}

static void *pf_checked_memcpy(void *dst, const void *src, size_t n)
{
	if (!mock_span_ok(dst, n) || !mock_span_ok(src, n)) {
		fprintf(stderr, "memcpy out of range (%zu bytes)\n", n);
		abort();
	}
	return __builtin_memcpy(dst, src, n);
}
#define memcpy pf_checked_memcpy

static void *kzalloc(size_t size, gfp_t flags)
{
	void *p;
	int i;

	(void)flags;
	p = calloc(1, size ? size : 1);
	if (!p)
		abort();
	for (i = 0; i < MOCK_SLOTS; i++) {
		if (mock_objs[i].p)
			continue;
		mock_objs[i].p = p;
		mock_objs[i].n = size;
		mock_objs[i].live = 1;
		mock_live_obj++;
		return p;
	}
	fprintf(stderr, "object table full\n");
	abort();
}

static void kfree(void *p)
{
	int i;

	if (!p)
		return;
	for (i = 0; i < MOCK_SLOTS; i++) {
		struct defrag_ctrl_info *d;

		if (mock_objs[i].p != p)
			continue;
		if (!mock_objs[i].live) {
			fprintf(stderr, "double kfree %p\n", p);
			abort();
		}
		mock_objs[i].live = 0;
		mock_live_obj--;
		mock_obj_frees++;
		if (mock_objs[i].n == sizeof(struct defrag_ctrl_info)) {
			d = p;
			d->list.next = &mock_poison;
			d->list.prev = &mock_poison;
			mock_poison.next = &d->list;
			mock_poison.prev = &d->list;
		}
		if (mock_quar_n >= MOCK_SLOTS)
			abort();
		mock_quar[mock_quar_n++] = p;
		return;
	}
	fprintf(stderr, "kfree of unknown %p\n", p);
	abort();
}

static struct sk_buff *__dev_alloc_skb(unsigned int size, gfp_t flags)
{
	struct sk_buff *skb;
	int i;

	(void)flags;
	skb = calloc(1, sizeof(*skb));
	if (!skb)
		abort();
	skb->head = calloc(1, size ? size : 1);
	if (!skb->head)
		abort();
	skb->data = skb->head;
	skb->len = 0;
	skb->tail = 0;
	skb->end = size;
	mock_region_add(skb->head, size);
	for (i = 0; i < MOCK_SLOTS; i++) {
		if (mock_skbs[i].p)
			continue;
		mock_skbs[i].p = skb;
		mock_skbs[i].n = size;
		mock_skbs[i].live = 1;
		mock_live_skb++;
		mock_skb_allocs++;
		return skb;
	}
	fprintf(stderr, "skb table full\n");
	abort();
}

static void dev_kfree_skb(struct sk_buff *skb)
{
	int i;

	if (!skb)
		return;
	for (i = 0; i < MOCK_SLOTS; i++) {
		if (mock_skbs[i].p != skb)
			continue;
		if (!mock_skbs[i].live) {
			fprintf(stderr, "double dev_kfree_skb %p\n", (void *)skb);
			abort();
		}
		mock_skbs[i].live = 0;
		mock_live_skb--;
		mock_skb_frees++;
		mock_region_kill(skb->head);
		free(skb->head);
		skb->head = NULL;
		skb->data = NULL;
		free(skb);
		return;
	}
	fprintf(stderr, "dev_kfree_skb of unknown %p\n", (void *)skb);
	abort();
}

static unsigned char *skb_put(struct sk_buff *skb, unsigned int len)
{
	unsigned char *tail;

	mock_skb_puts++;
	if (len > skb->end - skb->tail) {
		fprintf(stderr, "skb_put overflow\n");
		abort();
	}
	tail = skb->head + skb->tail;
	skb->tail += len;
	skb->len += len;
	return tail;
}

static unsigned char *skb_pull(struct sk_buff *skb, unsigned int len)
{
	if (len > skb->len)
		return NULL;
	skb->data += len;
	skb->len -= len;
	return skb->data;
}

static u32 skb_tailroom(const struct sk_buff *skb)
{
	return skb->end - skb->tail;
}

static void __skb_queue_tail(struct sk_buff_head *list, struct sk_buff *skb)
{
	struct sk_buff *p;

	skb->next = NULL;
	if (!list->first) {
		list->first = skb;
		list->qlen = 1;
		return;
	}
	p = list->first;
	while (p->next)
		p = p->next;
	p->next = skb;
	list->qlen++;
}

static void spin_lock_bh(spinlock_t *lock)
{
	if (lock->held) {
		fprintf(stderr, "spinlock re-locked\n");
		abort();
	}
	lock->held = 1;
	mock_spins_held++;
}

static void spin_unlock_bh(spinlock_t *lock)
{
	if (!lock->held || mock_spins_held <= 0) {
		fprintf(stderr, "spinlock unlock while free\n");
		abort();
	}
	lock->held = 0;
	mock_spins_held--;
}

static void timer_setup(struct timer_list *t, void (*fn)(struct timer_list *),
			unsigned int flags)
{
	(void)flags;
	t->function = fn;
	t->pending = 0;
	t->firing = 0;
}

static int mod_timer(struct timer_list *t, unsigned long expires)
{
	(void)expires;
	t->pending = 1;
	return 0;
}

/* Does not wait for a callback already running on another CPU. */
__attribute__((unused)) static int del_timer(struct timer_list *t)
{
	t->pending = 0;
	if (t->firing)
		mock_deferred = t;
	return 0;
}

/* Waits: a firing callback runs before this returns, and the lock is not held. */
__attribute__((unused)) static int del_timer_sync(struct timer_list *t)
{
	if (mock_spins_held) {
		fprintf(stderr, "del_timer_sync while a spinlock is held\n");
		abort();
	}
	t->pending = 0;
	mock_deferred = NULL;
	if (t->firing) {
		t->firing = 0;
		mock_sync_ran++;
		if (t->function)
			t->function(t);
	}
	return 0;
}

__attribute__((unused)) static int timer_pending(const struct timer_list *t)
{
	return t->pending;
}

static void mock_run_deferred_timer(void)
{
	struct timer_list *t = mock_deferred;

	if (!t)
		return;
	mock_deferred = NULL;
	t->pending = 0;
	if (t->firing) {
		t->firing = 0;
		if (t->function)
			t->function(t);
	}
}

static struct rwnx_vif *rwnx_rx_get_vif(struct rwnx_hw *hw, u8 idx)
{
	(void)hw;
	(void)idx;
	if (!mock_vif_present)
		return NULL;
	return &mock_vif;
}

#endif
