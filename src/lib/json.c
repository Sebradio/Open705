/* A small JSON reader: recursive descent over the text, nodes from the
 * caller's pool, strings decoded in place. See json.h. */
#include "json.h"
#include "lib.h"

#define MAX_DEPTH 32

struct parser {
    char *p;                            /* the next character */
    char *line_start;
    int line;
    struct json *pool;
    int used, n, depth;
    struct json_error *err;
};

static struct json *fail(struct parser *ps, const char *what)
{
    if (!ps->err->what) {
        ps->err->line = ps->line;
        ps->err->column = (int)(ps->p - ps->line_start) + 1;
        ps->err->what = what;
    }
    return 0;
}

/* spaces, newlines and comments */
static void skip(struct parser *ps)
{
    for (;;) {
        char c = *ps->p;

        if (c == '\n') {
            ps->p++;
            ps->line++;
            ps->line_start = ps->p;
        } else if (c == ' ' || c == '\t' || c == '\r') {
            ps->p++;
        } else if (c == '/' && ps->p[1] == '/') {
            while (*ps->p && *ps->p != '\n')
                ps->p++;
        } else if (c == '/' && ps->p[1] == '*') {
            ps->p += 2;
            while (*ps->p && !(ps->p[0] == '*' && ps->p[1] == '/')) {
                if (*ps->p == '\n') {
                    ps->line++;
                    ps->line_start = ps->p + 1;
                }
                ps->p++;
            }
            if (*ps->p)
                ps->p += 2;
        } else {
            return;
        }
    }
}

static struct json *node(struct parser *ps, int type)
{
    struct json *j;

    if (ps->used >= ps->n)
        return fail(ps, "too many values for the node pool");
    j = &ps->pool[ps->used++];
    memset(j, 0, sizeof *j);
    j->type = type;
    j->line = ps->line;
    return j;
}

static int hex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* the string at ps->p (on its opening quote), decoded in place; returns
 * its start, NUL-ended, or 0 */
static char *string(struct parser *ps)
{
    char *out = ++ps->p, *start = out;

    for (;;) {
        char c = *ps->p++;

        if (!c || c == '\n')
            return (char *)fail(ps, "a string not closed on its line");
        if (c == '"')
            break;
        if (c != '\\') {
            *out++ = c;
            continue;
        }
        c = *ps->p++;
        switch (c) {
        case '"': case '\\': case '/': *out++ = c; break;
        case 'n': *out++ = '\n'; break;
        case 't': *out++ = '\t'; break;
        case 'r': *out++ = '\r'; break;
        case 'b': *out++ = '\b'; break;
        case 'f': *out++ = '\f'; break;
        case 'u': {
            unsigned u = 0;

            for (int i = 0; i < 4; i++) {
                int h = hex(*ps->p++);

                if (h < 0)
                    return (char *)fail(ps, "a bad \\u escape");
                u = u << 4 | (unsigned)h;
            }
            /* UTF-8; no surrogate pairs (nothing outside the BMP here) */
            if (u < 0x80) {
                *out++ = (char)u;
            } else if (u < 0x800) {
                *out++ = (char)(0xC0 | u >> 6);
                *out++ = (char)(0x80 | (u & 0x3F));
            } else {
                *out++ = (char)(0xE0 | u >> 12);
                *out++ = (char)(0x80 | (u >> 6 & 0x3F));
                *out++ = (char)(0x80 | (u & 0x3F));
            }
            break;
        }
        default:
            return (char *)fail(ps, "a bad escape in a string");
        }
    }
    *out = 0;                           /* the decoded text is never longer */
    return start;
}

static struct json *value(struct parser *ps);

/* elements of an array or members of an object, up to @close */
static struct json *list(struct parser *ps, int type, char close)
{
    struct json *j = node(ps, type), **link;

