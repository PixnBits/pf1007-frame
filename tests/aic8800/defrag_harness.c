#include "mock_kernel.h"
#include "extracted.c"
#undef memcpy

#include <signal.h>
#include <string.h>
#include <unistd.h>

static void fail(const char *msg)
{
	fprintf(stderr, "FAIL %s\n", msg);
	exit(1);
}

static void expect(int cond, const char *msg)
{
	if (!cond)
		fail(msg);
}

static struct sk_buff *mkframe(const unsigned char *bytes, u32 n)
{
	struct sk_buff *skb = __dev_alloc_skb(n, GFP_ATOMIC);

	if (!skb)
		fail("frame alloc");
	memcpy(skb->data, bytes, n);
	skb_put(skb, n);
	return skb;
}

static void qinit(struct sk_buff_head *q)
{
	q->first = NULL;
	q->qlen = 0;
}

static void qdrain(struct sk_buff_head *q)
{
	struct sk_buff *s = q->first;

	while (s) {
		struct sk_buff *next = s->next;

		dev_kfree_skb(s);
		s = next;
	}
	q->first = NULL;
	q->qlen = 0;
}

static void hw_init(struct rwnx_hw *hw)
{
	memset(hw, 0, sizeof(*hw));
	INIT_LIST_HEAD(&hw->defrag_list);
}

static struct sk_buff *skb_room(u32 room, u32 len)
{
	struct sk_buff *skb;

	expect(len <= room, "skb_room len");
	skb = __dev_alloc_skb(room, GFP_ATOMIC);
	if (len)
		memset(skb->data, 0x5a, len);
	skb_put(skb, len);
	return skb;
}

static void append_case(u32 room, u32 src_len, u8 pull, int want_ok, const char *name)
{
	struct sk_buff *dst = skb_room(room, 0);
	struct sk_buff *src = skb_room(src_len > 0 ? src_len : 1, src_len);
	struct defrag_ctrl_info d;
	u32 len_before;
	u16 frm_before;
	int puts_before = mock_skb_puts;
	bool ok;

	memset(&d, 0, sizeof(d));
	d.skb = dst;
	d.frm_len = 0;
	d.next_fn = 1;
	len_before = dst->len;
	frm_before = d.frm_len;
	ok = pf_defrag_append(&d, src, pull);
	if (want_ok) {
		expect(ok == true, name);
		expect(dst->len == src_len - (u32)(pull - 8), name);
		expect((u32)d.frm_len == dst->len, name);
		expect(d.next_fn == 1, name);
		expect(dst->data[0] == 0x5a, name);
	} else {
		expect(ok == false, name);
		expect(dst->len == len_before, name);
		expect(d.frm_len == frm_before, name);
		expect(d.next_fn == PF_DEFRAG_DEAD, name);
		expect(mock_skb_puts == puts_before, name);
	}
	dev_kfree_skb(dst);
	dev_kfree_skb(src);
	printf("%s\n", name);
}

static void fill_sub(unsigned char *p, unsigned char da, unsigned char sa,
		     unsigned short sublen, unsigned char a, unsigned char b)
{
	memset(p, 0, 14u + sublen);
	memset(p, da, 6);
	memset(p + 6, sa, 6);
	p[12] = (unsigned char)(sublen >> 8);
	p[13] = (unsigned char)sublen;
	memset(p + 14, 0xaa, 6);
	p[20] = a;
	p[21] = b;
	(void)sublen;
}

static void check_sub(struct sk_buff *skb, unsigned char da, unsigned char sa,
		      unsigned char a, unsigned char b)
{
	expect(skb->len == 14, "subframe length");
	expect(skb->data[0] == da && skb->data[5] == da, "subframe da");
	expect(skb->data[6] == sa && skb->data[11] == sa, "subframe sa");
	expect(skb->data[12] == a && skb->data[13] == b, "subframe payload");
}

static void run_amsdu(struct sk_buff *skb, struct sk_buff_head *q)
{
	struct rwnx_hw hw;

	hw_init(&hw);
	qinit(q);
	rwnx_rxdata_process_amsdu(&hw, skb, 0, q);
}

