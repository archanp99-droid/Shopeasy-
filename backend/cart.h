#ifndef CART_H
#define CART_H
#include <time.h>

#define CART_MAX_ITEMS 25
#define CART_MAX_QTY 10
#define STACK_MAX 32
#define HISTORY_MAX 12
#define MAX_SESSIONS 512

/* Doubly linked list: O(1) insert at tail, O(1) unlink given a node */
typedef struct CartNode { int product_id; int qty; struct CartNode *prev, *next; } CartNode;
typedef struct { CartNode *head, *tail; int count; } Cart;

void cart_init(Cart *c);
void cart_clear(Cart *c);
CartNode *cart_find(const Cart *c, int product_id);
CartNode *cart_add(Cart *c, int product_id, int qty);             /* append or increment; NULL if full/over max */
int  cart_set_qty(Cart *c, int product_id, int qty);              /* 0 ok, -1 not found / bad qty */
int  cart_adjust(Cart *c, int product_id, int delta);             /* +1/-1; removes item at 0. returns new qty or -1 */
int  cart_position(const Cart *c, const CartNode *n);
CartNode *cart_insert_at(Cart *c, int pos, int product_id, int qty);
void cart_unlink(Cart *c, CartNode *n);                           /* frees node */

/* Array-backed LIFO stack of removed cart lines (undo) */
typedef struct { int product_id, qty, pos; } UndoEntry;
typedef struct { UndoEntry a[STACK_MAX]; int top; } UndoStack;
int undo_push(UndoStack *s, UndoEntry e);   /* drops oldest when full */
int undo_pop(UndoStack *s, UndoEntry *out); /* 0 ok, -1 empty */

/* Recently viewed products (LIFO, unique, bounded) */
typedef struct { int a[HISTORY_MAX]; int top; } ViewStack;
void view_push(ViewStack *s, int product_id);

typedef struct {
    int used;
    char id[40];
    Cart cart;
    UndoStack undo;
    ViewStack viewed;
    time_t last_seen;
} Session;

int session_id_valid(const char *id);
Session *session_get(const char *id, int create);   /* evicts least-recently used when full */
int session_count(void);
Session *session_at(int i);                         /* for persistence loops */
#endif
