// SPDX-License-Identifier: GPL-2.0-or-later
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/plist.h>
#include <linux/limits.h>
#include <linux/slab.h>
#include <linux/random.h>

#define TEST_ASSERT(cond, fmt, ...) do { \
	if (!(cond)) { \
		pr_err("PLIST_TEST FAIL [%s:%d]: " fmt "\n", \
		       __func__, __LINE__, ##__VA_ARGS__); \
		return -EINVAL; \
	} \
} while (0)

struct test_item {
	int id;
	struct plist_node node;
};

/*
 * 리스트의 내부 무결성을 검증하는 헬퍼 함수
 * 1. node_list가 우선순위 오름차순(INT_MIN -> INT_MAX)으로 정렬되어 있는지 확인
 * 2. 동일 우선순위 그룹의 첫 번째 노드만 prio_list에 연결되어 있는지 확인
 * 3. prio_list가 순환 이중 연결 리스트로 올바르게 연결되어 있는지 확인
 */
static int verify_plist_integrity(struct plist_head *head, int expected_count)
{
	struct plist_node *first, *prio_pos, *node_pos;
	int count = 0;

	if (plist_head_empty(head)) {
		TEST_ASSERT(expected_count == 0, "Expected 0 nodes, but head is empty");
		return 0;
	}

	prio_pos = first = plist_first(head);
	TEST_ASSERT(!list_empty(&first->prio_list), "First node must be in prio_list");

	plist_for_each(node_pos, head) {
		count++;
		if (node_pos == first)
			continue;

		if (node_pos->prio == prio_pos->prio) {
			/* 동일 우선순위의 후속 노드는 prio_list가 비어있어야 함 */
			TEST_ASSERT(list_empty(&node_pos->prio_list),
				    "Duplicate prio node (%d) should not be in prio_list",
				    node_pos->prio);
		} else {
			/* 우선순위는 반드시 엄격하게 증가해야 함 (낮은 값 = 높은 우선순위) */
			TEST_ASSERT(prio_pos->prio < node_pos->prio,
				    "Sort order broken: prev prio %d >= curr prio %d",
				    prio_pos->prio, node_pos->prio);
			/* prio_list 포인터 검증 */
			TEST_ASSERT(prio_pos->prio_list.next == &node_pos->prio_list,
				    "prio_list next pointer broken");
			TEST_ASSERT(node_pos->prio_list.prev == &prio_pos->prio_list,
				    "prio_list prev pointer broken");
			prio_pos = node_pos;
		}
	}

	TEST_ASSERT(count == expected_count, "Node count mismatch: got %d, expected %d",
		    count, expected_count);
	TEST_ASSERT(prio_pos->prio_list.next == &first->prio_list,
		    "prio_list circular tail->head link broken");
	TEST_ASSERT(first->prio_list.prev == &prio_pos->prio_list,
		    "prio_list circular head->tail link broken");

	return 0;
}

/* 1. 초기화 및 기본 빈 상태 검증 */
static int test_init_and_empty(void)
{
	PLIST_HEAD(static_head);
	struct plist_head dyn_head;
	struct plist_node static_node = PLIST_NODE_INIT(static_node, 10);
	struct plist_node dyn_node;

	plist_head_init(&dyn_head);
	plist_node_init(&dyn_node, 20);

	TEST_ASSERT(plist_head_empty(&static_head), "static_head not empty");
	TEST_ASSERT(plist_head_empty(&dyn_head), "dyn_head not empty");
	TEST_ASSERT(plist_node_empty(&static_node), "static_node not empty");
	TEST_ASSERT(plist_node_empty(&dyn_node), "dyn_node not empty");
	TEST_ASSERT(static_node.prio == 10 && dyn_node.prio == 20, "init prio mismatch");

	return 0;
}

