/* Edge-case tests for core get/set, string pool, and utility functions. */

#include "cfgpack/cfgpack.h"

#include "test.h"

#include <stdio.h>
#include <string.h>

static void make_schema(cfgpack_schema_t *schema,
                        cfgpack_entry_t *entries,
                        size_t n) {
    snprintf(schema->map_name, sizeof(schema->map_name), "test");
    schema->version = 1;
    schema->entry_count = n;
    schema->entries = entries;
    for (size_t i = 0; i < n; ++i) {
        entries[i].index = (uint16_t)(i + 1);
        snprintf(entries[i].name, sizeof(entries[i].name), "e%zu", i);
        entries[i].type = CFGPACK_TYPE_U8;
        entries[i].has_default = 0;
    }
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 1. cfgpack_get with index not in schema -> ERR_MISSING
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_get_invalid_index) {
    LOG_SECTION("cfgpack_get with index not in schema");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    cfgpack_value_t v;
    char str_pool[1];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 1);

    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    LOG("Context initialized with 1 entry at index 1");

    LOG("Attempting cfgpack_get with index 99 (not in schema)");
    CHECK(cfgpack_get(&ctx, 99, &v) == CFGPACK_ERR_MISSING);
    LOG("Correctly returned: CFGPACK_ERR_MISSING");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 2. cfgpack_set with index not in schema -> ERR_MISSING
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_set_invalid_index) {
    LOG_SECTION("cfgpack_set with index not in schema");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    char str_pool[1];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 1);

    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    LOG("Context initialized with 1 entry at index 1");

    LOG("Attempting cfgpack_set with index 99 (not in schema)");
    cfgpack_value_t v = {.type = CFGPACK_TYPE_U8, .v.u64 = 42};
    CHECK(cfgpack_set(&ctx, 99, &v) == CFGPACK_ERR_MISSING);
    LOG("Correctly returned: CFGPACK_ERR_MISSING");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 3. cfgpack_get_by_name with unknown name -> ERR_MISSING
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_get_by_name_not_found) {
    LOG_SECTION("cfgpack_get_by_name with unknown name");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    cfgpack_value_t v;
    char str_pool[1];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 1);

    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    LOG("Context initialized with 1 entry named 'e0'");

    LOG("Attempting cfgpack_get_by_name with 'nope'");
    CHECK(cfgpack_get_by_name(&ctx, "nope", &v) == CFGPACK_ERR_MISSING);
    LOG("Correctly returned: CFGPACK_ERR_MISSING");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 4. cfgpack_set_by_name with unknown name -> ERR_MISSING
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_set_by_name_not_found) {
    LOG_SECTION("cfgpack_set_by_name with unknown name");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    char str_pool[1];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 1);

    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    LOG("Context initialized with 1 entry named 'e0'");

    LOG("Attempting cfgpack_set_by_name with 'nope'");
    cfgpack_value_t v = {.type = CFGPACK_TYPE_U8, .v.u64 = 42};
    CHECK(cfgpack_set_by_name(&ctx, "nope", &v) == CFGPACK_ERR_MISSING);
    LOG("Correctly returned: CFGPACK_ERR_MISSING");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 5. cfgpack_set with reserved index 0 -> ERR_RESERVED_INDEX
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_set_reserved_index_zero) {
    LOG_SECTION("cfgpack_set with index 0 (reserved)");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    char str_pool[1];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 1);

    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    LOG("Context initialized");

    LOG("Attempting cfgpack_set with index 0");
    cfgpack_value_t v = {.type = CFGPACK_TYPE_U8, .v.u64 = 1};
    CHECK(cfgpack_set(&ctx, 0, &v) == CFGPACK_ERR_RESERVED_INDEX);
    LOG("Correctly returned: CFGPACK_ERR_RESERVED_INDEX");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 6. cfgpack_get with reserved index 0 -> ERR_RESERVED_INDEX
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_get_reserved_index_zero) {
    LOG_SECTION("cfgpack_get with index 0 (reserved)");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    cfgpack_value_t v;
    char str_pool[1];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 1);

    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    LOG("Context initialized");

    LOG("Attempting cfgpack_get with index 0");
    CHECK(cfgpack_get(&ctx, 0, &v) == CFGPACK_ERR_RESERVED_INDEX);
    LOG("Correctly returned: CFGPACK_ERR_RESERVED_INDEX");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 7. String accessors with reserved index 0
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_str_reserved_index_zero) {
    LOG_SECTION("String accessors with index 0 (reserved)");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[2];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[2];
    char str_pool[256];
    uint16_t str_offsets[2];

    make_schema(&schema, entries, 2);
    entries[0].type = CFGPACK_TYPE_STR;
    entries[1].type = CFGPACK_TYPE_FSTR;

    CHECK(cfgpack_init(&ctx, &schema, values, 2, str_pool, sizeof(str_pool),
                       str_offsets, 2) == CFGPACK_OK);
    LOG("Context initialized with str at index 1, fstr at index 2");

    LOG("Testing cfgpack_set_str with index 0");
    CHECK(cfgpack_set_str(&ctx, 0, "test") == CFGPACK_ERR_RESERVED_INDEX);
    LOG("Correctly returned: CFGPACK_ERR_RESERVED_INDEX");

    LOG("Testing cfgpack_get_str with index 0");
    const char *str_out;
    uint16_t str_len;
    CHECK(cfgpack_get_str(&ctx, 0, &str_out, &str_len) ==
          CFGPACK_ERR_RESERVED_INDEX);
    LOG("Correctly returned: CFGPACK_ERR_RESERVED_INDEX");

    LOG("Testing cfgpack_set_fstr with index 0");
    CHECK(cfgpack_set_fstr(&ctx, 0, "test") == CFGPACK_ERR_RESERVED_INDEX);
    LOG("Correctly returned: CFGPACK_ERR_RESERVED_INDEX");

    LOG("Testing cfgpack_get_fstr with index 0");
    const char *fstr_out;
    uint8_t fstr_len;
    CHECK(cfgpack_get_fstr(&ctx, 0, &fstr_out, &fstr_len) ==
          CFGPACK_ERR_RESERVED_INDEX);
    LOG("Correctly returned: CFGPACK_ERR_RESERVED_INDEX");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 8. String overwrite (shorter then longer)
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_string_overwrite) {
    LOG_SECTION("Overwrite str value with different lengths");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    char str_pool[128];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 1);
    entries[0].type = CFGPACK_TYPE_STR;

    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 1) == CFGPACK_OK);
    LOG("Context initialized with 1 str entry");

    LOG("Setting str to 'hello' (5 chars)");
    CHECK(cfgpack_set_str(&ctx, 1, "hello") == CFGPACK_OK);
    const char *out;
    uint16_t len;
    CHECK(cfgpack_get_str(&ctx, 1, &out, &len) == CFGPACK_OK);
    CHECK(len == 5);
    CHECK(strncmp(out, "hello", 5) == 0);
    LOG("Verified: '%s' len=%u", out, len);

    LOG("Overwriting str with 'hi' (2 chars, shorter)");
    CHECK(cfgpack_set_str(&ctx, 1, "hi") == CFGPACK_OK);
    CHECK(cfgpack_get_str(&ctx, 1, &out, &len) == CFGPACK_OK);
    CHECK(len == 2);
    CHECK(strncmp(out, "hi", 2) == 0);
    LOG("Verified: '%s' len=%u", out, len);

    LOG("Overwriting str with 'longer_string' (13 chars, longer)");
    CHECK(cfgpack_set_str(&ctx, 1, "longer_string") == CFGPACK_OK);
    CHECK(cfgpack_get_str(&ctx, 1, &out, &len) == CFGPACK_OK);
    CHECK(len == 13);
    CHECK(strncmp(out, "longer_string", 13) == 0);
    LOG("Verified: '%s' len=%u", out, len);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 9. fstr overwrite
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_fstr_overwrite) {
    LOG_SECTION("Overwrite fstr value and verify");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    char str_pool[32];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 1);
    entries[0].type = CFGPACK_TYPE_FSTR;

    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 1) == CFGPACK_OK);
    LOG("Context initialized with 1 fstr entry");

    LOG("Setting fstr to 'abc' (3 chars)");
    CHECK(cfgpack_set_fstr(&ctx, 1, "abc") == CFGPACK_OK);
    const char *out;
    uint8_t len;
    CHECK(cfgpack_get_fstr(&ctx, 1, &out, &len) == CFGPACK_OK);
    CHECK(len == 3);
    CHECK(strncmp(out, "abc", 3) == 0);
    LOG("Verified: '%s' len=%u", out, (unsigned)len);

    LOG("Overwriting fstr with 'x' (1 char)");
    CHECK(cfgpack_set_fstr(&ctx, 1, "x") == CFGPACK_OK);
    CHECK(cfgpack_get_fstr(&ctx, 1, &out, &len) == CFGPACK_OK);
    CHECK(len == 1);
    CHECK(out[0] == 'x');
    LOG("Verified: '%s' len=%u", out, (unsigned)len);

    LOG("Overwriting fstr with 'sixteen_chars!!' (15 chars, near max)");
    CHECK(cfgpack_set_fstr(&ctx, 1, "sixteen_chars!!") == CFGPACK_OK);
    CHECK(cfgpack_get_fstr(&ctx, 1, &out, &len) == CFGPACK_OK);
    CHECK(len == 15);
    CHECK(strncmp(out, "sixteen_chars!!", 15) == 0);
    LOG("Verified: '%s' len=%u", out, (unsigned)len);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 10. cfgpack_get_version returns schema version
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_get_version) {
    LOG_SECTION("cfgpack_get_version returns schema version");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    char str_pool[1];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 1);
    schema.version = 42;

    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    LOG("Context initialized with schema version 42");

    CHECK(cfgpack_get_version(&ctx) == 42);
    LOG("cfgpack_get_version returned 42 (correct)");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 11. cfgpack_get_size reflects presence count
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_get_size) {
    LOG_SECTION("cfgpack_get_size reflects presence count");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[3];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[3];
    char str_pool[1];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 3);

    CHECK(cfgpack_init(&ctx, &schema, values, 3, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    LOG("Context initialized with 3 entries");

    CHECK(cfgpack_get_size(&ctx) == 0);
    LOG("Initial size = 0 (correct)");

    CHECK(cfgpack_set_u8(&ctx, 1, 10) == CFGPACK_OK);
    CHECK(cfgpack_get_size(&ctx) == 1);
    LOG("After setting index 1: size = 1 (correct)");

    CHECK(cfgpack_set_u8(&ctx, 2, 20) == CFGPACK_OK);
    CHECK(cfgpack_get_size(&ctx) == 2);
    LOG("After setting index 2: size = 2 (correct)");

    CHECK(cfgpack_set_u8(&ctx, 3, 30) == CFGPACK_OK);
    CHECK(cfgpack_get_size(&ctx) == 3);
    LOG("After setting index 3: size = 3 (correct)");

    /* Pagein a minimal map with only 1 entry -> resets to 1 */
    uint8_t tiny[16];
    size_t tiny_len = 0;
    tiny[tiny_len++] = 0x81;
    tiny[tiny_len++] = 0x01;
    tiny[tiny_len++] = 0x05;
    test_append_crc(tiny, &tiny_len);
    CHECK(cfgpack_pagein_buf(&ctx, tiny, tiny_len) == CFGPACK_OK);
    CHECK(cfgpack_get_size(&ctx) == 1);
    LOG("After pagein with 1 entry: size = 1 (correct, reset)");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 12. cfgpack_set with a raw STR/FSTR value carrying a bogus pool offset
 *
 * Regression: the offset was stored unvalidated, so a later cfgpack_get_str
 * returned str_pool + offset — up to 64 KB past the pool.  The setter must
 * reject offsets whose string (plus NUL) does not fit the pool, and the
 * getter must refuse to hand out an out-of-bounds pointer.
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_set_raw_str_bogus_offset) {
    LOG_SECTION("cfgpack_set with out-of-range str offset");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    char str_pool[CFGPACK_STR_MAX + 1];
    uint16_t str_offsets[1];
    cfgpack_value_t v;
    const char *out = NULL;
    uint16_t out_len = 0;

    make_schema(&schema, entries, 1);
    entries[0].type = CFGPACK_TYPE_STR;

    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 1) == CFGPACK_OK);

    memset(&v, 0, sizeof(v));
    v.type = CFGPACK_TYPE_STR;
    v.v.str.offset = 0xFFFF; /* far past the pool */
    v.v.str.len = 4;
    CHECK(cfgpack_set(&ctx, 1, &v) == CFGPACK_ERR_BOUNDS);
    LOG("Bogus offset rejected by cfgpack_set: ERR_BOUNDS (ok)");

    /* Offset in range but string overhangs the pool end */
    v.v.str.offset = (uint16_t)(sizeof(str_pool) - 2);
    v.v.str.len = 4;
    CHECK(cfgpack_set(&ctx, 1, &v) == CFGPACK_ERR_BOUNDS);
    LOG("Overhanging string rejected: ERR_BOUNDS (ok)");

    /* A legitimate value set through the pool API still works */
    CHECK(cfgpack_set_str(&ctx, 1, "ok") == CFGPACK_OK);
    CHECK(cfgpack_get_str(&ctx, 1, &out, &out_len) == CFGPACK_OK);
    CHECK(out_len == 2 && strcmp(out, "ok") == 0);
    LOG("Valid pool string round-trips (ok)");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Schema parsers: NULL string buffer with a non-zero capacity -> ERR_ARGS
 *
 * Regression: only cfgpack_init() checked this.  The parsers memset a NULL
 * str_pool and stored offsets through a NULL str_offsets.
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_parse_null_string_buffers) {
    LOG_SECTION("parse with NULL str_pool / str_offsets and non-zero size");

    static const char map[] = "t 1\n1 a str \"x\"\n";
    static const char json[] =
        "{\"name\":\"t\",\"version\":1,\"entries\":["
        "{\"index\":1,\"name\":\"a\",\"type\":\"str\",\"value\":\"x\"}]}";
    cfgpack_schema_t schema;
    cfgpack_entry_t entries[2];
    cfgpack_value_t values[2];
    char str_pool[CFGPACK_STR_MAX + 1];
    uint16_t str_offsets[1];
    cfgpack_parse_error_t err;
    uint8_t mp[128];
    size_t mp_len = 0;
    cfgpack_ctx_t ctx;
    cfgpack_parse_opts_t good = {&schema,     entries,  2,
                                 values,      str_pool, sizeof(str_pool),
                                 str_offsets, 1,        &err};
    cfgpack_parse_opts_t bad;

    /* Build a msgpack schema from the valid .map to feed the third parser */
    CHECK(cfgpack_parse_schema(map, strlen(map), &good) == CFGPACK_OK);
    CHECK(cfgpack_init(&ctx, &schema, values, 2, str_pool, sizeof(str_pool),
                       str_offsets, 1) == CFGPACK_OK);
    CHECK(cfgpack_schema_write_msgpack(&ctx, mp, sizeof(mp), &mp_len, &err) ==
          CFGPACK_OK);

    bad = good;
    bad.str_pool = NULL;
    CHECK(cfgpack_parse_schema(map, strlen(map), &bad) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_schema_parse_json(json, strlen(json), &bad) ==
          CFGPACK_ERR_ARGS);
    CHECK(cfgpack_schema_parse_msgpack(mp, mp_len, &bad) == CFGPACK_ERR_ARGS);
    LOG("NULL str_pool with capacity rejected by all three parsers (ok)");

    bad = good;
    bad.str_offsets = NULL;
    CHECK(cfgpack_parse_schema(map, strlen(map), &bad) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_schema_parse_json(json, strlen(json), &bad) ==
          CFGPACK_ERR_ARGS);
    CHECK(cfgpack_schema_parse_msgpack(mp, mp_len, &bad) == CFGPACK_ERR_ARGS);
    LOG("NULL str_offsets with count rejected by all three parsers (ok)");

    /* NULL buffers remain fine when their size is zero and unused */
    {
        static const char nostr[] = "t 1\n1 a u8 5\n";
        cfgpack_parse_opts_t none = {&schema, entries, 2, values, NULL,
                                     0,       NULL,    0, &err};
        CHECK(cfgpack_parse_schema(nostr, strlen(nostr), &none) == CFGPACK_OK);
    }
    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * cfgpack_init with a values array the parser did not fill
 *
 * Regression: defaulted entries were marked present over zeroed slots, so a
 * u16 entry read back as TYPE_MISMATCH and pageout wrote a blob that pagein
 * of the same context rejected.
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_init_rejects_unparsed_values) {
    LOG_SECTION("cfgpack_init with fresh buffers for a schema with defaults");

    static const char map[] = "t 1\n1 a u16 500\n2 s str \"hello\"\n";
    cfgpack_schema_t schema;
    cfgpack_entry_t entries[2];
    cfgpack_value_t values[2], fresh[2];
    char str_pool[CFGPACK_STR_MAX + 1], pool2[CFGPACK_STR_MAX + 1];
    uint16_t str_offsets[1], offs2[1];
    cfgpack_parse_error_t err;
    cfgpack_ctx_t ctx;
    cfgpack_parse_opts_t opts = {&schema,     entries,  2,
                                 values,      str_pool, sizeof(str_pool),
                                 str_offsets, 1,        &err};
    uint16_t u = 0;

    CHECK(cfgpack_parse_schema(map, strlen(map), &opts) == CFGPACK_OK);

    memset(fresh, 0, sizeof(fresh));
    memset(pool2, 0, sizeof(pool2));
    CHECK(cfgpack_init(&ctx, &schema, fresh, 2, pool2, sizeof(pool2), offs2,
                       1) == CFGPACK_ERR_TYPE_MISMATCH);
    LOG("Zeroed values array rejected: ERR_TYPE_MISMATCH (ok)");

    /* Right types, but the string default points outside its slot */
    fresh[0] = values[0];
    fresh[1] = values[1];
    fresh[1].v.str.offset = 3;
    CHECK(cfgpack_init(&ctx, &schema, fresh, 2, pool2, sizeof(pool2), offs2,
                       1) == CFGPACK_ERR_BOUNDS);
    LOG("String default with a foreign offset rejected: ERR_BOUNDS (ok)");

    /* The parser's own buffers are accepted */
    CHECK(cfgpack_init(&ctx, &schema, values, 2, str_pool, sizeof(str_pool),
                       str_offsets, 1) == CFGPACK_OK);
    CHECK(cfgpack_get_u16(&ctx, 1, &u) == CFGPACK_OK && u == 500);
    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * cfgpack_set with a raw string value read from another entry
 *
 * Regression: the pool reference was stored as-is, so the destination entry
 * aliased the source entry's slot and changed whenever the source did.
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_set_raw_str_no_alias) {
    LOG_SECTION("cfgpack_set copies a raw string into the entry's own slot");

    static const char map[] = "t 1\n1 a str \"aaaa\"\n2 b str \"bb\"\n"
                              "3 f fstr \"ffff\"\n4 g fstr \"g\"\n";
    cfgpack_schema_t schema;
    cfgpack_entry_t entries[4];
    cfgpack_value_t values[4];
    char str_pool[2 * (CFGPACK_STR_MAX + 1) + 2 * (CFGPACK_FSTR_MAX + 1)];
    uint16_t str_offsets[4];
    cfgpack_parse_error_t err;
    cfgpack_ctx_t ctx;
    cfgpack_parse_opts_t opts = {&schema,     entries,  4,
                                 values,      str_pool, sizeof(str_pool),
                                 str_offsets, 4,        &err};
    cfgpack_value_t v;
    const char *out = NULL;
    uint16_t len = 0;
    uint8_t flen = 0;

    CHECK(cfgpack_parse_schema(map, strlen(map), &opts) == CFGPACK_OK);
    CHECK(cfgpack_init(&ctx, &schema, values, 4, str_pool, sizeof(str_pool),
                       str_offsets, 4) == CFGPACK_OK);

    CHECK(cfgpack_get(&ctx, 1, &v) == CFGPACK_OK);
    CHECK(cfgpack_set(&ctx, 2, &v) == CFGPACK_OK);
    CHECK(cfgpack_set_str(&ctx, 1, "changed") == CFGPACK_OK);
    CHECK(cfgpack_get_str(&ctx, 2, &out, &len) == CFGPACK_OK);
    CHECK(len == 4 && strcmp(out, "aaaa") == 0);
    LOG("str copy keeps its own bytes after the source changes (ok)");

    CHECK(cfgpack_get(&ctx, 3, &v) == CFGPACK_OK);
    CHECK(cfgpack_set_by_name(&ctx, "g", &v) == CFGPACK_OK);
    CHECK(cfgpack_set_fstr(&ctx, 3, "zz") == CFGPACK_OK);
    CHECK(cfgpack_get_fstr(&ctx, 4, &out, &flen) == CFGPACK_OK);
    CHECK(flen == 4 && strcmp(out, "ffff") == 0);
    LOG("fstr copy keeps its own bytes after the source changes (ok)");

    /* Setting an entry to its own value is a harmless self-copy */
    CHECK(cfgpack_get(&ctx, 2, &v) == CFGPACK_OK);
    CHECK(cfgpack_set(&ctx, 2, &v) == CFGPACK_OK);
    CHECK(cfgpack_get_str(&ctx, 2, &out, &len) == CFGPACK_OK);
    CHECK(len == 4 && strcmp(out, "aaaa") == 0);
    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Typed getters with a NULL output pointer -> ERR_ARGS
 *
 * Regression: the inline getters stored through the pointer unchecked.
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_typed_getters_null_out) {
    LOG_SECTION("typed getters reject a NULL output pointer");

    static const char map[] = "t 1\n1 a u8 1\n2 b u16 1\n3 c u32 1\n4 d u64 1\n"
                              "5 e i8 1\n6 f i16 1\n7 g i32 1\n8 h i64 1\n"
                              "9 i f32 1.0\n10 j f64 1.0\n";
    cfgpack_schema_t schema;
    cfgpack_entry_t entries[10];
    cfgpack_value_t values[10];
    cfgpack_parse_error_t err;
    cfgpack_ctx_t ctx;
    cfgpack_parse_opts_t opts = {&schema, entries, 10, values, NULL,
                                 0,       NULL,    0,  &err};

    CHECK(cfgpack_parse_schema(map, strlen(map), &opts) == CFGPACK_OK);
    CHECK(cfgpack_init(&ctx, &schema, values, 10, NULL, 0, NULL, 0) ==
          CFGPACK_OK);

    CHECK(cfgpack_get_u8(&ctx, 1, NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_u16(&ctx, 2, NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_u32(&ctx, 3, NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_u64(&ctx, 4, NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_i8(&ctx, 5, NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_i16(&ctx, 6, NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_i32(&ctx, 7, NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_i64(&ctx, 8, NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_f32(&ctx, 9, NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_f64(&ctx, 10, NULL) == CFGPACK_ERR_ARGS);
    LOG("By-index getters return ERR_ARGS (ok)");

    CHECK(cfgpack_get_u8_by_name(&ctx, "a", NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_u16_by_name(&ctx, "b", NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_u32_by_name(&ctx, "c", NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_u64_by_name(&ctx, "d", NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_i8_by_name(&ctx, "e", NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_i16_by_name(&ctx, "f", NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_i32_by_name(&ctx, "g", NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_i64_by_name(&ctx, "h", NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_f32_by_name(&ctx, "i", NULL) == CFGPACK_ERR_ARGS);
    CHECK(cfgpack_get_f64_by_name(&ctx, "j", NULL) == CFGPACK_ERR_ARGS);
    LOG("By-name getters return ERR_ARGS (ok)");
    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * .map input: non-decimal float defaults and NUL bytes
 *
 * Regression: "nan" / "inf" defaults were accepted and then written to JSON
 * as null (dropping the default), and a NUL inside a line silently hid the
 * rest of that line from the tokenizer.
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_map_float_literals_and_nul) {
    LOG_SECTION(".map rejects nan/inf/hex floats and embedded NUL");

    static const char *const bad_floats[] = {"t 1\n1 a f32 nan\n",
                                             "t 1\n1 a f64 inf\n",
                                             "t 1\n1 a f64 -inf\n",
                                             "t 1\n1 a f32 0x1p3\n",
                                             "t 1\n1 a f64 infinity\n"};
    static const char good[] =
        "t 1\n1 a f32 -2.5e-1\n2 b f64 +2.5E+2\n3 c f32 7\n";
    static const char nul_mid[] = "t 1\n1 a u8 5\0 hidden junk\n2 b u8 6\n";
    static const char nul_pad[] = "t 1\n1 a u8 5\n\0\0";
    cfgpack_schema_t schema;
    cfgpack_entry_t entries[4];
    cfgpack_value_t values[4];
    cfgpack_parse_error_t err;
    cfgpack_schema_measure_t m;
    cfgpack_parse_opts_t opts = {&schema, entries, 4, values, NULL,
                                 0,       NULL,    0, &err};

    for (size_t i = 0; i < sizeof(bad_floats) / sizeof(bad_floats[0]); ++i) {
        CHECK(cfgpack_parse_schema(bad_floats[i], strlen(bad_floats[i]),
                                   &opts) == CFGPACK_ERR_PARSE);
        CHECK(err.code == CFGPACK_PARSE_INVALID_DEFAULT && err.line == 2);
    }
    LOG("Non-decimal float defaults rejected (ok)");

    CHECK(cfgpack_parse_schema(good, strlen(good), &opts) == CFGPACK_OK);
    /* Exactly representable values only: on x87 (32-bit x86) a constant
     * like -1.5e-3f is evaluated in extended precision and does not compare
     * equal to the float that was stored. */
    CHECK(values[0].v.f32 == -0.25f && values[1].v.f64 == 250.0 &&
          values[2].v.f32 == 7.0f);
    LOG("Decimal float defaults still parse (ok)");

    CHECK(cfgpack_parse_schema(nul_mid, sizeof(nul_mid) - 1, &opts) ==
          CFGPACK_ERR_PARSE);
    CHECK(err.code == CFGPACK_PARSE_UNEXPECTED_TOKEN && err.line == 2);
    CHECK(cfgpack_schema_measure(nul_mid, sizeof(nul_mid) - 1, &m, &err) ==
          CFGPACK_ERR_PARSE);
    LOG("NUL inside a line rejected by parse and measure (ok)");

    CHECK(cfgpack_parse_schema(nul_pad, sizeof(nul_pad), &opts) == CFGPACK_OK);
    CHECK(schema.entry_count == 1);
    LOG("Trailing NUL padding tolerated (ok)");
    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * cfgpack_set with an integer outside the entry's width -> ERR_BOUNDS
 *
 * Regression: a raw U8 value of 300 used to be accepted.  pageout then
 * emitted it as a u16 wire format, and the next pagein rejected the whole
 * blob with TYPE_MISMATCH because u16 -> u8 is a narrowing.
 * ═══════════════════════════════════════════════════════════════════════════ */

TEST_CASE(test_set_int_out_of_range) {
    LOG_SECTION("cfgpack_set rejects integers wider than the schema type");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[3];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[3];
    cfgpack_value_t v;
    uint8_t buf[64];
    size_t len = 0;

    make_schema(&schema, entries, 3);
    entries[0].type = CFGPACK_TYPE_U8;
    entries[1].type = CFGPACK_TYPE_I8;
    entries[2].type = CFGPACK_TYPE_U32;

    CHECK(cfgpack_init(&ctx, &schema, values, 3, NULL, 0, NULL, 0) ==
          CFGPACK_OK);

    memset(&v, 0, sizeof(v));
    v.type = CFGPACK_TYPE_U8;
    v.v.u64 = 300;
    CHECK(cfgpack_set(&ctx, 1, &v) == CFGPACK_ERR_BOUNDS);
    CHECK(cfgpack_get(&ctx, 1, &v) == CFGPACK_ERR_MISSING);
    LOG("U8 = 300 rejected: ERR_BOUNDS, entry still absent (ok)");

    v.type = CFGPACK_TYPE_U8;
    v.v.u64 = 255;
    CHECK(cfgpack_set(&ctx, 1, &v) == CFGPACK_OK);
    LOG("U8 = 255 accepted (ok)");

    v.type = CFGPACK_TYPE_I8;
    v.v.i64 = -200;
    CHECK(cfgpack_set_by_name(&ctx, "e1", &v) == CFGPACK_ERR_BOUNDS);
    v.v.i64 = 128;
    CHECK(cfgpack_set_by_name(&ctx, "e1", &v) == CFGPACK_ERR_BOUNDS);
    v.v.i64 = -128;
    CHECK(cfgpack_set_by_name(&ctx, "e1", &v) == CFGPACK_OK);
    LOG("I8 = -200 / 128 rejected, -128 accepted via set_by_name (ok)");

    v.type = CFGPACK_TYPE_U32;
    v.v.u64 = 0x100000000ULL;
    CHECK(cfgpack_set(&ctx, 3, &v) == CFGPACK_ERR_BOUNDS);
    v.v.u64 = 0xFFFFFFFFULL;
    CHECK(cfgpack_set(&ctx, 3, &v) == CFGPACK_OK);
    LOG("U32 = 2^32 rejected, 2^32-1 accepted (ok)");

    /* Everything that was accepted must survive a pageout/pagein round trip */
    CHECK(cfgpack_pageout(&ctx, buf, sizeof(buf), &len) == CFGPACK_OK);
    CHECK(cfgpack_pagein_buf(&ctx, buf, len) == CFGPACK_OK);
    CHECK(cfgpack_get(&ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 255);
    CHECK(cfgpack_get(&ctx, 2, &v) == CFGPACK_OK && v.v.i64 == -128);
    CHECK(cfgpack_get(&ctx, 3, &v) == CFGPACK_OK && v.v.u64 == 0xFFFFFFFFULL);
    LOG("Round trip preserved all in-range values (ok)");

    return (TEST_OK);
}

int main(void) {
    test_result_t overall = TEST_OK;

    overall |= (test_case_result("get_invalid_index",
                                 test_get_invalid_index()) != TEST_OK);
    overall |= (test_case_result("set_invalid_index",
                                 test_set_invalid_index()) != TEST_OK);
    overall |= (test_case_result("get_by_name_not_found",
                                 test_get_by_name_not_found()) != TEST_OK);
    overall |= (test_case_result("set_by_name_not_found",
                                 test_set_by_name_not_found()) != TEST_OK);
    overall |= (test_case_result("set_reserved_index_zero",
                                 test_set_reserved_index_zero()) != TEST_OK);
    overall |= (test_case_result("get_reserved_index_zero",
                                 test_get_reserved_index_zero()) != TEST_OK);
    overall |= (test_case_result("str_reserved_index_zero",
                                 test_str_reserved_index_zero()) != TEST_OK);
    overall |= (test_case_result("string_overwrite", test_string_overwrite()) !=
                TEST_OK);
    overall |= (test_case_result("fstr_overwrite", test_fstr_overwrite()) !=
                TEST_OK);
    overall |= (test_case_result("get_version", test_get_version()) != TEST_OK);
    overall |= (test_case_result("get_size", test_get_size()) != TEST_OK);
    overall |= (test_case_result("set_int_out_of_range",
                                 test_set_int_out_of_range()) != TEST_OK);
    overall |= (test_case_result("set_raw_str_bogus_offset",
                                 test_set_raw_str_bogus_offset()) != TEST_OK);
    overall |= (test_case_result("parse_null_string_buffers",
                                 test_parse_null_string_buffers()) != TEST_OK);
    overall |= (test_case_result("init_rejects_unparsed_values",
                                 test_init_rejects_unparsed_values()) !=
                TEST_OK);
    overall |= (test_case_result("set_raw_str_no_alias",
                                 test_set_raw_str_no_alias()) != TEST_OK);
    overall |= (test_case_result("typed_getters_null_out",
                                 test_typed_getters_null_out()) != TEST_OK);
    overall |= (test_case_result("map_float_literals_and_nul",
                                 test_map_float_literals_and_nul()) != TEST_OK);

    if (overall == TEST_OK) {
        printf(COLOR_GREEN "ALL PASS" COLOR_RESET "\n");
    } else {
        printf(COLOR_RED "SOME FAIL" COLOR_RESET "\n");
    }
    return (overall);
}
