/* Minimal JSON parser + string builder (cJSON-style subset, written for ShopEasy). */
#ifndef CJSON_H
#define CJSON_H
#include <stddef.h>

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;
typedef struct JNode {
    JType type;
    char *key;            /* set when node is an object member */
    char *str;            /* J_STR */
    double num;           /* J_NUM / J_BOOL */
    struct JNode *child;  /* first child (J_ARR / J_OBJ) */
    struct JNode *next;   /* next sibling */
} JNode;

JNode *json_parse(const char *s);            /* NULL on error */
void json_free(JNode *n);
JNode *json_get(const JNode *obj, const char *key);
const char *json_str(const JNode *obj, const char *key, const char *def);
double json_num(const JNode *obj, const char *key, double def);

/* Growable string builder used to emit JSON. */
typedef struct { char *buf; size_t len, cap; } SB;
void sb_init(SB *sb);
void sb_free(SB *sb);
void sb_puts(SB *sb, const char *s);
void sb_putc(SB *sb, char c);
void sb_printf(SB *sb, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void sb_json_str(SB *sb, const char *s);     /* emits quoted, escaped string */
#endif