/* 2. 삽입 정렬, 경계값(INT_MIN, 0, INT_MAX), 동일 우선순위 FIFO 검증 */
static int test_add_and_fifo(void)
{
	PLIST_HEAD(head);
	struct test_item items[7];
	struct test_item *pos;
	int expected_ids[] = {0, 1, 2, 3, 4, 5, 6};
	int idx = 0;

	/* 의도적으로 섞인 순서로 삽입 */
	items[0].id = 0; plist_node_init(&items[0].node, INT_MIN);
	items[1].id = 1; plist_node_init(&items[1].node, -10);
	items[2].id = 2; plist_node_init(&items[2].node, 0);
	items[3].id = 3; plist_node_init(&items[3].node, 0); /* 0번과 동일 우선순위 (FIFO 2번째) */
	items[4].id = 4; plist_node_init(&items[4].node, 0); /* 0번과 동일 우선순위 (FIFO 3번째) */
	items[5].id = 5; plist_node_init(&items[5].node, 50);
	items[6].id = 6; plist_node_init(&items[6].node, INT_MAX);

	plist_add(&items[5].node, &head); /* 50 */
	plist_add(&items[2].node, &head); /* 0 (1st) */
	plist_add(&items[0].node, &head); /* INT_MIN */
	plist_add(&items[3].node, &head); /* 0 (2nd) */
	plist_add(&items[6].node, &head); /* INT_MAX */
	plist_add(&items[1].node, &head); /* -10 */
	plist_add(&items[4].node, &head); /* 0 (3rd) */

	if (verify_plist_integrity(&head, 7))
		return -EINVAL;

	/* first / last entry 검증 */
	pos = plist_first_entry(&head, struct test_item, node);
	TEST_ASSERT(pos->id == 0, "first entry should be INT_MIN (id 0)");
	pos = plist_last_entry(&head, struct test_item, node);
	TEST_ASSERT(pos->id == 6, "last entry should be INT_MAX (id 6)");

	/* 순회 및 FIFO 순서 검증 */
	plist_for_each_entry(pos, &head, node) {
		TEST_ASSERT(pos->id == expected_ids[idx],
			    "Order/FIFO mismatch at idx %d: got id %d, expected %d",
			    idx, pos->id, expected_ids[idx]);
		idx++;
	}

	/* 정리 */
	while (!plist_head_empty(&head)) {
		pos = plist_first_entry(&head, struct test_item, node);
		plist_del(&pos->node, &head);
	}
	return verify_plist_integrity(&head, 0);
}

/* 3. 삭제(plist_del) 분기 및 prio_list 승격 로직 검증 */
static int test_del_cases(void)
{
	PLIST_HEAD(head);
	struct test_item items[4];

	/* 동일 우선순위(10) 3개, 다른 우선순위(20) 1개 */
	items[0].id = 0; plist_node_init(&items[0].node, 10);
	items[1].id = 1; plist_node_init(&items[1].node, 10);
	items[2].id = 2; plist_node_init(&items[2].node, 10);
	items[3].id = 3; plist_node_init(&items[3].node, 20);

	plist_add(&items[0].node, &head);
	plist_add(&items[1].node, &head);
	plist_add(&items[2].node, &head);
	plist_add(&items[3].node, &head);

	/* Case A: prio_list에 없는 중간 노드(items[1]) 삭제 */
	plist_del(&items[1].node, &head);
	TEST_ASSERT(plist_node_empty(&items[1].node), "deleted node not empty");
	TEST_ASSERT(!list_empty(&items[0].node.prio_list), "head of prio 10 changed unexpectedly");
	if (verify_plist_integrity(&head, 3))
		return -EINVAL;

	/* Case B: prio_list에 등록된 대표 노드(items[0]) 삭제 -> items[2]가 prio_list로 승격되어야 함 */
	plist_del(&items[0].node, &head);
	TEST_ASSERT(!list_empty(&items[2].node.prio_list), "next same-prio node was not promoted to prio_list");
	if (verify_plist_integrity(&head, 2))
		return -EINVAL;

	/* Case C: 해당 우선순위의 마지막 남은 노드(items[2]) 삭제 -> prio_list에서 완전히 제거 */
	plist_del(&items[2].node, &head);
	TEST_ASSERT(plist_first(&head) == &items[3].node, "prio 20 should now be first");
	if (verify_plist_integrity(&head, 1))
		return -EINVAL;

	/* Case D: 리스트 전체의 마지막 노드(items[3]) 삭제 */
	plist_del(&items[3].node, &head);
	return verify_plist_integrity(&head, 0);
}

