#include "catalog.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <stdio.h>

/* ---------- AVL ---------- */
static int h(AvlNode *n) { return n ? n->height : 0; }
static int mx(int a, int b) { return a > b ? a : b; }
static void upd(AvlNode *n) { n->height = 1 + mx(h(n->left), h(n->right)); }
static AvlNode *rot_r(AvlNode *y) { AvlNode *x = y->left; y->left = x->right; x->right = y; upd(y); upd(x); return x; }
static AvlNode *rot_l(AvlNode *x) { AvlNode *y = x->right; x->right = y->left; y->left = x; upd(x); upd(y); return y; }

static AvlNode *avl_insert(AvlNode *n, const Product *p, int *ok) {
    if (!n) {
        AvlNode *nn = calloc(1, sizeof *nn);
        if (!nn) { *ok = 0; return NULL; }
        nn->p = *p; nn->height = 1; return nn;
    }
    if (p->id < n->p.id) n->left = avl_insert(n->left, p, ok);
    else if (p->id > n->p.id) n->right = avl_insert(n->right, p, ok);
    else { *ok = 0; return n; }
    upd(n);
    int bal = h(n->left) - h(n->right);
    if (bal > 1) { if (p->id > n->left->p.id) n->left = rot_l(n->left); return rot_r(n); }
    if (bal < -1) { if (p->id < n->right->p.id) n->right = rot_r(n->right); return rot_l(n); }
    return n;
}
static void avl_free(AvlNode *n) { if (!n) return; avl_free(n->left); avl_free(n->right); free(n); }
static void avl_walk(AvlNode *n, void (*cb)(Product *, void *), void *ud) {
    if (!n) return;
    avl_walk(n->left, cb, ud);
    cb(&n->p, ud);
    avl_walk(n->right, cb, ud);
}

/* ---------- hash table ---------- */
static unsigned hash_str(const char *s) { unsigned x = 5381; while (*s) x = x * 33 + (unsigned char)*s++; return x % HT_SIZE; }

static void lower_copy(char *dst, size_t n, const char *src) {
    size_t i = 0;
    for (; src[i] && i + 1 < n; i++) dst[i] = (char)tolower((unsigned char)src[i]);
    dst[i] = 0;
}

static HEntry *ht_get(const HashTable *t, const char *key) {
    for (HEntry *e = t->buckets[hash_str(key)]; e; e = e->next) if (!strcmp(e->key, key)) return e;
    return NULL;
}
static void ht_add(HashTable *t, const char *key, int id) {
    HEntry *e = ht_get(t, key);
    if (!e) {
        e = calloc(1, sizeof *e); if (!e) return;
        strncpy(e->key, key, sizeof e->key - 1);
        unsigned b = hash_str(key); e->next = t->buckets[b]; t->buckets[b] = e;
    }
    for (int i = 0; i < e->n; i++) if (e->ids[i] == id) return;
    if (e->n == e->cap) {
        int nc = e->cap ? e->cap * 2 : 8; int *ni = realloc(e->ids, (size_t)nc * sizeof(int));
        if (!ni) return;
        e->ids = ni; e->cap = nc;
    }
    e->ids[e->n++] = id;
}
static void ht_free(HashTable *t) {
    for (int b = 0; b < HT_SIZE; b++) for (HEntry *e = t->buckets[b], *nx; e; e = nx) { nx = e->next; free(e->ids); free(e); }
    memset(t, 0, sizeof *t);
}

/* split text into lowercase alphanumeric tokens */
static int tokenize(const char *text, char toks[][48], int max) {
    int n = 0; size_t k = 0; char cur[48];
    for (const char *p = text;; p++) {
        if (*p && isalnum((unsigned char)*p)) { if (k < sizeof cur - 1) cur[k++] = (char)tolower((unsigned char)*p); }
        else { if (k > 0 && n < max) { cur[k] = 0; strcpy(toks[n++], cur); } k = 0; if (!*p) break; }
    }
    return n;
}

/* ---------- catalog ---------- */
void catalog_init(Catalog *c) { memset(c, 0, sizeof *c); }
void catalog_free(Catalog *c) { avl_free(c->root); ht_free(&c->by_category); ht_free(&c->by_keyword); memset(c, 0, sizeof *c); }

