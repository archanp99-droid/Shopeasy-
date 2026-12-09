#ifndef CATALOG_H
#define CATALOG_H
#include <stddef.h>

#define CAT_MAX_RESULTS 256

typedef struct Product {
    int id;
    char name[96];
    char category[32];
    char brand[32];
    double price;
    double original_price;
    double rating;
    int stock;
    char image[96];
    char desc[256];
} Product;

/* AVL tree keyed by product id: O(log n) lookup */
typedef struct AvlNode { Product p; struct AvlNode *left, *right; int height; } AvlNode;

/* Hash table with chaining: key -> list of product ids */
typedef struct HEntry { char key[48]; int *ids; int n, cap; struct HEntry *next; } HEntry;
#define HT_SIZE 211
typedef struct { HEntry *buckets[HT_SIZE]; } HashTable;

typedef struct { AvlNode *root; HashTable by_category; HashTable by_keyword; int count; } Catalog;

void catalog_init(Catalog *c);
void catalog_free(Catalog *c);
int  catalog_insert(Catalog *c, const Product *p);         /* 0 ok, -1 dup/err */
Product *catalog_find(const Catalog *c, int id);           /* AVL search */
void catalog_inorder(const Catalog *c, void (*cb)(Product *, void *), void *ud);
int  catalog_height(const Catalog *c);
/* All return number of ids written to out (<= max). */
int  catalog_by_category(const Catalog *c, const char *cat, int *out, int max);
int  catalog_search(const Catalog *c, const char *query, int *out, int max);
int  catalog_suggest(const Catalog *c, const char *prefix, char out[][96], int max);
int  catalog_categories(const Catalog *c, char out[][32], int max);
#endif
