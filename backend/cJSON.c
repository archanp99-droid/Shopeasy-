#include "cJSON.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <ctype.h>

#define MAX_DEPTH 24

typedef struct { const char *p; int depth; int err; } P;

static void skip(P *s) { while (*s->p && isspace((unsigned char)*s->p)) s->p++; }
static JNode *node_new(JType t) { JNode *n = calloc(1, sizeof *n); if (n) n->type = t; return n; }

void json_free(JNode *n) {
    while (n) { JNode *nx = n->next; free(n->key); free(n->str); json_free(n->child); free(n); n = nx; }
}

static void put_utf8(SB *o, unsigned cp) {
    if (cp < 0x80) sb_putc(o, (char)cp);
    else if (cp < 0x800) { sb_putc(o, (char)(0xC0 | (cp >> 6))); sb_putc(o, (char)(0x80 | (cp & 0x3F))); }
    else { sb_putc(o, (char)(0xE0 | (cp >> 12))); sb_putc(o, (char)(0x80 | ((cp >> 6) & 0x3F))); sb_putc(o, (char)(0x80 | (cp & 0x3F))); }
}

static char *parse_string(P *s) {
    if (*s->p != '"') { s->err = 1; return NULL; }
    s->p++;
    SB o; sb_init(&o);
    while (*s->p && *s->p != '"') {
        if (*s->p == '\\') {
            s->p++;
            switch (*s->p) {
                case 'n': sb_putc(&o, '\n'); break; case 't': sb_putc(&o, '\t'); break;
                case 'r': sb_putc(&o, '\r'); break; case 'b': sb_putc(&o, '\b'); break;
                case 'f': sb_putc(&o, '\f'); break; case '/': sb_putc(&o, '/'); break;
                case '\\': sb_putc(&o, '\\'); break; case '"': sb_putc(&o, '"'); break;
                case 'u': {
                    unsigned cp = 0;
                    for (int i = 1; i <= 4; i++) {
                        char c = s->p[i];
                        if (!isxdigit((unsigned char)c)) { s->err = 1; sb_free(&o); return NULL; }
                        cp = cp * 16 + (unsigned)(isdigit((unsigned char)c) ? c - '0' : (tolower(c) - 'a' + 10));
                    }
                    put_utf8(&o, cp); s->p += 4; break;
                }
                default: s->err = 1; sb_free(&o); return NULL;
            }
            s->p++;
        } else sb_putc(&o, *s->p++);
    }
    if (*s->p != '"') { s->err = 1; sb_free(&o); return NULL; }
    s->p++;
    return o.buf ? o.buf : strdup("");
}

static JNode *parse_value(P *s);

static JNode *parse_container(P *s, JType t) {
    char close = (t == J_ARR) ? ']' : '}';
    JNode *n = node_new(t), *last = NULL;
    if (!n || ++s->depth > MAX_DEPTH) { s->err = 1; free(n); return NULL; }
    s->p++; skip(s);
    if (*s->p == close) { s->p++; s->depth--; return n; }
    for (;;) {
        skip(s);
        char *key = NULL;
        if (t == J_OBJ) {
            key = parse_string(s);
            if (!key) goto fail;
            skip(s);
            if (*s->p != ':') { free(key); goto fail; }
            s->p++; skip(s);
        }
        JNode *v = parse_value(s);
        if (!v) { free(key); goto fail; }
        v->key = key;
        if (last) last->next = v; else n->child = v;
        last = v;
        skip(s);
        if (*s->p == ',') { s->p++; continue; }
        if (*s->p == close) { s->p++; break; }
        goto fail;
    }
    s->depth--;
    return n;
fail:
    s->err = 1; json_free(n); return NULL;
}