int catalog_insert(Catalog *c, const Product *p) {
    int ok = 1;
    c->root = avl_insert(c->root, p, &ok);
    if (!ok) return -1;
    c->count++;
    char key[48]; lower_copy(key, sizeof key, p->category);
    ht_add(&c->by_category, key, p->id);
    char toks[24][48]; char text[256];
    snprintf(text, sizeof text, "%s %s %s", p->name, p->brand, p->category);
    int n = tokenize(text, toks, 24);
    for (int i = 0; i < n; i++) ht_add(&c->by_keyword, toks[i], p->id);
    return 0;
}

Product *catalog_find(const Catalog *c, int id) {
    AvlNode *n = c->root;
    while (n) { if (id == n->p.id) return &n->p; n = id < n->p.id ? n->left : n->right; }
    return NULL;
}
void catalog_inorder(const Catalog *c, void (*cb)(Product *, void *), void *ud) { avl_walk(c->root, cb, ud); }
int catalog_height(const Catalog *c) { return h(c->root); }

int catalog_by_category(const Catalog *c, const char *cat, int *out, int max) {
    char key[48]; lower_copy(key, sizeof key, cat);
    HEntry *e = ht_get(&c->by_category, key); if (!e) return 0;
    int n = e->n < max ? e->n : max;
    memcpy(out, e->ids, (size_t)n * sizeof(int)); return n;
}

static int in_set(const int *a, int n, int id) { for (int i = 0; i < n; i++) if (a[i] == id) return 1; return 0; }

/* ids matching one token: exact hash hit, else prefix scan of the keyword table */
static int token_ids(const Catalog *c, const char *tok, int *out, int max) {
    int n = 0; HEntry *e = ht_get(&c->by_keyword, tok);
    if (e) { for (int i = 0; i < e->n && n < max; i++) out[n++] = e->ids[i]; return n; }
    size_t len = strlen(tok);
    for (int b = 0; b < HT_SIZE; b++)
        for (HEntry *x = c->by_keyword.buckets[b]; x; x = x->next)
            if (!strncmp(x->key, tok, len))
                for (int i = 0; i < x->n && n < max; i++) if (!in_set(out, n, x->ids[i])) out[n++] = x->ids[i];
    return n;
}

int catalog_search(const Catalog *c, const char *query, int *out, int max) {
    char toks[6][48]; int nt = tokenize(query, toks, 6);
    if (nt == 0) return 0;
    int cap = CAT_MAX_RESULTS; int *acc = malloc((size_t)cap * sizeof(int)), *cur = malloc((size_t)cap * sizeof(int));
    if (!acc || !cur) { free(acc); free(cur); return 0; }
    int na = token_ids(c, toks[0], acc, cap);
    for (int t = 1; t < nt && na > 0; t++) {            /* AND across tokens */
        int nc = token_ids(c, toks[t], cur, cap), k = 0;
        for (int i = 0; i < na; i++) if (in_set(cur, nc, acc[i])) acc[k++] = acc[i];
        na = k;
    }
    if (na > max) na = max;
    memcpy(out, acc, (size_t)na * sizeof(int));
    free(acc); free(cur); return na;
}

typedef struct { char (*out)[96]; int n, max; const char *prefix; size_t plen; } SugCtx;
static void sug_cb(Product *p, void *ud) {
    SugCtx *s = ud; if (s->n >= s->max) return;
    char nm[96]; lower_copy(nm, sizeof nm, p->name);
    if (strstr(nm, s->prefix)) { strncpy(s->out[s->n], p->name, 95); s->out[s->n][95] = 0; s->n++; }
}
int catalog_suggest(const Catalog *c, const char *prefix, char out[][96], int max) {
    char low[64]; lower_copy(low, sizeof low, prefix);
    if (!low[0]) return 0;
    SugCtx s = { out, 0, max, low, strlen(low) };
    catalog_inorder(c, sug_cb, &s); return s.n;
}

int catalog_categories(const Catalog *c, char out[][32], int max) {
    int n = 0;
    for (int b = 0; b < HT_SIZE; b++) for (HEntry *e = c->by_category.buckets[b]; e; e = e->next) {
        if (n >= max) return n;
        int id = e->ids[0]; Product *p = catalog_find(c, id);
        if (p) { strncpy(out[n], p->category, 31); out[n][31] = 0; n++; }
    }
    return n;
}