/* 4. plist_requeue의 모든 분기 경로 검증 */
static int test_requeue_cases(void)
{
	PLIST_HEAD(head);
	struct test_item items[5];
	struct test_item *pos;

	/*
	 * 초기 구성:
	 * [0](prio 10) -> [1](prio 10) -> [2](prio 10) -> [3](prio 20) -> [4](prio 30)
	 */
	items[0].id = 0; plist_node_init(&items[0].node, 10);
	items[1].id = 1; plist_node_init(&items[1].node, 10);
	items[2].id = 2; plist_node_init(&items[2].node, 10);
	items[3].id = 3; plist_node_init(&items[3].node, 20);
	items[4].id = 4; plist_node_init(&items[4].node, 30);

	for (int i = 0; i < 5; i++)
		plist_add(&items[i].node, &head);

	/* Case A: 리스트의 맨 마지막 노드([4]) requeue -> 변화 없어야 함 */
	plist_requeue(&items[4].node, &head);
	TEST_ASSERT(plist_last(&head) == &items[4].node, "last node requeue failed");

	/* Case B: 동일 우선순위가 없는 단독 노드([3]) requeue -> 변화 없어야 함 */
	plist_requeue(&items[3].node, &head);
	TEST_ASSERT(plist_prev(&items[4].node) == &items[3].node, "single prio node requeue failed");

	/* Case C: prio_list 대표 노드([0]) requeue -> [1]이 prio_list가 되고 [0]은 [2] 뒤로 이동 */
	plist_requeue(&items[0].node, &head);
	TEST_ASSERT(plist_first(&head) == &items[1].node, "[1] should become first");
	TEST_ASSERT(!list_empty(&items[1].node.prio_list), "[1] should be in prio_list");
	TEST_ASSERT(list_empty(&items[0].node.prio_list), "[0] should no longer be in prio_list");
	TEST_ASSERT(plist_next(&items[2].node) == &items[0].node, "[0] should move after [2]");
	if (verify_plist_integrity(&head, 5))
		return -EINVAL;

	/* Case D: 이미 동일 우선순위 그룹의 맨 끝에 있는 노드([0]) requeue -> 변화 없어야 함 */
	plist_requeue(&items[0].node, &head);
	TEST_ASSERT(plist_next(&items[2].node) == &items[0].node, "[0] should stay at end of prio 10");

	/* Case E: prio_list가 아닌 중간 노드([2]) requeue -> [0] 뒤로 이동 */
	/* 현재 순서:, [2], [0], [3], [4] -> 예상 순서:, [0], [2], [3], [4] */
	plist_requeue(&items[2].node, &head);
	TEST_ASSERT(plist_next(&items[1].node) == &items[0].node, "[0] should follow [1]");
	TEST_ASSERT(plist_next(&items[0].node) == &items[2].node, "[2] should move after [0]");
	if (verify_plist_integrity(&head, 5))
		return -EINVAL;

	/* 정리 */
	while (!plist_head_empty(&head)) {
		pos = plist_first_entry(&head, struct test_item, node);
		plist_del(&pos->node, &head);
	}
	return 0;
}

