// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/xarray.h>
#include <linux/slab.h>

static DEFINE_XARRAY(my_xa);
static DEFINE_XARRAY_ALLOC(my_alloc_xa);


static void dump_node(const void *entry, int depth)
{
	if (!entry)
		return;
	if (xa_is_node(entry)) {
		struct xa_node *node = xa_to_node(entry);
		int i;

		pr_info("%*s[node %px] shift=%u offset=%u count=%u values=%u\n",
			depth * 2, "", node, node->shift, node->offset,
			node->count, node->nr_values);
		for (i = 0; i < XA_CHUNK_SIZE; i++) {
			void *slot = rcu_dereference_raw(node->slots[i]);
			if (!slot)
				continue;
			if (xa_is_node(slot)) {
				pr_info("%*s  slots[%d] ->\n", depth * 2, "", i);
				dump_node(slot, depth + 1);
			} else if (xa_is_value(slot)) {
				pr_info("%*s  slots[%d] = value(%lu)\n",
					depth * 2, "", i, xa_to_value(slot));
			} else {
				pr_info("%*s  slots[%d] = ptr(%px)\n",
					depth * 2, "", i, slot);
			}
		}
	}
}

/* 1. 기본 저장/조회/정수 Value 엔트리 테스트 */
static void test_basic_and_value(void)
{
	void *old, *entry;
	int dummy = 43;

	pr_info("[XA] === 1. Basic & Value Entry ===\n");

	/* 일반 포인터 저장 (하위 2비트: 00) */
	old = xa_store(&my_xa, 0, &dummy, GFP_KERNEL);
	WARN_ON(old != NULL || xa_is_err(old));
	entry = xa_load(&my_xa, 0);
	pr_info("[XA] idx 0 pointer: %px (match=%d)\n", entry, entry == &dummy);

	/* 정수 값 저장 (하위 1비트: 1) */
	xa_store(&my_xa, 1000, xa_mk_value(12345), GFP_KERNEL);
	entry = xa_load(&my_xa, 1000);
	if (xa_is_value(entry))
		pr_info("[XA] idx 1000 value: %lu\n", xa_to_value(entry));

	rcu_read_lock();
	dump_node(rcu_dereference_raw(my_xa.xa_head), 0);
	rcu_read_unlock();

	xa_erase(&my_xa, 0);
	xa_erase(&my_xa, 1000);
}

/* 2. 포인터 태깅 (하위 2비트: 0, 1, 3) 테스트 */
static void test_tagged_pointer(void)
{
	int data = 99;
	void *tagged, *loaded;

	pr_info("[XA] === 2. Tagged Pointer ===\n");

	/* tag 3 (이진수 11) 부여 — 2(10)는 내부 예약 값이라 사용 불가 */
	tagged = xa_tag_pointer(&data, 3);
	xa_store(&my_xa, 5, tagged, GFP_KERNEL);

	loaded = xa_load(&my_xa, 5);
	pr_info("[XA] idx 5 tag=%u, orig_match=%d\n",
		xa_pointer_tag(loaded), xa_untag_pointer(loaded) == &data);

	xa_erase(&my_xa, 5);
}

/* 3. insert(중복 방지) & cmpxchg 테스트 */
static void test_insert_cmpxchg(void)
{
	int ret;
	void *prev;

	pr_info("[XA] === 3. Insert & Cmpxchg ===\n");

	ret = xa_insert(&my_xa, 10, xa_mk_value(1), GFP_KERNEL);
	pr_info("[XA] first insert ret=%d (expect 0)\n", ret);

	/* 이미 값이 있으므로 -EBUSY 반환 */
	ret = xa_insert(&my_xa, 10, xa_mk_value(2), GFP_KERNEL);
	pr_info("[XA] duplicate insert ret=%d (expect %d)\n", ret, -EBUSY);

	/* 기존 값이 1일 때만 9로 교체 */
	prev = xa_cmpxchg(&my_xa, 10, xa_mk_value(1), xa_mk_value(9), GFP_KERNEL);
	pr_info("[XA] cmpxchg prev=%lu, now=%lu\n",
		xa_to_value(prev), xa_to_value(xa_load(&my_xa, 10)));

	xa_erase(&my_xa, 10);
}

/* 4. ID 자동 할당 (IDR 대체) 테스트 */
static void test_alloc(void)
{
	u32 id1, id2, id3, next = 0;
	int ret;

	pr_info("[XA] === 4. Alloc (IDR style) ===\n");

	ret = xa_alloc(&my_alloc_xa, &id1, xa_mk_value(100),
		       XA_LIMIT(0, 10), GFP_KERNEL);
	ret |= xa_alloc(&my_alloc_xa, &id2, xa_mk_value(200),
			XA_LIMIT(0, 10), GFP_KERNEL);
	pr_info("[XA] alloc ret=%d, id1=%u, id2=%u\n", ret, id1, id2);

	/* 순환 할당 (0~2 범위에서 다음 빈 ID 찾기) */
	xa_alloc_cyclic(&my_alloc_xa, &id3, xa_mk_value(300),
			XA_LIMIT(0, 2), &next, GFP_KERNEL);
	pr_info("[XA] cyclic alloc id3=%u, next=%u\n", id3, next);

	xa_destroy(&my_alloc_xa);
}

/* 5. 범위 저장 & 마크 순회 테스트 */
static void test_range_and_marks(void)
{
	unsigned long index;
	void *entry;

	pr_info("[XA] === 5. Range Store & Marks ===\n");

	/* index 50 ~ 55에 동일 값 저장 */
	xa_store_range(&my_xa, 50, 55, xa_mk_value(777), GFP_KERNEL);

	/* 일부 인덱스에만 MARK_0 설정 */
	xa_set_mark(&my_xa, 51, XA_MARK_0);
	xa_set_mark(&my_xa, 54, XA_MARK_0);

	/* 마크된 엔트리만 순회 */
	xa_for_each_marked(&my_xa, index, entry, XA_MARK_0) {
		pr_info("[XA] marked idx=%lu, val=%lu\n",
			index, xa_to_value(entry));
	}

	xa_destroy(&my_xa);
}

static int __init test_xa_demo_init(void)
{
	pr_info("[XA] demo module loaded\n");

	test_basic_and_value();
	// test_tagged_pointer();
	// test_insert_cmpxchg();
	// test_alloc();
	// test_range_and_marks();

	pr_info("[XA] all tests finished\n");
	return 0;
}

static void __exit test_xa_demo_exit(void)
{
	xa_destroy(&my_xa);
	xa_destroy(&my_alloc_xa);
	pr_info("[XA] demo module unloaded\n");
}

module_init(test_xa_demo_init);
module_exit(test_xa_demo_exit);
MODULE_LICENSE("GPL");