static JNode *parse_value(P *s) {
    skip(s);
    char c = *s->p;
    if (c == '{') return parse_container(s, J_OBJ);
    if (c == '[') return parse_container(s, J_ARR);
    if (c == '"') {
        char *str = parse_string(s); if (!str) return NULL;
        JNode *n = node_new(J_STR); if (!n) { free(str); return NULL; }
        n->str = str; return n;
    }
    if (!strncmp(s->p, "true", 4)) { s->p += 4; JNode *n = node_new(J_BOOL); if (n) n->num = 1; return n; }
    if (!strncmp(s->p, "false", 5)) { s->p += 5; return node_new(J_BOOL); }
    if (!strncmp(s->p, "null", 4)) { s->p += 4; return node_new(J_NULL); }
    if (c == '-' || isdigit((unsigned char)c)) {
        char *end; double d = strtod(s->p, &end);
        if (end == s->p) { s->err = 1; return NULL; }
        s->p = end; JNode *n = node_new(J_NUM); if (n) n->num = d; return n;
    }
    s->err = 1; return NULL;
}

JNode *json_parse(const char *text) {
    if (!text) return NULL;
    P s = { text, 0, 0 };
    JNode *n = parse_value(&s);
    if (!n || s.err) { json_free(n); return NULL; }
    skip(&s);
    if (*s.p) { json_free(n); return NULL; }
    return n;
}

JNode *json_get(const JNode *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return NULL;
    for (JNode *c = obj->child; c; c = c->next) if (c->key && !strcmp(c->key, key)) return c;
    return NULL;
}
const char *json_str(const JNode *obj, const char *key, const char *def) {
    JNode *n = json_get(obj, key); return (n && n->type == J_STR && n->str) ? n->str : def;
}
double json_num(const JNode *obj, const char *key, double def) {
    JNode *n = json_get(obj, key);
    if (!n) return def;
    if (n->type == J_NUM || n->type == J_BOOL) return n->num;
    if (n->type == J_STR && n->str) return atof(n->str);  /* tolerate "5" */
    return def;
}

/* ---- string builder ---- */
void sb_init(SB *sb) { sb->buf = NULL; sb->len = sb->cap = 0; }
void sb_free(SB *sb) { free(sb->buf); sb_init(sb); }
static int sb_reserve(SB *sb, size_t extra) {
    if (sb->len + extra + 1 <= sb->cap) return 1;
    size_t nc = sb->cap ? sb->cap : 256;
    while (nc < sb->len + extra + 1) nc *= 2;
    char *nb = realloc(sb->buf, nc);
    if (!nb) return 0;
    sb->buf = nb; sb->cap = nc; return 1;
}
void sb_putc(SB *sb, char c) { if (!sb_reserve(sb, 1)) return; sb->buf[sb->len++] = c; sb->buf[sb->len] = 0; }
void sb_puts(SB *sb, const char *s) {
    size_t n = strlen(s); if (!sb_reserve(sb, n)) return;
    memcpy(sb->buf + sb->len, s, n); sb->len += n; sb->buf[sb->len] = 0;
}
void sb_printf(SB *sb, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    va_list cp; va_copy(cp, ap);
    int n = vsnprintf(NULL, 0, fmt, cp); va_end(cp);
    if (n > 0 && sb_reserve(sb, (size_t)n)) { vsnprintf(sb->buf + sb->len, (size_t)n + 1, fmt, ap); sb->len += (size_t)n; }
    va_end(ap);
}
void sb_json_str(SB *sb, const char *s) {
    sb_putc(sb, '"');
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
            case '"': sb_puts(sb, "\\\""); break; case '\\': sb_puts(sb, "\\\\"); break;
            case '\n': sb_puts(sb, "\\n"); break; case '\r': sb_puts(sb, "\\r"); break;
            case '\t': sb_puts(sb, "\\t"); break;
            case '<': sb_puts(sb, "\\u003c"); break; case '>': sb_puts(sb, "\\u003e"); break;
            case '&': sb_puts(sb, "\\u0026"); break;
            default: if (c < 0x20) sb_printf(sb, "\\u%04x", c); else sb_putc(sb, (char)c);
        }
    }
    sb_putc(sb, '"');
}
