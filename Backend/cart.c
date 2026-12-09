#include "cart.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

void cart_init(Cart *c) { c->head = c->tail = NULL; c->count = 0; }
void cart_clear(Cart *c) {
    CartNode *n = c->head;
    while (n) { CartNode *nx = n->next; free(n); n = nx; }
    cart_init(c);
}
CartNode *cart_find(const Cart *c, int pid) {
    for (CartNode *n = c->head; n; n = n->next) if (n->product_id == pid) return n;
    return NULL;
}
static void link_tail(Cart *c, CartNode *n) {
    n->prev = c->tail; n->next = NULL;
    if (c->tail) c->tail->next = n; else c->head = n;
    c->tail = n; c->count++;
}
CartNode *cart_add(Cart *c, int pid, int qty) {
    if (qty < 1) return NULL;
    CartNode *n = cart_find(c, pid);
    if (n) { if (n->qty + qty > CART_MAX_QTY) return NULL; n->qty += qty; return n; }
    if (c->count >= CART_MAX_ITEMS || qty > CART_MAX_QTY) return NULL;
    n = calloc(1, sizeof *n); if (!n) return NULL;
    n->product_id = pid; n->qty = qty; link_tail(c, n); return n;
}
void cart_unlink(Cart *c, CartNode *n) {
    if (n->prev) n->prev->next = n->next; else c->head = n->next;
    if (n->next) n->next->prev = n->prev; else c->tail = n->prev;
    c->count--; free(n);
}
int cart_set_qty(Cart *c, int pid, int qty) {
    CartNode *n = cart_find(c, pid);
    if (!n || qty < 1 || qty > CART_MAX_QTY) return -1;
    n->qty = qty; return 0;
}
int cart_adjust(Cart *c, int pid, int delta) {
    CartNode *n = cart_find(c, pid); if (!n) return -1;
    int q = n->qty + delta;
    if (q > CART_MAX_QTY) return -1;
    if (q <= 0) { cart_unlink(c, n); return 0; }
    n->qty = q; return q;
}
int cart_position(const Cart *c, const CartNode *t) {
    int i = 0; for (CartNode *n = c->head; n; n = n->next, i++) if (n == t) return i;
    return -1;
}
CartNode *cart_insert_at(Cart *c, int pos, int pid, int qty) {
    if (c->count >= CART_MAX_ITEMS || cart_find(c, pid)) return NULL;
    CartNode *n = calloc(1, sizeof *n); if (!n) return NULL;
    n->product_id = pid; n->qty = qty;
    if (pos <= 0 || !c->head) {                       /* at head */
        n->next = c->head; n->prev = NULL;
        if (c->head) c->head->prev = n; else c->tail = n;
        c->head = n; c->count++; return n;
    }
    CartNode *cur = c->head; int i = 0;
    while (cur->next && i < pos - 1) { cur = cur->next; i++; }
    n->prev = cur; n->next = cur->next;
    if (cur->next) cur->next->prev = n; else c->tail = n;
    cur->next = n; c->count++; return n;
}

int undo_push(UndoStack *s, UndoEntry e) {
    if (s->top == STACK_MAX) { memmove(&s->a[0], &s->a[1], (STACK_MAX - 1) * sizeof(UndoEntry)); s->top--; }
    s->a[s->top++] = e; return 0;
}
int undo_pop(UndoStack *s, UndoEntry *out) {
    if (s->top == 0) return -1;
    *out = s->a[--s->top]; return 0;
}
void view_push(ViewStack *s, int pid) {
    for (int i = 0; i < s->top; i++) if (s->a[i] == pid) {   /* move to top */
        memmove(&s->a[i], &s->a[i + 1], (size_t)(s->top - i - 1) * sizeof(int)); s->top--; break;
    }
    if (s->top == HISTORY_MAX) { memmove(&s->a[0], &s->a[1], (HISTORY_MAX - 1) * sizeof(int)); s->top--; }
    s->a[s->top++] = pid;
}

/* ---- sessions ---- */
static Session g_sessions[MAX_SESSIONS];

int session_id_valid(const char *id) {
    size_t n = id ? strlen(id) : 0;
    if (n < 12 || n > 39) return 0;
    for (size_t i = 0; i < n; i++) if (!isalnum((unsigned char)id[i]) && id[i] != '-' && id[i] != '_') return 0;
    return 1;
}
Session *session_get(const char *id, int create) {
    if (!session_id_valid(id)) return NULL;
    Session *free_slot = NULL, *oldest = NULL;
    for (int i = 0; i < MAX_SESSIONS; i++) {
        Session *s = &g_sessions[i];
        if (s->used && !strcmp(s->id, id)) { s->last_seen = time(NULL); return s; }
        if (!s->used && !free_slot) free_slot = s;
        if (s->used && (!oldest || s->last_seen < oldest->last_seen)) oldest = s;
    }
    if (!create) return NULL;
    Session *s = free_slot;
    if (!s) { s = oldest; cart_clear(&s->cart); }
    memset(s, 0, sizeof *s);
    s->used = 1; strncpy(s->id, id, sizeof s->id - 1); s->last_seen = time(NULL);
    cart_init(&s->cart); return s;
}
int session_count(void) { return MAX_SESSIONS; }
Session *session_at(int i) { return (i >= 0 && i < MAX_SESSIONS && g_sessions[i].used) ? &g_sessions[i] : NULL; }
