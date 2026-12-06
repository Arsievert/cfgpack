/* File I/O error paths and advanced remap/coercion tests for cfgpack. */

#include "cfgpack/cfgpack.h"
#include "cfgpack/io_file.h"
#include "cfgpack/msgpack.h"

#include "test.h"

#include <math.h>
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
 * 1. cfgpack_pagein_file with nonexistent path -> ERR_IO
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_pagein_file_nonexistent) {
    LOG_SECTION("pagein_file with nonexistent path");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    uint8_t scratch[64];
    char str_pool[1];
    uint16_t str_offsets[1];

    make_schema(&schema, entries, 1);
    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    LOG("Context initialized");

    LOG("Testing pagein_file with nonexistent path");
    CHECK(cfgpack_pagein_file(&ctx, "build/tmp/does_not_exist.bin", scratch,
                              sizeof(scratch)) == CFGPACK_ERR_IO);
    LOG("Correctly returned: CFGPACK_ERR_IO");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 2. cfgpack_parse_schema_file with nonexistent path -> ERR_IO
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_parse_schema_file_nonexistent) {
    LOG_SECTION("parse_schema_file with nonexistent path");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[8];
    cfgpack_value_t values[8];
    char str_pool[128];
    uint16_t str_offsets[4];
    char scratch[256];
    cfgpack_parse_error_t err;

    LOG("Calling cfgpack_parse_schema_file with bad path");
    cfgpack_parse_opts_t opts = {&schema,     entries,  8,
                                 values,      str_pool, sizeof(str_pool),
                                 str_offsets, 4,        &err};
    CHECK(cfgpack_parse_schema_file("build/tmp/nope.map", &opts, scratch,
                                    sizeof(scratch)) == CFGPACK_ERR_IO);
    LOG("Correctly returned: CFGPACK_ERR_IO");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 3. cfgpack_schema_parse_json_file with nonexistent path -> ERR_IO
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_json_parse_file_nonexistent) {
    LOG_SECTION("schema_parse_json_file with nonexistent path");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[8];
    cfgpack_value_t values[8];
    char str_pool[128];
    uint16_t str_offsets[4];
    char scratch[256];
    cfgpack_parse_error_t err;

    LOG("Calling cfgpack_schema_parse_json_file with bad path");
    cfgpack_parse_opts_t opts = {&schema,     entries,  8,
                                 values,      str_pool, sizeof(str_pool),
                                 str_offsets, 4,        &err};
    CHECK(cfgpack_schema_parse_json_file("build/tmp/nope.json", &opts, scratch,
                                         sizeof(scratch)) == CFGPACK_ERR_IO);
    LOG("Correctly returned: CFGPACK_ERR_IO");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 4. cfgpack_schema_write_json_file with invalid path -> ERR_IO
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_json_write_file_bad_path) {
    LOG_SECTION("schema_write_json_file with invalid path");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    char str_pool[1];
    uint16_t str_offsets[1];
    char scratch[512];
    cfgpack_parse_error_t err;

    make_schema(&schema, entries, 1);
    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    LOG("Context initialized");

    LOG("Attempting write_json_file to nonexistent directory");
    CHECK(cfgpack_schema_write_json_file(&ctx, "build/tmp/no_such_dir/out.json",
                                         scratch, sizeof(scratch),
                                         &err) == CFGPACK_ERR_IO);
    LOG("Correctly returned: CFGPACK_ERR_IO");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 5. Remap with string types (str and fstr)
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_remap_string_types) {
    LOG_SECTION("Remap with str and fstr entries (old -> new index)");

    /* Old schema: str at 10, fstr at 11
     * New schema: str at 20, fstr at 21
     * Remap: 10->20, 11->21
     */
    cfgpack_schema_t old_schema, new_schema;
    cfgpack_entry_t old_entries[2], new_entries[2];
    cfgpack_ctx_t old_ctx, new_ctx;
    cfgpack_value_t old_values[2], new_values[2];
    uint8_t buf[128];
    size_t len = 0;
    char old_str_pool[256], new_str_pool[256];
    uint16_t old_str_offsets[2], new_str_offsets[2];

    LOG("Setting up old schema: str@10, fstr@11");
    snprintf(old_schema.map_name, sizeof(old_schema.map_name), "old");
    old_schema.version = 1;
    old_schema.entry_count = 2;
    old_schema.entries = old_entries;
    old_entries[0].index = 10;
    snprintf(old_entries[0].name, sizeof(old_entries[0].name), "s");
    old_entries[0].type = CFGPACK_TYPE_STR;
    old_entries[0].has_default = 0;
    old_entries[1].index = 11;
    snprintf(old_entries[1].name, sizeof(old_entries[1].name), "fs");
    old_entries[1].type = CFGPACK_TYPE_FSTR;
    old_entries[1].has_default = 0;

    LOG("Setting up new schema: str@20, fstr@21");
    snprintf(new_schema.map_name, sizeof(new_schema.map_name), "new");
    new_schema.version = 2;
    new_schema.entry_count = 2;
    new_schema.entries = new_entries;
    new_entries[0].index = 20;
    snprintf(new_entries[0].name, sizeof(new_entries[0].name), "s");
    new_entries[0].type = CFGPACK_TYPE_STR;
    new_entries[0].has_default = 0;
    new_entries[1].index = 21;
    snprintf(new_entries[1].name, sizeof(new_entries[1].name), "fs");
    new_entries[1].type = CFGPACK_TYPE_FSTR;
    new_entries[1].has_default = 0;

    CHECK(cfgpack_init(&old_ctx, &old_schema, old_values, 2, old_str_pool,
                       sizeof(old_str_pool), old_str_offsets, 2) == CFGPACK_OK);
    CHECK(cfgpack_init(&new_ctx, &new_schema, new_values, 2, new_str_pool,
                       sizeof(new_str_pool), new_str_offsets, 2) == CFGPACK_OK);
    LOG("Both contexts initialized");

    CHECK(cfgpack_set_str(&old_ctx, 10, "hello") == CFGPACK_OK);
    CHECK(cfgpack_set_fstr(&old_ctx, 11, "world") == CFGPACK_OK);
    LOG("Set old values: str='hello', fstr='world'");

    CHECK(cfgpack_pageout(&old_ctx, buf, sizeof(buf), &len) == CFGPACK_OK);
    LOG("Pageout succeeded, len=%zu", len);

    cfgpack_remap_entry_t remap[] = {{10, 20}, {11, 21}};
    CHECK(cfgpack_pagein_remap(&new_ctx, buf, len, remap, 2) == CFGPACK_OK);
    LOG("Pagein with remap succeeded");

    const char *str_out;
    uint16_t str_len;
    CHECK(cfgpack_get_str(&new_ctx, 20, &str_out, &str_len) == CFGPACK_OK);
    CHECK(str_len == 5);
    CHECK(strncmp(str_out, "hello", 5) == 0);
    LOG("str@20 = '%s' (correct)", str_out);

    const char *fstr_out;
    uint8_t fstr_len;
    CHECK(cfgpack_get_fstr(&new_ctx, 21, &fstr_out, &fstr_len) == CFGPACK_OK);
    CHECK(fstr_len == 5);
    CHECK(strncmp(fstr_out, "world", 5) == 0);
    LOG("fstr@21 = '%s' (correct)", fstr_out);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 6. Remap with 3+ entries simultaneously
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_remap_multiple_entries) {
    LOG_SECTION("Remap table with 3+ remapped entries simultaneously");

    /* Old schema: u8@10, u16@11, u32@12
     * New schema: u8@20, u16@21, u32@22
     * Remap: 10->20, 11->21, 12->22
     */
    cfgpack_schema_t old_schema, new_schema;
    cfgpack_entry_t old_entries[3], new_entries[3];
    cfgpack_ctx_t old_ctx, new_ctx;
    cfgpack_value_t old_values[3], new_values[3];
    uint8_t buf[128];
    size_t len = 0;
    char old_str_pool[1], new_str_pool[1];
    uint16_t old_str_offsets[1], new_str_offsets[1];
    cfgpack_value_t v;

    LOG("Setting up old schema: u8@10, u16@11, u32@12");
    snprintf(old_schema.map_name, sizeof(old_schema.map_name), "old");
    old_schema.version = 1;
    old_schema.entry_count = 3;
    old_schema.entries = old_entries;
    old_entries[0] = (cfgpack_entry_t){.index = 10,
                                       .type = CFGPACK_TYPE_U8,
                                       .has_default = 0};
    snprintf(old_entries[0].name, sizeof(old_entries[0].name), "a");
    old_entries[1] = (cfgpack_entry_t){.index = 11,
                                       .type = CFGPACK_TYPE_U16,
                                       .has_default = 0};
    snprintf(old_entries[1].name, sizeof(old_entries[1].name), "b");
    old_entries[2] = (cfgpack_entry_t){.index = 12,
                                       .type = CFGPACK_TYPE_U32,
                                       .has_default = 0};
    snprintf(old_entries[2].name, sizeof(old_entries[2].name), "c");

    LOG("Setting up new schema: u8@20, u16@21, u32@22");
    snprintf(new_schema.map_name, sizeof(new_schema.map_name), "new");
    new_schema.version = 2;
    new_schema.entry_count = 3;
    new_schema.entries = new_entries;
    new_entries[0] = (cfgpack_entry_t){.index = 20,
                                       .type = CFGPACK_TYPE_U8,
                                       .has_default = 0};
    snprintf(new_entries[0].name, sizeof(new_entries[0].name), "a");
    new_entries[1] = (cfgpack_entry_t){.index = 21,
                                       .type = CFGPACK_TYPE_U16,
                                       .has_default = 0};
    snprintf(new_entries[1].name, sizeof(new_entries[1].name), "b");
    new_entries[2] = (cfgpack_entry_t){.index = 22,
                                       .type = CFGPACK_TYPE_U32,
                                       .has_default = 0};
    snprintf(new_entries[2].name, sizeof(new_entries[2].name), "c");

    CHECK(cfgpack_init(&old_ctx, &old_schema, old_values, 3, old_str_pool,
                       sizeof(old_str_pool), old_str_offsets, 0) == CFGPACK_OK);
    CHECK(cfgpack_init(&new_ctx, &new_schema, new_values, 3, new_str_pool,
                       sizeof(new_str_pool), new_str_offsets, 0) == CFGPACK_OK);

    CHECK(cfgpack_set_u8(&old_ctx, 10, 42) == CFGPACK_OK);
    CHECK(cfgpack_set_u16(&old_ctx, 11, 1000) == CFGPACK_OK);
    CHECK(cfgpack_set_u32(&old_ctx, 12, 100000) == CFGPACK_OK);
    LOG("Set old values: u8=42, u16=1000, u32=100000");

    CHECK(cfgpack_pageout(&old_ctx, buf, sizeof(buf), &len) == CFGPACK_OK);
    LOG("Pageout succeeded, len=%zu", len);

    cfgpack_remap_entry_t remap[] = {{10, 20}, {11, 21}, {12, 22}};
    CHECK(cfgpack_pagein_remap(&new_ctx, buf, len, remap, 3) == CFGPACK_OK);
    LOG("Pagein with remap succeeded");

    CHECK(cfgpack_get(&new_ctx, 20, &v) == CFGPACK_OK && v.v.u64 == 42);
    LOG("u8@20 = %" PRIu64 " (correct)", v.v.u64);
    CHECK(cfgpack_get(&new_ctx, 21, &v) == CFGPACK_OK && v.v.u64 == 1000);
    LOG("u16@21 = %" PRIu64 " (correct)", v.v.u64);
    CHECK(cfgpack_get(&new_ctx, 22, &v) == CFGPACK_OK && v.v.u64 == 100000);
    LOG("u32@22 = %" PRIu64 " (correct)", v.v.u64);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 7. Key in payload not in remap table is used as-is
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_remap_unmapped_key) {
    LOG_SECTION("Unmapped key passes through remap unchanged");

    /* Old schema: u8@1, u8@2
     * New schema: u8@1, u8@2
     * Remap: only 1->1 (explicit), key 2 is not in remap -> used as-is
     */
    cfgpack_schema_t old_schema, new_schema;
    cfgpack_entry_t old_entries[2], new_entries[2];
    cfgpack_ctx_t old_ctx, new_ctx;
    cfgpack_value_t old_values[2], new_values[2];
    uint8_t buf[64];
    size_t len = 0;
    char old_str_pool[1], new_str_pool[1];
    uint16_t old_str_offsets[1], new_str_offsets[1];
    cfgpack_value_t v;

    make_schema(&old_schema, old_entries, 2);
    snprintf(old_schema.map_name, sizeof(old_schema.map_name), "old");

    make_schema(&new_schema, new_entries, 2);
    snprintf(new_schema.map_name, sizeof(new_schema.map_name), "new");
    new_schema.version = 2;

    CHECK(cfgpack_init(&old_ctx, &old_schema, old_values, 2, old_str_pool,
                       sizeof(old_str_pool), old_str_offsets, 0) == CFGPACK_OK);
    CHECK(cfgpack_init(&new_ctx, &new_schema, new_values, 2, new_str_pool,
                       sizeof(new_str_pool), new_str_offsets, 0) == CFGPACK_OK);

    CHECK(cfgpack_set_u8(&old_ctx, 1, 10) == CFGPACK_OK);
    CHECK(cfgpack_set_u8(&old_ctx, 2, 20) == CFGPACK_OK);
    LOG("Set old values: 1=10, 2=20");

    CHECK(cfgpack_pageout(&old_ctx, buf, sizeof(buf), &len) == CFGPACK_OK);

    /* Only remap key 1->1 (identity); key 2 is NOT in remap table */
    cfgpack_remap_entry_t remap[] = {{1, 1}};
    CHECK(cfgpack_pagein_remap(&new_ctx, buf, len, remap, 1) == CFGPACK_OK);
    LOG("Pagein with partial remap succeeded");

    CHECK(cfgpack_get(&new_ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 10);
    LOG("Key 1 = %" PRIu64 " (remapped, correct)", v.v.u64);
    CHECK(cfgpack_get(&new_ctx, 2, &v) == CFGPACK_OK && v.v.u64 == 20);
    LOG("Key 2 = %" PRIu64 " (unmapped pass-through, correct)", v.v.u64);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 8. Signed widening coercion: i8->i16, i16->i32, i32->i64
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_coerce_signed_widening) {
    LOG_SECTION("Signed widening coercion: i8->i16, i16->i32, i32->i64");

    /* Test i8 -> i16 */
    {
        cfgpack_schema_t old_s, new_s;
        cfgpack_entry_t old_e[1], new_e[1];
        cfgpack_ctx_t old_c, new_c;
        cfgpack_value_t old_v[1], new_v[1];
        uint8_t buf[64];
        size_t len = 0;
        char osp[1], nsp[1];
        uint16_t oso[1], nso[1];
        cfgpack_value_t v;

        make_schema(&old_s, old_e, 1);
        old_e[0].type = CFGPACK_TYPE_I8;
        make_schema(&new_s, new_e, 1);
        new_e[0].type = CFGPACK_TYPE_I16;

        CHECK(cfgpack_init(&old_c, &old_s, old_v, 1, osp, 1, oso, 0) ==
              CFGPACK_OK);
        CHECK(cfgpack_init(&new_c, &new_s, new_v, 1, nsp, 1, nso, 0) ==
              CFGPACK_OK);

        CHECK(cfgpack_set_i8(&old_c, 1, -42) == CFGPACK_OK);
        CHECK(cfgpack_pageout(&old_c, buf, sizeof(buf), &len) == CFGPACK_OK);
        CHECK(cfgpack_pagein_remap(&new_c, buf, len, NULL, 0) == CFGPACK_OK);
        CHECK(cfgpack_get(&new_c, 1, &v) == CFGPACK_OK);
        CHECK(v.v.i64 == -42);
        LOG("i8(-42) -> i16: %" PRId64 " (correct)", v.v.i64);
    }

    /* Test i16 -> i32 */
    {
        cfgpack_schema_t old_s, new_s;
        cfgpack_entry_t old_e[1], new_e[1];
        cfgpack_ctx_t old_c, new_c;
        cfgpack_value_t old_v[1], new_v[1];
        uint8_t buf[64];
        size_t len = 0;
        char osp[1], nsp[1];
        uint16_t oso[1], nso[1];
        cfgpack_value_t v;

        make_schema(&old_s, old_e, 1);
        old_e[0].type = CFGPACK_TYPE_I16;
        make_schema(&new_s, new_e, 1);
        new_e[0].type = CFGPACK_TYPE_I32;

        CHECK(cfgpack_init(&old_c, &old_s, old_v, 1, osp, 1, oso, 0) ==
              CFGPACK_OK);
        CHECK(cfgpack_init(&new_c, &new_s, new_v, 1, nsp, 1, nso, 0) ==
              CFGPACK_OK);

        CHECK(cfgpack_set_i16(&old_c, 1, -1000) == CFGPACK_OK);
        CHECK(cfgpack_pageout(&old_c, buf, sizeof(buf), &len) == CFGPACK_OK);
        CHECK(cfgpack_pagein_remap(&new_c, buf, len, NULL, 0) == CFGPACK_OK);
        CHECK(cfgpack_get(&new_c, 1, &v) == CFGPACK_OK);
        CHECK(v.v.i64 == -1000);
        LOG("i16(-1000) -> i32: %" PRId64 " (correct)", v.v.i64);
    }

    /* Test i32 -> i64 */
    {
        cfgpack_schema_t old_s, new_s;
        cfgpack_entry_t old_e[1], new_e[1];
        cfgpack_ctx_t old_c, new_c;
        cfgpack_value_t old_v[1], new_v[1];
        uint8_t buf[64];
        size_t len = 0;
        char osp[1], nsp[1];
        uint16_t oso[1], nso[1];
        cfgpack_value_t v;

        make_schema(&old_s, old_e, 1);
        old_e[0].type = CFGPACK_TYPE_I32;
        make_schema(&new_s, new_e, 1);
        new_e[0].type = CFGPACK_TYPE_I64;

        CHECK(cfgpack_init(&old_c, &old_s, old_v, 1, osp, 1, oso, 0) ==
              CFGPACK_OK);
        CHECK(cfgpack_init(&new_c, &new_s, new_v, 1, nsp, 1, nso, 0) ==
              CFGPACK_OK);

        CHECK(cfgpack_set_i32(&old_c, 1, -100000) == CFGPACK_OK);
        CHECK(cfgpack_pageout(&old_c, buf, sizeof(buf), &len) == CFGPACK_OK);
        CHECK(cfgpack_pagein_remap(&new_c, buf, len, NULL, 0) == CFGPACK_OK);
        CHECK(cfgpack_get(&new_c, 1, &v) == CFGPACK_OK);
        CHECK(v.v.i64 == -100000);
        LOG("i32(-100000) -> i64: %" PRId64 " (correct)", v.v.i64);
    }

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 9. Cross-sign widening: u8->i16, u16->i32
 * ═══════════════════════════════════════════════════════════════════════════ */
/*
 * Regression: the coerce table allows u8 -> i8, u16 -> i16 and u32 -> i32,
 * but the only range check was against INT64_MAX.  A u8 wire value of 200
 * loaded into an i8 entry was stored as 200 and read back as -56.
 */
/*
 * Regression: pagein used to clear the presence bitmap and then decode
 * straight into the context, so a blob that failed on its second value left
 * the first value loaded, every other entry (including schema defaults)
 * reported MISSING, and the string pool partially overwritten.
 */
/*
 * Regression: read_file_binary rejected a file that exactly filled the
 * scratch buffer as "too big", because feof() is only set once a read
 * attempt runs past the end of the file.
 */
TEST_CASE(test_pagein_file_exact_fit) {
    LOG_SECTION("A blob file exactly the size of scratch loads");

    const char *path = "build/tmp/exact_fit.bin";
    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    uint8_t scratch[64];
    cfgpack_value_t v;
    size_t need = 0;

    make_schema(&schema, entries, 1);
    CHECK(cfgpack_init(&ctx, &schema, values, 1, NULL, 0, NULL, 0) ==
          CFGPACK_OK);
    CHECK(cfgpack_set_u8(&ctx, 1, 42) == CFGPACK_OK);
    CHECK(cfgpack_pageout_measure(&ctx, &need) == CFGPACK_OK);
    CHECK(need <= sizeof(scratch));
    CHECK(cfgpack_pageout_file(&ctx, path, scratch, sizeof(scratch)) ==
          CFGPACK_OK);
    LOG("Wrote %zu-byte blob to %s", need, path);

    CHECK(cfgpack_set_u8(&ctx, 1, 0) == CFGPACK_OK);
    CHECK(cfgpack_pagein_file(&ctx, path, scratch, need) == CFGPACK_OK);
    CHECK(cfgpack_get(&ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 42);
    LOG("pagein_file with scratch_cap == file size: OK, value restored");

    CHECK(cfgpack_pagein_file(&ctx, path, scratch, need - 1) == CFGPACK_ERR_IO);
    LOG("pagein_file with scratch_cap == file size - 1: ERR_IO (ok)");

    remove(path);
    return (TEST_OK);
}

TEST_CASE(test_pagein_failure_leaves_context_untouched) {
    LOG_SECTION("A pagein that fails part-way must not modify the context");

    cfgpack_schema_t schema;
    cfgpack_entry_t entries[3];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[3];
    char str_pool[128];
    uint16_t str_offsets[1];
    char long_str[CFGPACK_STR_MAX + 6];
    uint8_t blob[160];
    cfgpack_buf_t b;
    size_t blob_len;
    cfgpack_value_t v;
    const char *sp;
    uint16_t sl;

    make_schema(&schema, entries, 3);
    entries[0].type = CFGPACK_TYPE_U8;
    entries[0].has_default = 1;
    entries[0].str_slot = CFGPACK_STR_SLOT_NONE;
    entries[1].type = CFGPACK_TYPE_STR;
    entries[1].str_slot = 0;
    entries[2].type = CFGPACK_TYPE_U16;
    entries[2].str_slot = CFGPACK_STR_SLOT_NONE;

    memset(values, 0, sizeof(values));
    values[0].type = CFGPACK_TYPE_U8;
    values[0].v.u64 = 7; /* schema default for entry 1 */
    CHECK(cfgpack_init(&ctx, &schema, values, 3, str_pool, sizeof(str_pool),
                       str_offsets, 1) == CFGPACK_OK);
    CHECK(cfgpack_set_str(&ctx, 2, "hello") == CFGPACK_OK);
    CHECK(cfgpack_set_u16(&ctx, 3, 1234) == CFGPACK_OK);
    CHECK(cfgpack_get_size(&ctx) == 3);
    LOG("Context: e0=7 (default), e1=\"hello\", e2=1234");

    /* Blob 1: key 1 valid, key 2 is a str that exceeds CFGPACK_STR_MAX */
    memset(long_str, 'x', sizeof(long_str) - 1);
    long_str[sizeof(long_str) - 1] = '\0';
    cfgpack_buf_init(&b, blob, sizeof(blob));
    CHECK(cfgpack_msgpack_encode_map_header(&b, 3) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint_key(&b, 1) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint64(&b, 9) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint_key(&b, 2) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_str(&b, long_str, strlen(long_str)) ==
          CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint_key(&b, 3) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint64(&b, 5) == CFGPACK_OK);
    blob_len = b.len;
    test_append_crc(blob, &blob_len);

    CHECK(cfgpack_pagein_buf(&ctx, blob, blob_len) == CFGPACK_ERR_STR_TOO_LONG);
    LOG("Blob with over-long string rejected: STR_TOO_LONG");

    CHECK(cfgpack_get_size(&ctx) == 3);
    CHECK(cfgpack_get(&ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 7);
    CHECK(cfgpack_get_str(&ctx, 2, &sp, &sl) == CFGPACK_OK);
    CHECK(sl == 5 && memcmp(sp, "hello", 5) == 0);
    CHECK(cfgpack_get(&ctx, 3, &v) == CFGPACK_OK && v.v.u64 == 1234);
    LOG("All three entries still present and unchanged (ok)");

    /* Blob 2: key 1 valid, key 3 carries a string for a u16 entry */
    cfgpack_buf_init(&b, blob, sizeof(blob));
    CHECK(cfgpack_msgpack_encode_map_header(&b, 2) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint_key(&b, 1) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint64(&b, 9) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint_key(&b, 3) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_str(&b, "no", 2) == CFGPACK_OK);
    blob_len = b.len;
    test_append_crc(blob, &blob_len);

    CHECK(cfgpack_pagein_buf(&ctx, blob, blob_len) ==
          CFGPACK_ERR_TYPE_MISMATCH);
    CHECK(cfgpack_get_size(&ctx) == 3);
    CHECK(cfgpack_get(&ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 7);
    CHECK(cfgpack_get_str(&ctx, 2, &sp, &sl) == CFGPACK_OK);
    CHECK(sl == 5 && memcmp(sp, "hello", 5) == 0);
    CHECK(cfgpack_get(&ctx, 3, &v) == CFGPACK_OK && v.v.u64 == 1234);
    LOG("Type-mismatch blob rejected, context unchanged (ok)");

    /* Blob 3: valid, proves the context still loads normally afterwards */
    cfgpack_buf_init(&b, blob, sizeof(blob));
    CHECK(cfgpack_msgpack_encode_map_header(&b, 2) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint_key(&b, 1) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint64(&b, 9) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_uint_key(&b, 2) == CFGPACK_OK);
    CHECK(cfgpack_msgpack_encode_str(&b, "bye", 3) == CFGPACK_OK);
    blob_len = b.len;
    test_append_crc(blob, &blob_len);

    CHECK(cfgpack_pagein_buf(&ctx, blob, blob_len) == CFGPACK_OK);
    CHECK(cfgpack_get(&ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 9);
    CHECK(cfgpack_get_str(&ctx, 2, &sp, &sl) == CFGPACK_OK);
    CHECK(sl == 3 && memcmp(sp, "bye", 3) == 0);
    CHECK(cfgpack_get(&ctx, 3, &v) == CFGPACK_ERR_MISSING);
    LOG("Valid blob loads: e0=9, e1=\"bye\", e2 absent (no default) (ok)");

    return (TEST_OK);
}

TEST_CASE(test_coerce_unsigned_to_signed_same_width) {
    LOG_SECTION(
        "Unsigned-to-signed coercion at the same width is range checked");

    static const struct {
        cfgpack_type_t wire;
        cfgpack_type_t schema;
        uint64_t fits;
        uint64_t too_big;
    } cases[] = {
        {CFGPACK_TYPE_U8, CFGPACK_TYPE_I8, 127, 128},
        {CFGPACK_TYPE_U8, CFGPACK_TYPE_I8, 100, 200},
        {CFGPACK_TYPE_U16, CFGPACK_TYPE_I16, 32767, 32768},
        {CFGPACK_TYPE_U32, CFGPACK_TYPE_I32, 2147483647ULL, 2147483648ULL},
        {CFGPACK_TYPE_U64, CFGPACK_TYPE_I64, 9223372036854775807ULL,
         9223372036854775808ULL},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        cfgpack_schema_t old_s;
        cfgpack_schema_t new_s;
        cfgpack_entry_t old_e[1];
        cfgpack_entry_t new_e[1];
        cfgpack_ctx_t old_c;
        cfgpack_ctx_t new_c;
        cfgpack_value_t old_v[1];
        cfgpack_value_t new_v[1];
        cfgpack_value_t raw;
        cfgpack_value_t v;
        uint8_t buf[64];
        size_t len = 0;

        make_schema(&old_s, old_e, 1);
        old_e[0].type = cases[i].wire;
        make_schema(&new_s, new_e, 1);
        new_e[0].type = cases[i].schema;
        CHECK(cfgpack_init(&old_c, &old_s, old_v, 1, NULL, 0, NULL, 0) ==
              CFGPACK_OK);
        CHECK(cfgpack_init(&new_c, &new_s, new_v, 1, NULL, 0, NULL, 0) ==
              CFGPACK_OK);

        memset(&raw, 0, sizeof(raw));
        raw.type = cases[i].wire;

        raw.v.u64 = cases[i].fits;
        CHECK(cfgpack_set(&old_c, 1, &raw) == CFGPACK_OK);
        CHECK(cfgpack_pageout(&old_c, buf, sizeof(buf), &len) == CFGPACK_OK);
        CHECK(cfgpack_pagein_buf(&new_c, buf, len) == CFGPACK_OK);
        CHECK(cfgpack_get(&new_c, 1, &v) == CFGPACK_OK);
        CHECK(v.v.i64 == (int64_t)cases[i].fits);
        LOG("case %zu: %" PRIu64 " fits -> %" PRId64 " (ok)", i, cases[i].fits,
            v.v.i64);

        raw.v.u64 = cases[i].too_big;
        CHECK(cfgpack_set(&old_c, 1, &raw) == CFGPACK_OK);
        CHECK(cfgpack_pageout(&old_c, buf, sizeof(buf), &len) == CFGPACK_OK);
        CHECK(cfgpack_pagein_buf(&new_c, buf, len) ==
              CFGPACK_ERR_TYPE_MISMATCH);
        LOG("case %zu: %" PRIu64 " rejected with TYPE_MISMATCH (ok)", i,
            cases[i].too_big);
    }

    return (TEST_OK);
}

TEST_CASE(test_coerce_unsigned_to_signed) {
    LOG_SECTION("Unsigned-to-signed cross-sign widening");

    /* Test u8 -> i16 */
    {
        cfgpack_schema_t old_s, new_s;
        cfgpack_entry_t old_e[1], new_e[1];
        cfgpack_ctx_t old_c, new_c;
        cfgpack_value_t old_v[1], new_v[1];
        uint8_t buf[64];
        size_t len = 0;
        char osp[1], nsp[1];
        uint16_t oso[1], nso[1];
        cfgpack_value_t v;

        make_schema(&old_s, old_e, 1);
        old_e[0].type = CFGPACK_TYPE_U8;
        make_schema(&new_s, new_e, 1);
        new_e[0].type = CFGPACK_TYPE_I16;

        CHECK(cfgpack_init(&old_c, &old_s, old_v, 1, osp, 1, oso, 0) ==
              CFGPACK_OK);
        CHECK(cfgpack_init(&new_c, &new_s, new_v, 1, nsp, 1, nso, 0) ==
              CFGPACK_OK);

        CHECK(cfgpack_set_u8(&old_c, 1, 200) == CFGPACK_OK);
        CHECK(cfgpack_pageout(&old_c, buf, sizeof(buf), &len) == CFGPACK_OK);
        CHECK(cfgpack_pagein_remap(&new_c, buf, len, NULL, 0) == CFGPACK_OK);
        CHECK(cfgpack_get(&new_c, 1, &v) == CFGPACK_OK);
        CHECK(v.v.i64 == 200);
        LOG("u8(200) -> i16: %" PRId64 " (correct)", v.v.i64);
    }

    /* Test u16 -> i32 */
    {
        cfgpack_schema_t old_s, new_s;
        cfgpack_entry_t old_e[1], new_e[1];
        cfgpack_ctx_t old_c, new_c;
        cfgpack_value_t old_v[1], new_v[1];
        uint8_t buf[64];
        size_t len = 0;
        char osp[1], nsp[1];
        uint16_t oso[1], nso[1];
        cfgpack_value_t v;

        make_schema(&old_s, old_e, 1);
        old_e[0].type = CFGPACK_TYPE_U16;
        make_schema(&new_s, new_e, 1);
        new_e[0].type = CFGPACK_TYPE_I32;

        CHECK(cfgpack_init(&old_c, &old_s, old_v, 1, osp, 1, oso, 0) ==
              CFGPACK_OK);
        CHECK(cfgpack_init(&new_c, &new_s, new_v, 1, nsp, 1, nso, 0) ==
              CFGPACK_OK);

        CHECK(cfgpack_set_u16(&old_c, 1, 50000) == CFGPACK_OK);
        CHECK(cfgpack_pageout(&old_c, buf, sizeof(buf), &len) == CFGPACK_OK);
        CHECK(cfgpack_pagein_remap(&new_c, buf, len, NULL, 0) == CFGPACK_OK);
        CHECK(cfgpack_get(&new_c, 1, &v) == CFGPACK_OK);
        CHECK(v.v.i64 == 50000);
        LOG("u16(50000) -> i32: %" PRId64 " (correct)", v.v.i64);
    }

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 10. f32 -> f64 widening
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_coerce_f32_to_f64) {
    LOG_SECTION("f32 -> f64 widening via pagein_remap");

    cfgpack_schema_t old_s, new_s;
    cfgpack_entry_t old_e[1], new_e[1];
    cfgpack_ctx_t old_c, new_c;
    cfgpack_value_t old_v[1], new_v[1];
    uint8_t buf[64];
    size_t len = 0;
    char osp[1], nsp[1];
    uint16_t oso[1], nso[1];
    cfgpack_value_t v;

    make_schema(&old_s, old_e, 1);
    old_e[0].type = CFGPACK_TYPE_F32;
    make_schema(&new_s, new_e, 1);
    new_e[0].type = CFGPACK_TYPE_F64;

    CHECK(cfgpack_init(&old_c, &old_s, old_v, 1, osp, 1, oso, 0) == CFGPACK_OK);
    CHECK(cfgpack_init(&new_c, &new_s, new_v, 1, nsp, 1, nso, 0) == CFGPACK_OK);

    CHECK(cfgpack_set_f32(&old_c, 1, 3.25f) == CFGPACK_OK);
    LOG("Set old f32 = 3.25");

    CHECK(cfgpack_pageout(&old_c, buf, sizeof(buf), &len) == CFGPACK_OK);
    LOG("Pageout succeeded, len=%zu", len);

    CHECK(cfgpack_pagein_remap(&new_c, buf, len, NULL, 0) == CFGPACK_OK);
    LOG("Pagein with f32->f64 coercion succeeded");

    CHECK(cfgpack_get(&new_c, 1, &v) == CFGPACK_OK);
    CHECK(fabs(v.v.f64 - 3.25) < 1e-6);
    LOG("f64 = %f (correct)", v.v.f64);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 11. fstr -> str widening
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_coerce_fstr_to_str) {
    LOG_SECTION("fstr -> str widening via pagein_remap");

    cfgpack_schema_t old_s, new_s;
    cfgpack_entry_t old_e[1], new_e[1];
    cfgpack_ctx_t old_c, new_c;
    cfgpack_value_t old_v[1], new_v[1];
    uint8_t buf[64];
    size_t len = 0;
    char old_sp[32], new_sp[128];
    uint16_t old_so[1], new_so[1];

    LOG("Old schema: fstr@1, New schema: str@1");
    make_schema(&old_s, old_e, 1);
    old_e[0].type = CFGPACK_TYPE_FSTR;
    make_schema(&new_s, new_e, 1);
    new_e[0].type = CFGPACK_TYPE_STR;

    CHECK(cfgpack_init(&old_c, &old_s, old_v, 1, old_sp, sizeof(old_sp), old_so,
                       1) == CFGPACK_OK);
    CHECK(cfgpack_init(&new_c, &new_s, new_v, 1, new_sp, sizeof(new_sp), new_so,
                       1) == CFGPACK_OK);

    CHECK(cfgpack_set_fstr(&old_c, 1, "short") == CFGPACK_OK);
    LOG("Set old fstr = 'short'");

    CHECK(cfgpack_pageout(&old_c, buf, sizeof(buf), &len) == CFGPACK_OK);
    LOG("Pageout succeeded, len=%zu", len);

    CHECK(cfgpack_pagein_remap(&new_c, buf, len, NULL, 0) == CFGPACK_OK);
    LOG("Pagein with fstr->str coercion succeeded");

    const char *str_out;
    uint16_t str_len;
    CHECK(cfgpack_get_str(&new_c, 1, &str_out, &str_len) == CFGPACK_OK);
    CHECK(str_len == 5);
    CHECK(strncmp(str_out, "short", 5) == 0);
    LOG("str@1 = '%s' len=%u (correct)", str_out, str_len);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 12. pagein_remap restores presence for new-schema entries with defaults
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_remap_defaults_restored) {
    LOG_SECTION(
        "Remap: new entries with has_default are present after migrate");

    /* Old schema: u8@1, u8@2 (no defaults)
     * New schema: u8@1, u8@2, u8@3(has_default=1, default=99)
     * Remap: identity (no index changes)
     *
     * Old data contains only keys 1 and 2.
     * After remap into new schema, entry 3 should be present because
     * it has has_default=1.
     */
    cfgpack_schema_t old_schema, new_schema;
    cfgpack_entry_t old_entries[2], new_entries[3];
    cfgpack_ctx_t old_ctx, new_ctx;
    cfgpack_value_t old_values[2], new_values[3];
    uint8_t buf[128];
    size_t len = 0;
    char old_str_pool[1], new_str_pool[1];
    uint16_t old_str_offsets[1], new_str_offsets[1];
    cfgpack_value_t v;

    LOG("Setting up old schema: u8@1, u8@2 (no defaults)");
    make_schema(&old_schema, old_entries, 2);
    snprintf(old_schema.map_name, sizeof(old_schema.map_name), "old");

    LOG("Setting up new schema: u8@1, u8@2, u8@3(default=99)");
    make_schema(&new_schema, new_entries, 3);
    snprintf(new_schema.map_name, sizeof(new_schema.map_name), "new");
    new_schema.version = 2;
    /* Entry 2 (index 3) has a default value */
    new_entries[2].has_default = 1;

    /* Pre-populate the default value in new_values[2] (simulating parser)
     * cfgpack_init() rejects a defaulted entry whose value slot is not
     * already typed, so this must come first. */
    new_values[2].type = CFGPACK_TYPE_U8;
    new_values[2].v.u64 = 99;
    LOG("Pre-set default value: new_values[2] = u8(99)");

    CHECK(cfgpack_init(&old_ctx, &old_schema, old_values, 2, old_str_pool,
                       sizeof(old_str_pool), old_str_offsets, 0) == CFGPACK_OK);
    CHECK(cfgpack_init(&new_ctx, &new_schema, new_values, 3, new_str_pool,
                       sizeof(new_str_pool), new_str_offsets, 0) == CFGPACK_OK);

    /* Set old schema values */
    CHECK(cfgpack_set_u8(&old_ctx, 1, 10) == CFGPACK_OK);
    CHECK(cfgpack_set_u8(&old_ctx, 2, 20) == CFGPACK_OK);
    LOG("Set old values: 1=10, 2=20");

    /* Pageout old data */
    CHECK(cfgpack_pageout(&old_ctx, buf, sizeof(buf), &len) == CFGPACK_OK);
    LOG("Pageout succeeded, len=%zu", len);

    /* Pagein with remap into new context */
    CHECK(cfgpack_pagein_remap(&new_ctx, buf, len, NULL, 0) == CFGPACK_OK);
    LOG("Pagein remap succeeded");

    /* Verify migrated entries */
    CHECK(cfgpack_get(&new_ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 10);
    LOG("Key 1 = %" PRIu64 " (migrated, correct)", v.v.u64);
    CHECK(cfgpack_get(&new_ctx, 2, &v) == CFGPACK_OK && v.v.u64 == 20);
    LOG("Key 2 = %" PRIu64 " (migrated, correct)", v.v.u64);

    /* Key 3 was NOT in old data, but has_default=1 -> must be present */
    CHECK(cfgpack_get(&new_ctx, 3, &v) == CFGPACK_OK);
    CHECK(v.v.u64 == 99);
    LOG("Key 3 = %" PRIu64 " (default restored, correct)", v.v.u64);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 13. pagein_buf restores presence for entries with defaults not in payload
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_pagein_buf_defaults_restored) {
    LOG_SECTION("pagein_buf: entries with defaults present after partial load");

    /* Schema: u8@1(no default), u8@2(has_default=1, default=42)
     * Payload contains only key 1.
     * After pagein_buf, key 2 should still be present with its default.
     */
    cfgpack_schema_t schema;
    cfgpack_entry_t entries[2];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[2];
    char str_pool[1];
    uint16_t str_offsets[1];
    cfgpack_value_t v;

    LOG("Setting up schema: u8@1(no default), u8@2(default=42)");
    make_schema(&schema, entries, 2);
    entries[1].has_default = 1;

    /* Pre-populate the default value (simulating parser)
     * cfgpack_init() rejects a defaulted entry whose value slot is not
     * already typed, so this must come first. */
    values[1].type = CFGPACK_TYPE_U8;
    values[1].v.u64 = 42;
    LOG("Pre-set default: values[1] = u8(42)");

    CHECK(cfgpack_init(&ctx, &schema, values, 2, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);

    /* Craft minimal msgpack: map(1) {key=1: val=77} */
    uint8_t buf[16];
    size_t buf_len = 0;
    buf[buf_len++] = 0x81; /* map(1) */
    buf[buf_len++] = 0x01; /* key=1 */
    buf[buf_len++] = 0x4d; /* val=77 */
    test_append_crc(buf, &buf_len);
    LOG("Crafted payload: map(1) {1: 77}");

    CHECK(cfgpack_pagein_buf(&ctx, buf, buf_len) == CFGPACK_OK);
    LOG("Pagein succeeded");

    /* Key 1 was in payload -> present */
    CHECK(cfgpack_get(&ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 77);
    LOG("Key 1 = %" PRIu64 " (from payload, correct)", v.v.u64);

    /* Key 2 was NOT in payload but has_default=1 -> present */
    CHECK(cfgpack_get(&ctx, 2, &v) == CFGPACK_OK);
    CHECK(v.v.u64 == 42);
    LOG("Key 2 = %" PRIu64 " (default restored, correct)", v.v.u64);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 14. Entries without defaults remain absent after remap
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_remap_no_default_stays_absent) {
    LOG_SECTION("Remap: entries without default remain absent");

    /* Old schema: u8@1
     * New schema: u8@1, u8@2(no default), u8@3(has_default=1, default=55)
     * Old data contains only key 1.
     * After remap: key 1 present, key 2 absent, key 3 present (default).
     */
    cfgpack_schema_t old_schema, new_schema;
    cfgpack_entry_t old_entries[1], new_entries[3];
    cfgpack_ctx_t old_ctx, new_ctx;
    cfgpack_value_t old_values[1], new_values[3];
    uint8_t buf[128];
    size_t len = 0;
    char old_str_pool[1], new_str_pool[1];
    uint16_t old_str_offsets[1], new_str_offsets[1];
    cfgpack_value_t v;

    LOG("Setting up old schema: u8@1");
    make_schema(&old_schema, old_entries, 1);
    snprintf(old_schema.map_name, sizeof(old_schema.map_name), "old");

    LOG("Setting up new schema: u8@1, u8@2(no default), u8@3(default=55)");
    make_schema(&new_schema, new_entries, 3);
    snprintf(new_schema.map_name, sizeof(new_schema.map_name), "new");
    new_schema.version = 2;
    new_entries[1].has_default = 0; /* explicitly no default */
    new_entries[2].has_default = 1; /* has default */

    /* Pre-populate the default for entry 2 (index 3)
     * cfgpack_init() rejects a defaulted entry whose value slot is not
     * already typed, so this must come first. */
    new_values[2].type = CFGPACK_TYPE_U8;
    new_values[2].v.u64 = 55;
    LOG("Pre-set default: new_values[2] = u8(55)");

    CHECK(cfgpack_init(&old_ctx, &old_schema, old_values, 1, old_str_pool,
                       sizeof(old_str_pool), old_str_offsets, 0) == CFGPACK_OK);
    CHECK(cfgpack_init(&new_ctx, &new_schema, new_values, 3, new_str_pool,
                       sizeof(new_str_pool), new_str_offsets, 0) == CFGPACK_OK);

    CHECK(cfgpack_set_u8(&old_ctx, 1, 77) == CFGPACK_OK);
    LOG("Set old value: 1=77");

    CHECK(cfgpack_pageout(&old_ctx, buf, sizeof(buf), &len) == CFGPACK_OK);
    LOG("Pageout succeeded, len=%zu", len);

    CHECK(cfgpack_pagein_remap(&new_ctx, buf, len, NULL, 0) == CFGPACK_OK);
    LOG("Pagein remap succeeded");

    /* Key 1: migrated from old data */
    CHECK(cfgpack_get(&new_ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 77);
    LOG("Key 1 = %" PRIu64 " (migrated, correct)", v.v.u64);

    /* Key 2: NOT in old data, has_default=0 -> MISSING */
    CHECK(cfgpack_get(&new_ctx, 2, &v) == CFGPACK_ERR_MISSING);
    LOG("Key 2 correctly absent: CFGPACK_ERR_MISSING");

    /* Key 3: NOT in old data, has_default=1 -> present with default */
    CHECK(cfgpack_get(&new_ctx, 3, &v) == CFGPACK_OK);
    CHECK(v.v.u64 == 55);
    LOG("Key 3 = %" PRIu64 " (default restored, correct)", v.v.u64);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 15. Remap + defaults + type widening combined
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_remap_defaults_with_widening) {
    LOG_SECTION("Remap with defaults restoration AND type widening");

    /* Old schema: u8@10, u8@11
     * New schema: u16@20 (widened), u16@21, u16@22(has_default=1, default=500)
     * Remap: 10->20, 11->21
     * Old data: key 10=200, key 11=150
     *
     * After remap:
     *   - Key 20: u8(200) widened to u16(200)
     *   - Key 21: u8(150) widened to u16(150)
     *   - Key 22: not in old data, default u16(500)
     */
    cfgpack_schema_t old_schema, new_schema;
    cfgpack_entry_t old_entries[2], new_entries[3];
    cfgpack_ctx_t old_ctx, new_ctx;
    cfgpack_value_t old_values[2], new_values[3];
    uint8_t buf[128];
    size_t len = 0;
    char old_str_pool[1], new_str_pool[1];
    uint16_t old_str_offsets[1], new_str_offsets[1];
    cfgpack_value_t v;

    LOG("Setting up old schema: u8@10, u8@11");
    snprintf(old_schema.map_name, sizeof(old_schema.map_name), "old");
    old_schema.version = 1;
    old_schema.entry_count = 2;
    old_schema.entries = old_entries;
    old_entries[0] = (cfgpack_entry_t){.index = 10,
                                       .type = CFGPACK_TYPE_U8,
                                       .has_default = 0};
    snprintf(old_entries[0].name, sizeof(old_entries[0].name), "a");
    old_entries[1] = (cfgpack_entry_t){.index = 11,
                                       .type = CFGPACK_TYPE_U8,
                                       .has_default = 0};
    snprintf(old_entries[1].name, sizeof(old_entries[1].name), "b");

    LOG("Setting up new schema: u16@20, u16@21, u16@22(default=500)");
    snprintf(new_schema.map_name, sizeof(new_schema.map_name), "new");
    new_schema.version = 2;
    new_schema.entry_count = 3;
    new_schema.entries = new_entries;
    new_entries[0] = (cfgpack_entry_t){.index = 20,
                                       .type = CFGPACK_TYPE_U16,
                                       .has_default = 0};
    snprintf(new_entries[0].name, sizeof(new_entries[0].name), "a");
    new_entries[1] = (cfgpack_entry_t){.index = 21,
                                       .type = CFGPACK_TYPE_U16,
                                       .has_default = 0};
    snprintf(new_entries[1].name, sizeof(new_entries[1].name), "b");
    new_entries[2] = (cfgpack_entry_t){.index = 22,
                                       .type = CFGPACK_TYPE_U16,
                                       .has_default = 1};
    snprintf(new_entries[2].name, sizeof(new_entries[2].name), "c");

    /* Pre-populate the default for entry 2 (index 22)
     * cfgpack_init() rejects a defaulted entry whose value slot is not
     * already typed, so this must come first. */
    new_values[2].type = CFGPACK_TYPE_U16;
    new_values[2].v.u64 = 500;
    LOG("Pre-set default: new_values[2] = u16(500)");

    CHECK(cfgpack_init(&old_ctx, &old_schema, old_values, 2, old_str_pool,
                       sizeof(old_str_pool), old_str_offsets, 0) == CFGPACK_OK);
    CHECK(cfgpack_init(&new_ctx, &new_schema, new_values, 3, new_str_pool,
                       sizeof(new_str_pool), new_str_offsets, 0) == CFGPACK_OK);

    CHECK(cfgpack_set_u8(&old_ctx, 10, 200) == CFGPACK_OK);
    CHECK(cfgpack_set_u8(&old_ctx, 11, 150) == CFGPACK_OK);
    LOG("Set old values: 10=200, 11=150");

    CHECK(cfgpack_pageout(&old_ctx, buf, sizeof(buf), &len) == CFGPACK_OK);
    LOG("Pageout succeeded, len=%zu", len);

    cfgpack_remap_entry_t remap[] = {{10, 20}, {11, 21}};
    CHECK(cfgpack_pagein_remap(&new_ctx, buf, len, remap, 2) == CFGPACK_OK);
    LOG("Pagein with remap succeeded");

    /* Key 20: u8(200) widened to u16 */
    CHECK(cfgpack_get(&new_ctx, 20, &v) == CFGPACK_OK && v.v.u64 == 200);
    LOG("Key 20 = %" PRIu64 " (widened u8->u16, correct)", v.v.u64);

    /* Key 21: u8(150) widened to u16 */
    CHECK(cfgpack_get(&new_ctx, 21, &v) == CFGPACK_OK && v.v.u64 == 150);
    LOG("Key 21 = %" PRIu64 " (widened u8->u16, correct)", v.v.u64);

    /* Key 22: not in old data, has_default=1 -> present */
    CHECK(cfgpack_get(&new_ctx, 22, &v) == CFGPACK_OK);
    CHECK(v.v.u64 == 500);
    LOG("Key 22 = %" PRIu64 " (default restored, correct)", v.v.u64);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 16. Decoded entry overrides default (default not double-applied)
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_remap_decoded_overrides_default) {
    LOG_SECTION("Decoded value from old data overrides default");

    /* New schema: u8@1(has_default=1, default=99)
     * Old data contains key 1 = 42
     * After remap: key 1 should be 42, NOT 99
     */
    cfgpack_schema_t old_schema, new_schema;
    cfgpack_entry_t old_entries[1], new_entries[1];
    cfgpack_ctx_t old_ctx, new_ctx;
    cfgpack_value_t old_values[1], new_values[1];
    uint8_t buf[64];
    size_t len = 0;
    char old_str_pool[1], new_str_pool[1];
    uint16_t old_str_offsets[1], new_str_offsets[1];
    cfgpack_value_t v;

    LOG("Setting up old schema: u8@1 (no default)");
    make_schema(&old_schema, old_entries, 1);
    snprintf(old_schema.map_name, sizeof(old_schema.map_name), "old");

    LOG("Setting up new schema: u8@1 (has_default=1, default=99)");
    make_schema(&new_schema, new_entries, 1);
    snprintf(new_schema.map_name, sizeof(new_schema.map_name), "new");
    new_schema.version = 2;
    new_entries[0].has_default = 1;

    /* Pre-populate the default
     * cfgpack_init() rejects a defaulted entry whose value slot is not
     * already typed, so this must come first. */
    new_values[0].type = CFGPACK_TYPE_U8;
    new_values[0].v.u64 = 99;
    LOG("Pre-set default: new_values[0] = u8(99)");

    CHECK(cfgpack_init(&old_ctx, &old_schema, old_values, 1, old_str_pool,
                       sizeof(old_str_pool), old_str_offsets, 0) == CFGPACK_OK);
    CHECK(cfgpack_init(&new_ctx, &new_schema, new_values, 1, new_str_pool,
                       sizeof(new_str_pool), new_str_offsets, 0) == CFGPACK_OK);

    CHECK(cfgpack_set_u8(&old_ctx, 1, 42) == CFGPACK_OK);
    LOG("Set old value: 1=42");

    CHECK(cfgpack_pageout(&old_ctx, buf, sizeof(buf), &len) == CFGPACK_OK);
    LOG("Pageout succeeded, len=%zu", len);

    CHECK(cfgpack_pagein_remap(&new_ctx, buf, len, NULL, 0) == CFGPACK_OK);
    LOG("Pagein remap succeeded");

    /* Key 1 was in old data with value 42 -> decoded value takes precedence */
    CHECK(cfgpack_get(&new_ctx, 1, &v) == CFGPACK_OK);
    CHECK(v.v.u64 == 42);
    LOG("Key 1 = %" PRIu64 " (decoded value, not default 99, correct)",
        v.v.u64);

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 17. pageout with too-small buffer reports needed size without overrun
 *
 * Regression: when the encoded size exceeded out_cap, the CRC used to be
 * computed over buf.len bytes of `out` — past the end of the caller's
 * buffer (caught by ASan).  Now the size failure is reported first, with
 * *out_len set to the required size, matching cfgpack_pageout_measure.
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_pageout_small_buffer_reports_size) {
    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    char str_pool[1];
    uint16_t str_offsets[1];
    uint8_t buf[64];
    size_t need = 0;
    size_t len = 0;

    make_schema(&schema, entries, 1);
    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);
    CHECK(cfgpack_set_u8(&ctx, 1, 42) == CFGPACK_OK);

    CHECK(cfgpack_pageout_measure(&ctx, &need) == CFGPACK_OK);
    CHECK(need > 12 && need <= sizeof(buf));
    LOG("Measured size: %zu bytes", need);

    /* One byte short: must fail and report the required size */
    memset(buf, 0xAA, sizeof(buf));
    CHECK(cfgpack_pageout(&ctx, buf, need - 1, &len) == CFGPACK_ERR_ENCODE);
    CHECK(len == need);
    LOG("pageout into %zu bytes: ERR_ENCODE, out_len=%zu (ok)", need - 1, len);

    /* Exact fit succeeds */
    CHECK(cfgpack_pageout(&ctx, buf, need, &len) == CFGPACK_OK);
    CHECK(len == need);
    CHECK(cfgpack_pagein_buf(&ctx, buf, len) == CFGPACK_OK);
    LOG("Exact-fit pageout + pagein round-trip (ok)");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * 18. pagein_remap ignores map keys above the uint16 index range
 *
 * Regression: the key was truncated with a uint16_t cast before matching,
 * so a (CRC-valid) blob key of 65537 aliased index 1.  Oversized keys must
 * now be skipped like any other unknown key.
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_pagein_key_above_uint16_skipped) {
    cfgpack_schema_t schema;
    cfgpack_entry_t entries[1];
    cfgpack_ctx_t ctx;
    cfgpack_value_t values[1];
    char str_pool[1];
    uint16_t str_offsets[1];
    uint8_t blob[64];
    size_t len = 0;
    cfgpack_value_t v;

    make_schema(&schema, entries, 1);
    CHECK(cfgpack_init(&ctx, &schema, values, 1, str_pool, sizeof(str_pool),
                       str_offsets, 0) == CFGPACK_OK);

    /* Hand-craft a blob: {0: "test", 65537: 42} + CRC.  65537 & 0xFFFF == 1,
     * so a truncating decoder would store 42 into entry index 1. */
    blob[len++] = 0x82; /* fixmap, 2 entries */
    blob[len++] = 0x00; /* key 0 (reserved name) */
    blob[len++] = 0xa4; /* fixstr len 4 */
    blob[len++] = 't';
    blob[len++] = 'e';
    blob[len++] = 's';
    blob[len++] = 't';
    blob[len++] = 0xce; /* uint32 key */
    blob[len++] = 0x00;
    blob[len++] = 0x01;
    blob[len++] = 0x00;
    blob[len++] = 0x01; /* 65537 */
    blob[len++] = 0x2a; /* value 42 */
    test_append_crc(blob, &len);
    LOG_HEX("Crafted blob", blob, len);

    CHECK(cfgpack_pagein_buf(&ctx, blob, len) == CFGPACK_OK);
    LOG("Pagein succeeded (oversized key tolerated)");

    /* Entry 1 has no default and must NOT have been aliased by key 65537 */
    CHECK(cfgpack_get(&ctx, 1, &v) == CFGPACK_ERR_MISSING);
    LOG("Entry 1 still absent: key 65537 did not alias index 1 (ok)");

    return TEST_OK;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Removed entries must not leak into a slot the remap table reassigns.
 *
 * Regression: an old key missing from the table kept its index, so when
 * another entry was moved onto that index the removed entry's value
 * overwrote it.
 * ═══════════════════════════════════════════════════════════════════════════ */
TEST_CASE(test_remap_removed_entry_dropped) {
    LOG_SECTION("Remap: removed old entry does not land in a reused index");

    cfgpack_schema_t old_schema, new_schema;
    cfgpack_entry_t old_entries[2], new_entries[2];
    cfgpack_ctx_t old_ctx, new_ctx;
    cfgpack_value_t old_values[2], new_values[2];
    uint8_t buf[64];
    size_t len = 0;
    char str_pool[1];
    uint16_t str_offsets[1];
    cfgpack_value_t v;

    /* Old schema: u8@1 = 50, u8@2 = 7 */
    make_schema(&old_schema, old_entries, 2);
    CHECK(cfgpack_init(&old_ctx, &old_schema, old_values, 2, str_pool, 0,
                       str_offsets, 0) == CFGPACK_OK);
    CHECK(cfgpack_set_u8(&old_ctx, 1, 50) == CFGPACK_OK);
    CHECK(cfgpack_set_u8(&old_ctx, 2, 7) == CFGPACK_OK);
    CHECK(cfgpack_pageout(&old_ctx, buf, sizeof(buf), &len) == CFGPACK_OK);

    /* Old 1 moves to 2, old 2 is removed: the unmapped key 2 is dropped */
    {
        cfgpack_remap_entry_t remap[] = {{1, 2}};

        make_schema(&new_schema, new_entries, 1);
        new_entries[0].index = 2;
        CHECK(cfgpack_init(&new_ctx, &new_schema, new_values, 1, str_pool, 0,
                           str_offsets, 0) == CFGPACK_OK);
        CHECK(cfgpack_pagein_remap(&new_ctx, buf, len, remap, 1) == CFGPACK_OK);
        CHECK(cfgpack_get(&new_ctx, 2, &v) == CFGPACK_OK && v.v.u64 == 50);
        LOG("{1->2}: index 2 = %" PRIu64 " (moved value, not removed one)",
            v.v.u64);
    }

    /* A key the table maps explicitly is never dropped: swap 1 and 2 */
    {
        cfgpack_remap_entry_t remap[] = {{1, 2}, {2, 1}};

        make_schema(&new_schema, new_entries, 2);
        CHECK(cfgpack_init(&new_ctx, &new_schema, new_values, 2, str_pool, 0,
                           str_offsets, 0) == CFGPACK_OK);
        CHECK(cfgpack_pagein_remap(&new_ctx, buf, len, remap, 2) == CFGPACK_OK);
        CHECK(cfgpack_get(&new_ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 7);
        CHECK(cfgpack_get(&new_ctx, 2, &v) == CFGPACK_OK && v.v.u64 == 50);
        LOG("{1->2, 2->1}: both values swapped");
    }

    /* Index 2 reused by an unrelated entry: mapping old 2 to 0 drops it */
    {
        cfgpack_remap_entry_t remap[] = {{2, 0}};

        make_schema(&new_schema, new_entries, 2);
        CHECK(cfgpack_init(&new_ctx, &new_schema, new_values, 2, str_pool, 0,
                           str_offsets, 0) == CFGPACK_OK);
        CHECK(cfgpack_pagein_remap(&new_ctx, buf, len, remap, 1) == CFGPACK_OK);
        CHECK(cfgpack_get(&new_ctx, 1, &v) == CFGPACK_OK && v.v.u64 == 50);
        CHECK(cfgpack_get(&new_ctx, 2, &v) == CFGPACK_ERR_MISSING);
        LOG("{2->0}: index 1 kept, index 2 left absent");
    }

    return TEST_OK;
}

int main(void) {
    test_result_t overall = TEST_OK;

    overall |= (test_case_result("pagein_file_nonexistent",
                                 test_pagein_file_nonexistent()) != TEST_OK);
    overall |= (test_case_result("parse_schema_file_nonexistent",
                                 test_parse_schema_file_nonexistent()) !=
                TEST_OK);
    overall |= (test_case_result("json_parse_file_nonexistent",
                                 test_json_parse_file_nonexistent()) !=
                TEST_OK);
    overall |= (test_case_result("json_write_file_bad_path",
                                 test_json_write_file_bad_path()) != TEST_OK);
    overall |= (test_case_result("remap_string_types",
                                 test_remap_string_types()) != TEST_OK);
    overall |= (test_case_result("remap_multiple_entries",
                                 test_remap_multiple_entries()) != TEST_OK);
    overall |= (test_case_result("remap_unmapped_key",
                                 test_remap_unmapped_key()) != TEST_OK);
    overall |= (test_case_result("coerce_signed_widening",
                                 test_coerce_signed_widening()) != TEST_OK);
    overall |= (test_case_result("coerce_unsigned_to_signed",
                                 test_coerce_unsigned_to_signed()) != TEST_OK);
    overall |= (test_case_result(
                    "pagein_failure_leaves_context_untouched",
                    test_pagein_failure_leaves_context_untouched()) != TEST_OK);
    overall |= (test_case_result("coerce_unsigned_to_signed_same_width",
                                 test_coerce_unsigned_to_signed_same_width()) !=
                TEST_OK);
    overall |= (test_case_result("coerce_f32_to_f64",
                                 test_coerce_f32_to_f64()) != TEST_OK);
    overall |= (test_case_result("coerce_fstr_to_str",
                                 test_coerce_fstr_to_str()) != TEST_OK);
    overall |= (test_case_result("remap_defaults_restored",
                                 test_remap_defaults_restored()) != TEST_OK);
    overall |= (test_case_result("pagein_buf_defaults_restored",
                                 test_pagein_buf_defaults_restored()) !=
                TEST_OK);
    overall |= (test_case_result("remap_no_default_stays_absent",
                                 test_remap_no_default_stays_absent()) !=
                TEST_OK);
    overall |= (test_case_result("remap_defaults_with_widening",
                                 test_remap_defaults_with_widening()) !=
                TEST_OK);
    overall |= (test_case_result("remap_decoded_overrides_default",
                                 test_remap_decoded_overrides_default()) !=
                TEST_OK);
    overall |= (test_case_result("pageout_small_buffer_reports_size",
                                 test_pageout_small_buffer_reports_size()) !=
                TEST_OK);
    overall |= (test_case_result("pagein_key_above_uint16_skipped",
                                 test_pagein_key_above_uint16_skipped()) !=
                TEST_OK);
    overall |= (test_case_result("remap_removed_entry_dropped",
                                 test_remap_removed_entry_dropped()) !=
                TEST_OK);

    if (overall == TEST_OK) {
        printf(COLOR_GREEN "ALL PASS" COLOR_RESET "\n");
    } else {
        printf(COLOR_RED "SOME FAIL" COLOR_RESET "\n");
    }
    return (overall);
}
