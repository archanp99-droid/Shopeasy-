/* Unit tests for the ShopEasy data-structure modules.  Build & run: make test */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "catalog.h"
#include "cart.h"
#include "orders.h"
#include "cJSON.h"

static int passed = 0, failed = 0;
#define CHECK(cond) do { if (cond) passed++; else { failed++; printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

static Product mk(int id, const char *name, const char *cat, double price) {
    Product p; memset(&p, 0, sizeof p); p.id = id; p.price = price; p.original_price = price; p.stock = 5;
    snprintf(p.name, sizeof p.name, "%s", name); snprintf(p.category, sizeof p.category, "%s", cat);
    snprintf(p.brand, sizeof p.brand, "Acme"); return p;
}

static void test_avl_and_search(void) {
    printf("catalog: AVL + hash table\n");
    Catalog c; catalog_init(&c);
    for (int i = 1; i <= 1000; i++) { Product p = mk(i, "Widget", "Home", i); CHECK(catalog_insert(&c, &p) == 0); }
    CHECK(c.count == 1000);
    CHECK(catalog_height(&c) <= 14);                       /* sorted inserts stay balanced: ~log2(1000) */
    CHECK(catalog_find(&c, 777) && catalog_find(&c, 777)->id == 777);
    CHECK(catalog_find(&c, 0) == NULL && catalog_find(&c, 1001) == NULL);
    Product dup = mk(5, "Dup", "Home", 1); CHECK(catalog_insert(&c, &dup) == -1);
    catalog_free(&c);

    catalog_init(&c);
    Product a = mk(1, "Galaxy Phone Pro", "Mobiles", 500), b = mk(2, "Galaxy Tab", "Electronics", 300), d = mk(3, "Red Shirt", "Fashion", 20);
    catalog_insert(&c, &a); catalog_insert(&c, &b); catalog_insert(&c, &d);
    int ids[CAT_MAX_RESULTS];
    CHECK(catalog_search(&c, "galaxy", ids, CAT_MAX_RESULTS) == 2);
    CHECK(catalog_search(&c, "galaxy pro", ids, CAT_MAX_RESULTS) == 1 && ids[0] == 1);   /* AND semantics */
    CHECK(catalog_search(&c, "gal", ids, CAT_MAX_RESULTS) == 2);                          /* prefix fallback */
    CHECK(catalog_search(&c, "zzz", ids, CAT_MAX_RESULTS) == 0);
    CHECK(catalog_search(&c, "", ids, CAT_MAX_RESULTS) == 0);
    CHECK(catalog_by_category(&c, "mobiles", ids, CAT_MAX_RESULTS) == 1 && ids[0] == 1);  /* case-insensitive */
    char sug[8][96]; CHECK(catalog_suggest(&c, "SHIR", sug, 8) == 1 && !strcmp(sug[0], "Red Shirt"));
    catalog_free(&c);
}