int main(void)
{
	struct rwnx_hw hw;
	struct defrag_ctrl_info *d;
	struct sk_buff *delivered;
	struct sk_buff *frame;
	struct sk_buff_head q;
	unsigned char buf[64];
	int frees;
	int allocs;

	alarm(5);
	atexit(mock_release);

	append_case(64, 64, 8, 1, "append exact fit ok");
	append_case(64, 65, 8, 0, "append one byte over ok");
	append_case(2000, 0, 9, 0, "append wrapped length ok");
	append_case(2000, 2001, 8, 0, "append 2000 overflow guarded ok");
	expect(mock_live_skb == 0, "append skb leak");

	hw_init(&hw);
	frees = mock_skb_frees;
	d = kzalloc(sizeof(*d), GFP_ATOMIC);
	d->skb = skb_room(32, 8);
	d->rwnx_hw = &hw;
	d->next_fn = 1;
	list_add_tail(&d->list, &hw.defrag_list);
	timer_setup(&d->defrag_timer, defrag_timeout_cb, 0);
	mod_timer(&d->defrag_timer, 0);
	defrag_timeout_cb(&d->defrag_timer);
	expect(list_empty(&hw.defrag_list), "timeout left an entry listed");
	expect(mock_live_obj == 0, "timeout leaked the entry");
	expect(mock_live_skb == 0, "timeout leaked the skb");
	expect(mock_obj_frees == 1, "timeout entry free count");
	expect(mock_skb_frees == frees + 1, "timeout skb free count");
	expect(mock_touch_after_free == 0, "timeout touched a freed entry");
	printf("timeout callback first ok\n");

	hw_init(&hw);
	d = kzalloc(sizeof(*d), GFP_ATOMIC);
	d->skb = skb_room(32, 4);
	d->rwnx_hw = &hw;
	d->next_fn = 2;
	list_add_tail(&d->list, &hw.defrag_list);
	timer_setup(&d->defrag_timer, defrag_timeout_cb, 0);
	mod_timer(&d->defrag_timer, 0);
	d->defrag_timer.firing = 1;
	frees = mock_skb_frees;
	spin_lock_bh(&hw.defrag_lock);
	delivered = pf_defrag_take(&hw, d);
	mock_run_deferred_timer();
	expect(mock_sync_ran == 1, "take did not wait for the firing callback");
	expect(!hw.defrag_lock.held, "lock still held after take");
	expect(list_empty(&hw.defrag_list), "take left an entry listed");
	expect(mock_live_obj == 0, "take leaked the entry");
	expect(mock_obj_frees == 2, "take entry free count");
	expect(mock_skb_frees == frees, "callback freed the delivered skb");
	expect(mock_live_skb == 1, "delivered skb missing");
	expect(mock_touch_after_free == 0, "callback touched the entry after kfree");
	expect(delivered->len == 4, "delivered length");
	dev_kfree_skb(delivered);
	expect(mock_skb_frees == frees + 1, "delivered skb free count");
	expect(mock_live_skb == 0, "delivered skb leak");
	printf("timeout take while firing ok\n");

	memset(buf, 0, sizeof(buf));
	fill_sub(buf, 0x11, 0x22, 8, 0xab, 0xcd);
	fill_sub(buf + 24, 0x33, 0x44, 8, 0x08, 0x00);
	frame = mkframe(buf, 46);
	run_amsdu(frame, &q);
	expect(q.qlen == 2, "two subframes");
	check_sub(q.first, 0x11, 0x22, 0xab, 0xcd);
	check_sub(q.first->next, 0x33, 0x44, 0x08, 0x00);
	qdrain(&q);
	expect(mock_live_skb == 0, "two subframe leak");
	printf("amsdu two subframes ok\n");

	memset(buf, 0, sizeof(buf));
	buf[12] = 0;
	buf[13] = 4;
	frame = mkframe(buf, 30);
	run_amsdu(frame, &q);
	expect(q.qlen == 0, "short sublen queued");
	expect(mock_live_skb == 0, "short sublen leak");
	printf("amsdu short sublen ok\n");

	memset(buf, 0, sizeof(buf));
	buf[12] = 0;
	buf[13] = 100;
	frame = mkframe(buf, 20);
	run_amsdu(frame, &q);
	expect(q.qlen == 0, "sublen past end queued");
	expect(mock_live_skb == 0, "sublen past end leak");
	printf("amsdu sublen past end ok\n");

	memset(buf, 0, sizeof(buf));
	fill_sub(buf, 0x55, 0x66, 8, 0x10, 0x20);
	mock_skb_allocs = 0;
	frame = mkframe(buf, 23);
	allocs = mock_skb_allocs;
	run_amsdu(frame, &q);
	expect(q.qlen == 1, "aligned pull subframe count");
	check_sub(q.first, 0x55, 0x66, 0x10, 0x20);
	expect(mock_skb_allocs - allocs <= PF_AMSDU_MAX_SUB, "aligned pull alloc bound");
	expect(mock_skb_allocs <= PF_AMSDU_MAX_SUB + 1, "amsdu alloc cap");
	qdrain(&q);
	expect(mock_live_skb == 0, "aligned pull leak");
	printf("amsdu aligned pull ok\n");

	memset(buf, 0, sizeof(buf));
	fill_sub(buf, 0x77, 0x88, 8, 0x01, 0x02);
	mock_vif_present = 0;
	frame = mkframe(buf, 22);
	run_amsdu(frame, &q);
	mock_vif_present = 1;
	expect(q.qlen == 0, "no vif queued a subframe");
	expect(mock_live_skb == 0, "no vif leak");
	expect(mock_live_obj == 0, "object leak");
	printf("amsdu no vif ok\n");

	printf("aic8800 defrag harness ok\n");
	mock_release();
	return 0;
}