    if (!j)
        return 0;
    if (++ps->depth > MAX_DEPTH)
        return fail(ps, "nested too deep");
    link = &j->child;
    ps->p++;
    for (;;) {
        const char *key = 0;
        struct json *v;

        skip(ps);
        if (*ps->p == close) {          /* also after a trailing comma */
            ps->p++;
            break;
        }
        if (type == JSON_OBJECT) {
            if (*ps->p != '"')
                return fail(ps, "expected a member name in quotes");
            if (!(key = string(ps)))
                return 0;
            skip(ps);
            if (*ps->p != ':')
                return fail(ps, "expected ':'");
            ps->p++;
        }
        if (!(v = value(ps)))
            return 0;
        v->key = key;
        *link = v;
        link = &v->next;
        skip(ps);
        if (*ps->p == ',') {
            ps->p++;
        } else if (*ps->p != close) {
            return fail(ps, close == '}' ? "expected ',' or '}'" : "expected ',' or ']'");
        }
    }
    ps->depth--;
    return j;
}

static int word(struct parser *ps, const char *w)
{
    int n = (int)strlen(w);

    if (memcmp(ps->p, w, n))
        return 0;
    ps->p += n;
    return 1;
}

static struct json *value(struct parser *ps)
{
    struct json *j;
    char c;

    skip(ps);
    c = *ps->p;
    if (c == '{')
        return list(ps, JSON_OBJECT, '}');
    if (c == '[')
        return list(ps, JSON_ARRAY, ']');
    if (c == '"') {
        if (!(j = node(ps, JSON_STRING)) || !(j->string = string(ps)))
            return 0;
        return j;
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        int neg = c == '-', digits = 0;
        int32_t v = 0;

        if (!(j = node(ps, JSON_NUMBER)))
            return 0;
        if (neg)
            ps->p++;
        while (*ps->p >= '0' && *ps->p <= '9')
            v = v * 10 + (*ps->p++ - '0'), digits++;
        if (!digits)
            return fail(ps, "a bad number");
        if (*ps->p == '.' || *ps->p == 'e' || *ps->p == 'E')
            return fail(ps, "only whole numbers");
        j->number = neg ? -v : v;
        return j;
    }
    if (word(ps, "true") || word(ps, "false")) {
        if (!(j = node(ps, JSON_BOOL)))
            return 0;
        j->number = ps->p[-1] == 'e' && ps->p[-2] == 'u';    /* "true" */
        return j;
    }
    if (word(ps, "null"))
        return node(ps, JSON_NULL);
    return fail(ps, c ? "expected a value" : "the text ends too soon");
}

struct json *json_parse(char *text, struct json *pool, int n, struct json_error *err)
{
    struct parser ps = { text, text, 1, pool, 0, n, 0, err };
    struct json *root;

    err->line = err->column = 0;
    err->what = 0;
    if (!(root = value(&ps)))
        return 0;
    skip(&ps);
    if (*ps.p)
        return fail(&ps, "more after the end of the value");
    return root;
}

/* ------------------------------------------------------------ queries */

static int same(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return *a == *b;
}

const struct json *json_get(const struct json *obj, const char *key)
{
    if (!obj || obj->type != JSON_OBJECT)
        return 0;
    for (const struct json *m = obj->child; m; m = m->next)
        if (same(m->key, key))
            return m;
    return 0;
}

int32_t json_int(const struct json *j, int32_t dflt)
{
    return j && j->type == JSON_NUMBER ? j->number : dflt;
}

const char *json_str(const struct json *j, const char *dflt)
{
    return j && j->type == JSON_STRING ? j->string : dflt;
}

int json_bool(const struct json *j, int dflt)
{
    return j && j->type == JSON_BOOL ? (int)j->number : dflt;
}

int json_count(const struct json *j)
{
    int n = 0;

    if (j && (j->type == JSON_ARRAY || j->type == JSON_OBJECT))
        for (const struct json *c = j->child; c; c = c->next)
            n++;
    return n;
}
