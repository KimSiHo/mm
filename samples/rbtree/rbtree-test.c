// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/rbtree.h>
#include <linux/rbtree_augmented.h>

/* 1. 기본 & Cached & 중복 키 테스트용 구조체 */
struct test_node {
	int key;
	int val;
	struct rb_node rb;
};

/* 2. Linked RB-Tree 테스트용 구조체 */
struct linked_test_node {
	int key;
	struct rb_node_linked lrb;
};

/* 3. Augmented RB-Tree (Interval/Max) 테스트용 구조체 */
struct aug_test_node {
	int start;
	int end;
	int subtree_max_end; /* 서브트리 내 가장 큰 end 값 유지 */
	struct rb_node rb;
};

/* --- 비교 콜백 함수들 --- */
static bool node_less(struct rb_node *a, const struct rb_node *b)
{
	struct test_node *na = rb_entry(a, struct test_node, rb);
	struct test_node *nb = rb_entry(b, struct test_node, rb);
	return na->key < nb->key;
}

static int node_cmp_find(const void *key, const struct rb_node *b)
{
	int k = *(const int *)key;
	struct test_node *nb = rb_entry(b, struct test_node, rb);
	if (k < nb->key) return -1;
	if (k > nb->key) return 1;
	return 0;
}

static int node_cmp_add(struct rb_node *a, const struct rb_node *b)
{
	struct test_node *na = rb_entry(a, struct test_node, rb);
	struct test_node *nb = rb_entry(b, struct test_node, rb);
	if (na->key < nb->key) return -1;
	if (na->key > nb->key) return 1;
	return 0;
}

static bool linked_less(struct rb_node *a, const struct rb_node *b)
{
	struct linked_test_node *na = container_of(a, struct linked_test_node, lrb.node);
	struct linked_test_node *nb = container_of(b, struct linked_test_node, lrb.node);
	return na->key < nb->key;
}

/* --- Augmented 콜백 자동 선언 --- */
static inline int get_node_end(struct aug_test_node *n)
{
	return n->end;
}

RB_DECLARE_CALLBACKS_MAX(static, aug_callbacks, struct aug_test_node, rb,
			 int, subtree_max_end, get_node_end);

static bool aug_less(struct rb_node *a, const struct rb_node *b)
{
	struct aug_test_node *na = rb_entry(a, struct aug_test_node, rb);
	struct aug_test_node *nb = rb_entry(b, struct aug_test_node, rb);
	return na->start < nb->start;
}

/* =========================================================================
 * Case 1: 기본 RB-Tree (삽입, 검색, 교체, 순회, 후위순회 해제)
 * ========================================================================= */
static void test_basic_rbtree(void)
{
	struct rb_root root = RB_ROOT;
	struct test_node *nodes[5], *found, *repl, *pos, *n;
	int keys[] = {30, 10, 50, 20, 40};
	int i, search_key = 20;

	pr_info("=== [1] Basic RB-Tree Test ===\n");

	for (i = 0; i < 5; i++) {
		nodes[i] = kzalloc(sizeof(*nodes[i]), GFP_KERNEL);
		nodes[i]->key = keys[i];
		nodes[i]->val = keys[i] * 10;
		RB_CLEAR_NODE(&nodes[i]->rb);
		rb_add(&nodes[i]->rb, &root, node_less);
	}

	/* 검색 테스트 */
	found = rb_entry_safe(rb_find(&search_key, &root, node_cmp_find),
			      struct test_node, rb);
	pr_info("Find key 20: %s (val=%d)\n", found ? "OK" : "FAIL", found ? found->val : -1);

	/* 노드 교체 (rb_replace_node) 테스트: key가 같은 새 노드로 교체 */
	repl = kzalloc(sizeof(*repl), GFP_KERNEL);
	repl->key = 20;
	repl->val = 9999;
	rb_replace_node(&found->rb, &repl->rb, &root);
	kfree(found);

	/* 중위 순회 (정렬 순서 확인) */
	pr_info("In-order traversal: ");
	for (pos = rb_entry_safe(rb_first(&root), struct test_node, rb);
	     pos; pos = rb_entry_safe(rb_next(&pos->rb), struct test_node, rb)) {
		pr_cont("%d(%d) ", pos->key, pos->val);
	}
	pr_cont("\n");

	/* 후위 순회로 안전하게 전체 메모리 해제 */
	rbtree_postorder_for_each_entry_safe(pos, n, &root, rb) {
		kfree(pos);
	}
}

