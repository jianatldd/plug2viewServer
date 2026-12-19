#ifndef P2V_GOOGLE_JSON_H
#define P2V_GOOGLE_JSON_H
#include <ctype.h>
#include <string.h>
static int unhex(int c) { if (c >= '0' && c <= '9') return c - '0'; c = tolower(c); return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
/* Bounded JSON parser. Tokens retain exact JSON spelling so requestId can be echoed
 * without interpolation or unescaping. Reject malformed JSON, excess nesting and
 * duplicate object keys instead of matching command names inside arbitrary strings. */
struct jt { int start, end, next, count; char type; };
struct jp { const char *s; int pos, n; struct jt t[256]; };
static void ws(struct jp *p) { while (strchr(" \t\r\n", p->s[p->pos]) && p->s[p->pos]) p->pos++; }
static int value(struct jp *p, int depth) {
    ws(p); if (depth > 16 || p->n >= 256) return -1;
    int i = p->n++; struct jt *t = &p->t[i]; t->start = p->pos; t->type = p->s[p->pos++]; t->count = 0;
    if (t->type == '{' || t->type == '[') {
        char end = t->type == '{' ? '}' : ']'; ws(p);
        if (p->s[p->pos] != end) for (;;) {
            if (t->type == '{') {
                ws(p); if (p->s[p->pos] != '"') return -1;
                int k = value(p, depth + 1); if (k < 0) return -1;
                for (int j = i + 1; j < k; j = p->t[p->t[j].next].next)
                    if (p->t[j].end - p->t[j].start == p->t[k].end - p->t[k].start && !memcmp(p->s + p->t[j].start, p->s + p->t[k].start, p->t[k].end - p->t[k].start)) return -1;
                ws(p); if (p->s[p->pos++] != ':') return -1;
            }
            if (value(p, depth + 1) < 0) return -1; t->count++; ws(p);
            if (p->s[p->pos] == end) break;
            if (p->s[p->pos++] != ',') return -1;
        }
        p->pos++;
    } else if (t->type == '"') {
        while (p->s[p->pos] && p->s[p->pos] != '"') {
            unsigned char c = p->s[p->pos++]; if (c < 32) return -1;
            if (c == '\\') {
                c = p->s[p->pos++]; if (!c || !strchr("\"\\/bfnrtu", c)) return -1;
                if (c == 'u') for (int j = 0; j < 4; j++) { if (!p->s[p->pos] || unhex(p->s[p->pos++]) < 0) return -1; }
            }
        }
        if (p->s[p->pos++] != '"') return -1;
    } else {
        p->pos--;
        if (!strncmp(p->s + p->pos, "true", 4) || !strncmp(p->s + p->pos, "null", 4)) p->pos += 4;
        else if (!strncmp(p->s + p->pos, "false", 5)) p->pos += 5;
        else {
            if (p->s[p->pos] == '-') p->pos++;
            if (p->s[p->pos] == '0') p->pos++;
            else { if (!isdigit((unsigned char)p->s[p->pos])) return -1; while (isdigit((unsigned char)p->s[p->pos])) p->pos++; }
            if (p->s[p->pos] == '.') { p->pos++; if (!isdigit((unsigned char)p->s[p->pos])) return -1; while (isdigit((unsigned char)p->s[p->pos])) p->pos++; }
            if (p->s[p->pos] == 'e' || p->s[p->pos] == 'E') { p->pos++; if (p->s[p->pos] == '+' || p->s[p->pos] == '-') p->pos++; if (!isdigit((unsigned char)p->s[p->pos])) return -1; while (isdigit((unsigned char)p->s[p->pos])) p->pos++; }
        }
    }
    t->end = p->pos; t->next = p->n; return i;
}
static int jeq(struct jp *p, int i, const char *s) { return i >= 0 && p->t[i].type == '"' && p->t[i].end - p->t[i].start == (int)strlen(s) + 2 && !memcmp(p->s + p->t[i].start + 1, s, strlen(s)); }
static int field(struct jp *p, int i, const char *key) {
    if (i < 0 || p->t[i].type != '{') return -1;
    for (int j = i + 1; j < p->t[i].next; j = p->t[p->t[j].next].next) if (jeq(p, j, key)) return p->t[j].next;
    return -1;
}
static inline int single(struct jp *p, int i) { return i >= 0 && p->t[i].type == '[' && p->t[i].count == 1 ? i + 1 : -1; }
static inline int contains(struct jp *p, int i, const char *s) {
    if (i < 0 || p->t[i].type != '[') return 0;
    for (int j = i + 1; j < p->t[i].next; j = p->t[j].next) if (jeq(p, j, s)) return 1;
    return 0;
}
/* SDP is ASCII; accept JSON escaping without interpreting keys or commands. */
static int jtext(struct jp *p, int i, char *out, size_t cap) {
    if (i < 0 || p->t[i].type != '"') return 0; size_t n = 0;
    for (int k = p->t[i].start + 1; k < p->t[i].end - 1; k++) {
        unsigned c = (unsigned char)p->s[k];
        if (c == '\\') {
            c = p->s[++k];
            if (c == 'r') c = '\r'; else if (c == 'n') c = '\n'; else if (c == 't') c = '\t';
            else if (c == 'u') { c = 0; for (int z = 0; z < 4; z++) c = c * 16 + unhex(p->s[++k]); }
            else if (c != '"' && c != '\\' && c != '/') return 0;
        }
        if (!c || c > 127 || n + 1 >= cap) return 0; out[n++] = c;
    }
    out[n] = 0; return 1;
}
#endif
