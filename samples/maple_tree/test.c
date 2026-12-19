//
// Created by sihokim on 12/19/26.
//
// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/maple_tree.h>

/* 1. 정적 초기화 (일반 범위 트리) */
static DEFINE_MTREE(basic_mt);

/* 2. 동적 초기화 (할당 범위 추적용 트리 - gap tracking 활성화) */
static struct maple_tree alloc_mt;

static void test_basic_single_and_root(void)
{
	void *res;
	int ret;

	pr_info("=== 1. Basic Single Entry & Root Optimization ===\n");

	/* index 0에 단일 값 저장 (하위 2비트가 00/01/11이면 ma_root에 직접 저장) */
	ret = mtree_insert(&basic_mt, 0, (void *)0x100, GFP_KERNEL);
	pr_info("insert(0, 0x100) ret=%d, ma_root=%p\n", ret, basic_mt.ma_root);

	res = mtree_load(&basic_mt, 0);
	pr_info("load(0) = %p\n", res);

	/* 기존 index 0 삭제 후, 하위 2비트가 '10'(0x102)인 값 저장 테스트 */
	mtree_erase(&basic_mt, 0);
	ret = mtree_insert(&basic_mt, 0, (void *)0x102, GFP_KERNEL);
	pr_info("insert(0, 0x102) ret=%d, ma_root=%p (node allocated!)\n",
		ret, basic_mt.ma_root);

	mtree_erase(&basic_mt, 0);
}

static void test_range_and_iterate(void)
{
	unsigned long index = 0;
	void *entry;
	int ret;

	pr_info("=== 2. Range Store & mt_for_each ===\n");

	/* [10, 50], [100, 150], [200, 200] 범위 저장 */
	ret = mtree_store_range(&basic_mt, 10, 50, (void *)0x1000, GFP_KERNEL);
	ret |= mtree_store_range(&basic_mt, 100, 150, (void *)0x2000, GFP_KERNEL);
	ret |= mtree_store_range(&basic_mt, 200, 200, (void *)0x3000, GFP_KERNEL);
	if (ret)
		pr_err("range store failed: %d\n", ret);

	/* 범위 중간 값(25)으로 조회해도 같은 엔트리 반환 */
	pr_info("load(25) = %p\n", mtree_load(&basic_mt, 25));

	/* 전체 순회 (index는 각 범위의 시작점으로 갱신됨) */
	mt_for_each(&basic_mt, entry, index, ULONG_MAX) {
		pr_info("  iter: index=%lu, entry=%p\n", index, entry);
	}
}

static void test_alloc_range(void)
{
	unsigned long start;
	int ret;

	pr_info("=== 3. Allocation Range (MT_FLAGS_ALLOC_RANGE) ===\n");

	/* gap을 추적하는 트리로 초기화 */
	mt_init_flags(&alloc_mt, MT_FLAGS_ALLOC_RANGE);

	/* [0, 99], [200, 299] 미리 점유 -> [100, 199]에 100크기 빈 공간 생성 */
	mtree_store_range(&alloc_mt, 0, 99, (void *)0xA, GFP_KERNEL);
	mtree_store_range(&alloc_mt, 200, 299, (void *)0xB, GFP_KERNEL);

	/* [0, 1000] 구간에서 크기 50짜리 빈 공간 자동 할당 */
	ret = mtree_alloc_range(&alloc_mt, &start, (void *)0xC,
				50, 0, 1000, GFP_KERNEL);
	if (!ret)
		pr_info("alloc_range(size=50) -> start=%lu (expected 100)\n", start);
	else
		pr_err("alloc_range failed: %d\n", ret);

	mtree_destroy(&alloc_mt);
}

static void test_advanced_mas_api(void)
{
	/* ma_state를 이용해 [0, ULONG_MAX] 구간 탐색 */
	MA_STATE(mas, &basic_mt, 0, ULONG_MAX);
	void *entry;

	pr_info("=== 4. Advanced API (ma_state + RCU read lock) ===\n");

	/* RCU 읽기 구역 안에서 락 없이 안전하게 범위 순회 */
	rcu_read_lock();
	mas_for_each(&mas, entry, ULONG_MAX) {
		pr_info("  mas_for_each: [%lu - %lu] = %p\n",
			mas.index, mas.last, entry);
	}
	rcu_read_unlock();

	/* mas_store_gfp로 직접 덮어쓰기 (내부적으로 스핀락 필요) */
	mas_lock(&mas);
	mas_set_range(&mas, 300, 350);
	if (mas_store_gfp(&mas, (void *)0x4000, GFP_ATOMIC) == 0)
		pr_info("mas_store_gfp([300 - 350], 0x4000) success\n");
	mas_unlock(&mas);
}

static int __init maple_test_init(void)
{
	pr_info("maple_test: module loaded\n");

	test_basic_single_and_root();
	test_range_and_iterate();
	test_alloc_range();
	test_advanced_mas_api();

	return 0;
}

static void __exit maple_test_exit(void)
{
	/* 트리 내부의 모든 노드 메모리 해제 */
	mtree_destroy(&basic_mt);
	pr_info("maple_test: module unloaded\n");
}

module_init(maple_test_init);
module_exit(maple_test_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Maple Tree API test module");
