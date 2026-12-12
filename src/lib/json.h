/* A small JSON reader (json.c) for files people write by hand: the screen
 * layouts on the card. Besides plain JSON it takes // and / * * / comments
 * and a comma before a closing bracket.
 *
 * The text is parsed in place: strings are decoded where they are and
 * ended with a NUL, so the nodes point into the text, which must stay as
 * long as they are used. Nodes come from a pool the caller gives; nothing
 * is allocated. Numbers are integers (no fractions or exponents). */
#ifndef JSON_H
#define JSON_H

#include <stdint.h>

enum json_type { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT };

struct json {
    uint8_t type;
    uint16_t line;                      /* where it starts in the text, from 1 */
    int32_t number;                     /* JSON_NUMBER; JSON_BOOL: 0 or 1 */
    const char *string;                 /* JSON_STRING, decoded */
    const char *key;                    /* a member of an object: its name */
    struct json *child;                 /* ARRAY, OBJECT: the first element */
    struct json *next;                  /* the next element of the parent */
};

struct json_error {
    int line, column;
    const char *what;                   /* "expected ':'" ... */
};

/* Parse @text (NUL-ended, changed in place) using up to @n nodes of
 * @pool. Returns the root, or 0 with @err filled in. */
struct json *json_parse(char *text, struct json *pool, int n, struct json_error *err);

/* An object's member called @key, or 0 (also when @obj is 0 or no object) */
const struct json *json_get(const struct json *obj, const char *key);
/* Values with defaults: when @j is 0 or of another type, @dflt */
int32_t json_int(const struct json *j, int32_t dflt);
const char *json_str(const struct json *j, const char *dflt);
int json_bool(const struct json *j, int dflt);
int json_count(const struct json *j);   /* elements of an array or object */

#endif