static void test_cart(void) {
    printf("cart: doubly linked list\n");
    Cart c; cart_init(&c);
    CHECK(c.head == NULL && c.tail == NULL && c.count == 0);
    CHECK(cart_add(&c, 10, 1) && cart_add(&c, 20, 2) && cart_add(&c, 30, 3));
    CHECK(c.count == 3 && c.head->product_id == 10 && c.tail->product_id == 30);
    CHECK(c.head->next->prev == c.head && c.tail->prev->next == c.tail);                  /* both links consistent */
    cart_add(&c, 20, 1); CHECK(cart_find(&c, 20)->qty == 3 && c.count == 3);               /* merge duplicates */
    CHECK(cart_add(&c, 20, CART_MAX_QTY) == NULL);                                         /* over max qty */
    CHECK(cart_adjust(&c, 10, +1) == 2 && cart_adjust(&c, 10, -1) == 1);
    CHECK(cart_adjust(&c, 99, 1) == -1);
    CHECK(cart_adjust(&c, 10, -1) == 0 && c.count == 2 && c.head->product_id == 20 && c.head->prev == NULL);  /* remove head */
    cart_unlink(&c, cart_find(&c, 30)); CHECK(c.count == 1 && c.tail->product_id == 20 && c.tail->next == NULL); /* remove tail */
    cart_unlink(&c, cart_find(&c, 20)); CHECK(c.count == 0 && c.head == NULL && c.tail == NULL);                 /* remove last */
    CHECK(cart_add(&c, 1, 0) == NULL);                                                                           /* zero qty */
    for (int i = 0; i < CART_MAX_ITEMS; i++) CHECK(cart_add(&c, 100 + i, 1) != NULL);
    CHECK(cart_add(&c, 999, 1) == NULL);                                                                         /* cart full */
    cart_clear(&c); CHECK(c.count == 0 && c.head == NULL);

    printf("cart: undo stack (LIFO)\n");
    cart_add(&c, 1, 1); cart_add(&c, 2, 2); cart_add(&c, 3, 3);
    UndoStack u; memset(&u, 0, sizeof u);
    CartNode *n = cart_find(&c, 2); UndoEntry e1 = { 2, n->qty, cart_position(&c, n) }; undo_push(&u, e1); cart_unlink(&c, n);
    n = cart_find(&c, 3); UndoEntry e2 = { 3, n->qty, cart_position(&c, n) }; undo_push(&u, e2); cart_unlink(&c, n);
    UndoEntry out; CHECK(undo_pop(&u, &out) == 0 && out.product_id == 3);                  /* last removed comes back first */
    CHECK(cart_insert_at(&c, out.pos, out.product_id, out.qty) != NULL && c.tail->product_id == 3);
    CHECK(undo_pop(&u, &out) == 0 && out.product_id == 2);
    cart_insert_at(&c, out.pos, out.product_id, out.qty);
    CHECK(c.head->product_id == 1 && c.head->next->product_id == 2 && c.head->next->next->product_id == 3);   /* original order restored */
    CHECK(c.tail->prev->product_id == 2);
    CHECK(undo_pop(&u, &out) == -1);                                                       /* empty stack */
    for (int i = 0; i < STACK_MAX + 5; i++) { UndoEntry x = { i, 1, 0 }; undo_push(&u, x); }
    CHECK(u.top == STACK_MAX);                                                              /* bounded */
    cart_clear(&c);

    printf("cart: recently viewed stack\n");
    ViewStack v; memset(&v, 0, sizeof v);
    view_push(&v, 1); view_push(&v, 2); view_push(&v, 3); view_push(&v, 1);
    CHECK(v.top == 3 && v.a[v.top - 1] == 1 && v.a[0] == 2);                               /* re-view moves to top, no duplicates */
    for (int i = 10; i < 40; i++) view_push(&v, i);
    CHECK(v.top == HISTORY_MAX);

    printf("cart: sessions\n");
    CHECK(session_get("short", 1) == NULL);                                                 /* invalid id */
    CHECK(session_get("bad id with spaces!!", 1) == NULL);
    Session *s1 = session_get("session-AAAAAAAAAAAA", 1), *s2 = session_get("session-BBBBBBBBBBBB", 1);
    CHECK(s1 && s2 && s1 != s2 && session_get("session-AAAAAAAAAAAA", 0) == s1);
}