/* 5. 모든 순회 및 접근 매크로(safe, continue, next, prev) 검증 */
static int test_iterators_and_macros(void)
{
	PLIST_HEAD(head);
	struct test_item items[4];
	struct test_item *pos, *tmp;
	struct plist_node *n_pos, *n_tmp;
	int count = 0;

	for (int i = 0; i < 4; i++) {
		items[i].id = i;
		plist_node_init(&items[i].node, i * 10);
		plist_add(&items[i].node, &head);
	}

	/* plist_next / plist_prev 검증 */
	TEST_ASSERT(plist_next(&items[0].node) == &items[1].node, "plist_next failed");
	TEST_ASSERT(plist_prev(&items[2].node) == &items[1].node, "plist_prev failed");

	/* plist_for_each_entry_continue 검증 (첫 번째 이후부터 순회) */
	pos = plist_first_entry(&head, struct test_item, node);
	plist_for_each_entry_continue(pos, &head, node) {
		count++;
	}
	TEST_ASSERT(count == 3, "entry_continue count mismatch: %d", count);

	/* plist_for_each_continue 검증 */
	count = 0;
	n_pos = plist_first(&head);
	plist_for_each_continue(n_pos, &head) {
		count++;
	}
	TEST_ASSERT(count == 3, "node_continue count mismatch: %d", count);

	/* plist_for_each_entry_safe를 이용한 순회 중 조건부 삭제 */
	plist_for_each_entry_safe(pos, tmp, &head, node) {
		if (pos->id % 2 == 0)
			plist_del(&pos->node, &head);
	}
	if (verify_plist_integrity(&head, 2))
		return -EINVAL;

	/* plist_for_each_safe를 이용한 나머지 전체 삭제 */
	plist_for_each_safe(n_pos, n_tmp, &head) {
		plist_del(n_pos, &head);
	}
	return verify_plist_integrity(&head, 0);
}

/* 6. 대규모 무작위 스트레스 테스트 (삽입, 삭제, requeue 혼합) */
static int test_random_stress(void)
{
	PLIST_HEAD(head);
	struct plist_node *nodes;
	const int num_nodes = 300;
	const int iterations = 5000;
	int expected_count = 0;

	nodes = kmalloc_array(num_nodes, sizeof(*nodes), GFP_KERNEL);
	if (!nodes)
		return -ENOMEM;

	for (int i = 0; i < num_nodes; i++)
		plist_node_init(&nodes[i], 0);

	for (int step = 0; step < iterations; step++) {
		u32 idx = get_random_u32() % num_nodes;
		u32 op = get_random_u32() % 3;

		if (plist_node_empty(&nodes[idx])) {
			/* 비어있으면 무작위 우선순위로 삽입 (중복 유발을 위해 -25~24 범위 제한) */
			int prio = (int)(get_random_u32() % 50) - 25;

			nodes[idx].prio = prio;
			plist_add(&nodes[idx], &head);
			expected_count++;
		} else if (op == 0) {
			/* 삭제 */
			plist_del(&nodes[idx], &head);
			expected_count--;
		} else {
			/* Requeue */
			plist_requeue(&nodes[idx], &head);
		}

		if (step % 100 == 0) {
			if (verify_plist_integrity(&head, expected_count)) {
				kfree(nodes);
				return -EINVAL;
			}
		}
	}

	/* 잔여 노드 전부 제거 */
	for (int i = 0; i < num_nodes; i++) {
		if (!plist_node_empty(&nodes[i])) {
			plist_del(&nodes[i], &head);
			expected_count--;
		}
	}

	if (verify_plist_integrity(&head, 0)) {
		kfree(nodes);
		return -EINVAL;
	}

	kfree(nodes);
	return 0;
}

static int __init plist_test_mod_init(void)
{
	pr_info("plist_test_mod: Starting comprehensive plist tests...\n");

	if (test_init_and_empty())
		return -EINVAL;
	pr_info("  [PASS] 1. Init and empty checks\n");

	if (test_add_and_fifo())
		return -EINVAL;
	pr_info("  [PASS] 2. Add, boundary priorities (INT_MIN/0/INT_MAX), and FIFO order\n");

	if (test_del_cases())
		return -EINVAL;
	pr_info("  [PASS] 3. Del cases and prio_list promotion\n");

	if (test_requeue_cases())
		return -EINVAL;
	pr_info("  [PASS] 4. Requeue all branch paths\n");

	if (test_iterators_and_macros())
		return -EINVAL;
	pr_info("  [PASS] 5. Iterators (safe, continue) and access macros\n");

	if (test_random_stress())
		return -EINVAL;
	pr_info("  [PASS] 6. Random stress test (5000 ops)\n");

	pr_info("plist_test_mod: All tests PASSED successfully!\n");
	return 0;
}

static void __exit plist_test_mod_exit(void)
{
	pr_info("plist_test_mod: Unloaded.\n");
}

module_init(plist_test_mod_init);
module_exit(plist_test_mod_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Comprehensive test module for Linux kernel plist");
