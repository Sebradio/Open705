/* json.c: values, nesting, comments, escapes, errors and their places */
#include "host.h"
#include "json.h"
#include "lib.h"

static struct json pool[64];
static struct json_error err;

static struct json *parse(const char *text)
{
    static char buf[512];

    memcpy(buf, text, strlen(text) + 1);
    return json_parse(buf, pool, 64, &err);
}

static void test_values(void)
{
    struct json *r = parse("{ \"n\": -42, \"s\": \"hi\", \"t\": true, \"f\": false, \"z\": null,"
                           "  \"a\": [1, 2, 3], \"o\": { \"x\": 7 } }");

    CHECK(r != 0);
    CHECK_EQ(json_int(json_get(r, "n"), 0), -42);
    CHECK_STR(json_str(json_get(r, "s"), "?"), "hi");
    CHECK_EQ(json_bool(json_get(r, "t"), -1), 1);
    CHECK_EQ(json_bool(json_get(r, "f"), -1), 0);
    CHECK_EQ(json_get(r, "z")->type, JSON_NULL);
    CHECK_EQ(json_count(json_get(r, "a")), 3);
    CHECK_EQ(json_get(r, "a")->child->next->number, 2);
    CHECK_EQ(json_int(json_get(json_get(r, "o"), "x"), 0), 7);
    /* defaults: missing, or another type */
    CHECK_EQ(json_int(json_get(r, "missing"), 5), 5);
    CHECK_EQ(json_int(json_get(r, "s"), 5), 5);
    CHECK_STR(json_str(json_get(r, "n"), "dflt"), "dflt");
    CHECK(json_get(json_get(r, "a"), "x") == 0);
}

static void test_hand_written(void)
{
    /* comments, a trailing comma, line numbers of the nodes */
    struct json *r = parse("// the layout\n"
                           "{\n"
                           "  /* two\n     lines */ \"a\": 1,\n"
                           "  \"b\": [ \"x\", ],   // more\n"
                           "}\n");

    CHECK(r != 0);
    CHECK_EQ(json_int(json_get(r, "a"), 0), 1);
    CHECK_EQ(json_get(r, "a")->line, 4);
    CHECK_EQ(json_count(json_get(r, "b")), 1);
    CHECK_EQ(json_get(r, "b")->line, 5);
}

static void test_escapes(void)
{
    /* in JSON: ["a\"b\\c\n", "\u00b1", "\u4e2d"] */
    struct json *r = parse("[\"a\\\"b\\\\c\\n\", \"\\u00b1\", \"\\u4e2d\"]");

    CHECK(r != 0);
    if (!r)
        return;
    CHECK_STR(r->child->string, "a\"b\\c\n");
    CHECK_STR(r->child->next->string, "\xC2\xB1");
    CHECK_STR(r->child->next->next->string, "\xE4\xB8\xAD");
}

static void test_errors(void)
{
    CHECK(parse("{ \"a\" 1 }") == 0);
    CHECK_STR(err.what, "expected ':'");
    CHECK_EQ(err.line, 1);
    CHECK_EQ(err.column, 7);
    CHECK(parse("{\n  \"a\": 1\n  \"b\": 2\n}") == 0);
    CHECK_STR(err.what, "expected ',' or '}'");
    CHECK_EQ(err.line, 3);
    CHECK(parse("[1, 2") == 0);
    CHECK(parse("[1.5]") == 0);
    CHECK_STR(err.what, "only whole numbers");
    CHECK(parse("\"open") == 0);
    CHECK(parse("{} x") == 0);
    CHECK(parse("") == 0);
    /* the pool runs out */
    {
        static char big[400];
        int n = 0;

        big[n++] = '[';
        for (int i = 0; i < 100; i++)
            big[n++] = '0', big[n++] = ',';
        big[n++] = ']';
        big[n] = 0;
        CHECK(json_parse(big, pool, 64, &err) == 0);
        CHECK_STR(err.what, "too many values for the node pool");
    }
}

int main(void)
{
    test_values();
    test_hand_written();
    test_escapes();
    test_errors();
    return check_done("test_json");
}