/* =========================================================================
 * Case 2: Cached RB-Tree (O(1) 최솟값 접근 및 중복 방지 삽입)
 * ========================================================================= */
static void test_cached_rbtree(void)
{
	struct rb_root_cached root = RB_ROOT_CACHED;
	struct test_node *n1, *n2, *n3, *dup, *first, *pos, *tmp;
	struct rb_node *exist;

	pr_info("=== [2] Cached RB-Tree Test ===\n");

	n1 = kzalloc(sizeof(*n1), GFP_KERNEL); n1->key = 20;
	n2 = kzalloc(sizeof(*n2), GFP_KERNEL); n2->key = 5;  /* 최솟값 */
	n3 = kzalloc(sizeof(*n3), GFP_KERNEL); n3->key = 15;
	dup = kzalloc(sizeof(*dup), GFP_KERNEL); dup->key = 15;

	rb_add_cached(&n1->rb, &root, node_less);
	rb_add_cached(&n2->rb, &root, node_less);
	rb_add_cached(&n3->rb, &root, node_less);

	/* 중복 키 삽입 시도 (rb_find_add_cached) */
	exist = rb_find_add_cached(&dup->rb, &root, node_cmp_add);
	if (exist) {
		pr_info("Duplicate key 15 detected! Freeing dup node.\n");
		kfree(dup);
	}

	/* O(1) 최솟값 확인 */
	first = rb_entry(rb_first_cached(&root), struct test_node, rb);
	pr_info("Cached leftmost (min): %d\n", first->key);

	/* 최솟값 삭제 후 캐시 자동 갱신 확인 */
	rb_erase_cached(&first->rb, &root);
	kfree(first);
	first = rb_entry(rb_first_cached(&root), struct test_node, rb);
	pr_info("New leftmost after erase: %d\n", first->key);

	rbtree_postorder_for_each_entry_safe(pos, tmp, &root.rb_root, rb)
		kfree(pos);
}

/* =========================================================================
 * Case 3: 중복 키 허용 및 다중 검색 (rb_for_each)
 * ========================================================================= */
static void test_duplicate_keys(void)
{
	struct rb_root root = RB_ROOT;
	struct test_node *nodes[4], *pos, *tmp;
	struct rb_node *iter;
	int target_key = 10, count = 0, i;

	pr_info("=== [3] Duplicate Keys (rb_for_each) Test ===\n");

	for (i = 0; i < 4; i++) {
		nodes[i] = kzalloc(sizeof(*nodes[i]), GFP_KERNEL);
		nodes[i]->key = (i == 3) ? 20 : 10; /* 10이 3개, 20이 1개 */
		nodes[i]->val = i + 1;
		rb_add(&nodes[i]->rb, &root, node_less);
	}

	rb_for_each(iter, &target_key, &root, node_cmp_find) {
		pos = rb_entry(iter, struct test_node, rb);
		pr_info("Matched key=%d, val=%d\n", pos->key, pos->val);
		count++;
	}
	pr_info("Total matched count for key 10: %d\n", count);

	rbtree_postorder_for_each_entry_safe(pos, tmp, &root, rb)
		kfree(pos);
}

/* =========================================================================
 * Case 4: Linked RB-Tree (이중 연결 리스트 결합)
 * ========================================================================= */