static void test_orders(void) {
    printf("orders: FIFO queue\n");
    OrderQueue q; oq_init(&q);
    CHECK(oq_dequeue(&q) == NULL && oq_peek(&q) == NULL);
    Order a, b, c; memset(&a, 0, sizeof a); memset(&b, 0, sizeof b); memset(&c, 0, sizeof c);
    a.rec.order_id = 1; b.rec.order_id = 2; c.rec.order_id = 3;
    oq_enqueue(&q, &a); oq_enqueue(&q, &b); oq_enqueue(&q, &c);
    CHECK(q.size == 3 && oq_peek(&q) == &a);
    CHECK(oq_dequeue(&q) == &a && oq_dequeue(&q) == &b);
    oq_enqueue(&q, &a); CHECK(oq_dequeue(&q) == &c && oq_dequeue(&q) == &a && q.size == 0 && q.tail == NULL);

    printf("orders: tracking stages (singly linked list)\n");
    orders_init();
    OrderRec t; memset(&t, 0, sizeof t); snprintf(t.name, sizeof t.name, "Test");
    Order *o1 = orders_create(&t), *o2 = orders_create(&t);
    CHECK(o1 && o2 && strcmp(o1->rec.tracking, o2->rec.tracking) != 0);
    CHECK(tracking_format_ok(o1->rec.tracking));
    CHECK(strncmp(o1->rec.tracking, "SHP-", 4) == 0 && strlen(o1->rec.tracking) == 13);
    CHECK(orders_find_tracking(o1->rec.tracking) == o1 && orders_find_tracking("SHP-2026-ZZZZ") == NULL && orders_find_tracking("bogus") == NULL);
    CHECK(orders_queue()->size == 2 && oq_peek(orders_queue()) == o1);                      /* chronological */
    CHECK(o1->rec.stage == ST_PLACED && o1->stages && o1->stages->next == NULL);
    for (int s = ST_PACKED; s <= ST_DELIVERED; s++) { CHECK(order_advance(o1, 1000 + s) == 0); CHECK(o1->rec.stage == s); }
    CHECK(order_advance(o1, 2000) == -1 && o1->rec.stage == ST_DELIVERED);                 /* cannot pass Delivered */
    int len = 0; for (StageNode *n = o1->stages; n; n = n->next) { CHECK(n->stage == len); len++; }
    CHECK(len == STAGE_COUNT);
    CHECK(order_set_stage(o2, ST_SHIPPED, 5000) == 0 && o2->rec.stage == ST_SHIPPED);       /* skipped stages filled */
    CHECK(order_set_stage(o2, ST_PACKED, 5001) == -1);                                      /* no going backwards */
    CHECK(order_set_stage(o2, 9, 5002) == -1);
    stages_rebuild(o2); len = 0; for (StageNode *n = o2->stages; n; n = n->next) len++;
    CHECK(len == 3);
    char t1[24], t2[24]; make_tracking_id(1, 0, t1, sizeof t1); make_tracking_id(2, 0, t2, sizeof t2); CHECK(strcmp(t1, t2) != 0);
    orders_init();
}

static void test_graph(void) {
    printf("graph: Dijkstra + pincode zones\n");
    RouteInfo r;
    CHECK(graph_shortest(0, 0, &r) == 0 && r.distance_km == 0 && r.hops == 1);
    CHECK(graph_shortest(0, 3, &r) == 0 && r.distance_km == 350);                          /* Bengaluru -> Chennai direct */
    CHECK(graph_shortest(0, 1, &r) == 0 && r.distance_km == 980);                          /* direct edge (980) beats via Pune (840+150) */
    CHECK(graph_shortest(0, 2, &r) == 0 && r.distance_km > 1500 && r.distance_km < 3000);  /* multi-hop to Delhi */
    CHECK(r.route[0] == 0 && r.route[r.hops - 1] == 2 && r.hops >= 3);
    CHECK(graph_shortest(0, 99, &r) == -1 && graph_shortest(-1, 2, &r) == -1);
    const char *st = NULL;
    CHECK(hub_for_pincode("560001", &st) == 0 && !strcmp(st, "Karnataka"));
    CHECK(hub_for_pincode("110001", &st) == 2);
    CHECK(hub_for_pincode("000001", NULL) == -1 && hub_for_pincode("12345", NULL) == -1 && hub_for_pincode("12a456", NULL) == -1);
    CHECK(eta_days_for(0) == 1 && eta_days_for(700) == 2 && eta_days_for(701) == 3);
}

static void test_json(void) {
    printf("json: parser + builder\n");
    JNode *j = json_parse("{\"a\":1,\"b\":\"x\\ny\",\"c\":[1,2,{\"d\":true}],\"e\":null,\"u\":\"\\u00e9\"}");
    CHECK(j && json_num(j, "a", 0) == 1 && !strcmp(json_str(j, "b", ""), "x\ny") && json_get(j, "c")->type == J_ARR);
    CHECK(!strcmp(json_str(j, "u", ""), "\xc3\xa9"));
    CHECK(json_num(j, "missing", 7) == 7);
    json_free(j);
    CHECK(json_parse("{\"a\":") == NULL && json_parse("{} trailing") == NULL && json_parse("") == NULL && json_parse("[1,2,") == NULL);
    char deep[200]; memset(deep, '[', 100); deep[100] = 0; CHECK(json_parse(deep) == NULL);  /* depth bomb rejected */
    SB sb; sb_init(&sb); sb_json_str(&sb, "<b>\"hi\"</b>\n");
    CHECK(strchr(sb.buf, '<') == NULL && strstr(sb.buf, "\\\"hi\\\"") && strstr(sb.buf, "\\n"));   /* XSS-safe output */
    sb_free(&sb);
}

int main(void) {
    test_avl_and_search(); test_cart(); test_orders(); test_graph(); test_json();
    printf("\n%d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