static void test_linked_rbtree(void)
{
	struct rb_root_linked root = RB_ROOT_LINKED;
	struct linked_test_node *nodes[3], *cur, *next;
	int keys[] = {30, 10, 20};
	int i;

	pr_info("=== [4] Linked RB-Tree Test ===\n");

	for (i = 0; i < 3; i++) {
		nodes[i] = kzalloc(sizeof(*nodes[i]), GFP_KERNEL);
		nodes[i]->key = keys[i];
		RB_CLEAR_LINKED_NODE(&nodes[i]->lrb);
		rb_add_linked(&nodes[i]->lrb, &root, linked_less);
	}

	/* 트리 순회 함수(rb_next)가 아닌 일반 연결 리스트 포인터(next)로 순회 */
	pr_info("Iterate via linked list pointers: ");
	for (cur = container_of(root.rb_leftmost, struct linked_test_node, lrb);
	     cur;
	     cur = cur->lrb.next ? container_of(cur->lrb.next, struct linked_test_node, lrb) : NULL) {
		pr_cont("%d ", cur->key);
	}
	pr_cont("\n");

	/* 정리 */
	for (cur = container_of(root.rb_leftmost, struct linked_test_node, lrb); cur; cur = next) {
		next = cur->lrb.next ? container_of(cur->lrb.next, struct linked_test_node, lrb) : NULL;
		rb_erase_linked(&cur->lrb, &root);
		kfree(cur);
	}
}

/* =========================================================================
 * Case 5: Augmented RB-Tree (서브트리 최댓값 자동 전파/유지)
 * ========================================================================= */
static void test_augmented_rbtree(void)
{
	struct rb_root_cached root = RB_ROOT_CACHED;
	struct aug_test_node *n1, *n2, *n3, *root_node, *pos, *tmp;

	pr_info("=== [5] Augmented RB-Tree Test ===\n");

	/* 구간 [start, end] 데이터 삽입 */
	n1 = kzalloc(sizeof(*n1), GFP_KERNEL); n1->start = 10; n1->end = 20; n1->subtree_max_end = 20;
	n2 = kzalloc(sizeof(*n2), GFP_KERNEL); n2->start = 5;  n2->end = 50; n2->subtree_max_end = 50;
	n3 = kzalloc(sizeof(*n3), GFP_KERNEL); n3->start = 20; n3->end = 30; n3->subtree_max_end = 30;

	rb_add_augmented_cached(&n1->rb, &root, aug_less, &aug_callbacks);
	rb_add_augmented_cached(&n2->rb, &root, aug_less, &aug_callbacks);
	rb_add_augmented_cached(&n3->rb, &root, aug_less, &aug_callbacks);

	/* 루트 노드의 subtree_max_end가 전체 구간 중 최댓값(50)으로 자동 갱신되었는지 확인 */
	root_node = rb_entry(root.rb_root.rb_node, struct aug_test_node, rb);
	pr_info("Root subtree_max_end (expected 50): %d\n", root_node->subtree_max_end);

	/* 가장 큰 end(50)를 가진 n2 삭제 후 루트의 subtree_max_end가 30으로 자동 재계산되는지 확인 */
	rb_erase_augmented_cached(&n2->rb, &root, &aug_callbacks);
	kfree(n2);

	root_node = rb_entry(root.rb_root.rb_node, struct aug_test_node, rb);
	pr_info("Root subtree_max_end after erase (expected 30): %d\n", root_node->subtree_max_end);

	rbtree_postorder_for_each_entry_safe(pos, tmp, &root.rb_root, rb)
		kfree(pos);
}

static int __init rbtree_test_init(void)
{
	pr_info("rbtree_test_mod: Starting tests...\n");
	test_basic_rbtree();
	test_cached_rbtree();
	test_duplicate_keys();
	test_linked_rbtree();
	test_augmented_rbtree();
	pr_info("rbtree_test_mod: All tests completed.\n");
	return 0;
}

static void __exit rbtree_test_exit(void)
{
	pr_info("rbtree_test_mod: Unloaded.\n");
}

module_init(rbtree_test_init);
module_exit(rbtree_test_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Test");
MODULE_DESCRIPTION("Comprehensive RB-Tree Test Module");
