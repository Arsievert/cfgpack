#ifndef CFGPACK_SCHEMA_INTERNAL_H
#define CFGPACK_SCHEMA_INTERNAL_H

/**
 * @file schema_internal.h
 * @brief Helpers shared by the schema parsers and writers (not public API).
 *
 * Each schema format lives in its own translation unit (schema_map.c,
 * schema_json.c, schema_msgpack.c, schema_write_json.c,
 * schema_write_msgpack.c) so that a static-library link pulls in only the
 * formats an application actually calls.  A device that loads msgpack
 * schemas therefore does not link the text parsers or strtod().  What they
 * have in common is declared here and defined in schema_common.c.
 */

#include "cfgpack/error.h"
#include "cfgpack/schema.h"
#include "cfgpack/value.h"

#include <float.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ─────────────────────────────────────────────────────────────────────────────
 * Internal fat value type - used on the stack during parsing only
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Fat value container with inline string storage (internal only).
 *
 * Used transiently on the stack during parsing to hold string default data
 * before it is written to the string pool. Not exposed in public headers.
 */
typedef struct {
    cfgpack_type_t type;
    union {
        uint64_t u64;
        int64_t i64;
        float f32;
        double f64;
        struct {
            uint16_t len;
            char data[CFGPACK_STR_MAX + 1];
        } str;
        struct {
            uint8_t len;
            char data[CFGPACK_FSTR_MAX + 1];
        } fstr;
    } v;
} cfgpack_fat_value_t;

/* ─────────────────────────────────────────────────────────────────────────────
 * Parse context — shared locals across all three format parsers
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Shared context passed to sub-functions during schema parsing.
 *
 * Bundles the ~11 locals that every format-specific parser uses, so that
 * extracted helpers receive a single pointer instead of a long arg list.
 */
typedef struct {
    int measuring;
    cfgpack_schema_t *out_schema;
    cfgpack_entry_t *entries;
    size_t max_entries;
    cfgpack_value_t *values;
    char *str_pool;
    uint16_t *str_offsets;
    size_t count;
    size_t str_count;
    size_t fstr_count;
    cfgpack_parse_error_t *err;
} parse_ctx_t;

/* ─────────────────────────────────────────────────────────────────────────────
 * MessagePack schema keys (shared by the msgpack parser and writer)
 * ───────────────────────────────────────────────────────────────────────────── */

/* Top-level schema msgpack keys */
#define MP_SCHEMA_KEY_NAME 0
#define MP_SCHEMA_KEY_VERSION 1
#define MP_SCHEMA_KEY_ENTRIES 2

/* Per-entry schema msgpack keys */
#define MP_ENTRY_KEY_INDEX 0
#define MP_ENTRY_KEY_NAME 1
#define MP_ENTRY_KEY_TYPE 2
#define MP_ENTRY_KEY_VALUE 3

/* ─────────────────────────────────────────────────────────────────────────────
 * Small inline helpers
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Record a parse error code and line, if the caller wants them.
 *
 * NULL-safe.  Only the code and line are stored; the library never writes
 * message text, so no diagnostic strings reach an embedded image.
 */
static inline void set_err(cfgpack_parse_error_t *err,
                           size_t line,
                           cfgpack_parse_code_t code) {
    if (!err) {
        return;
    }
    err->line = line;
    err->code = code;
}

/**
 * @brief Check if an entry name exceeds the allowed length.
 */
static inline int name_too_long(const char *name) {
    return (strlen(name) > 5 || strlen(name) == 0);
}

/**
 * @brief Check that a double can be narrowed to float without overflow.
 *
 * Converting a finite double outside float's range is undefined behaviour
 * (C99 6.3.1.5).  Infinities and NaN convert cleanly and are allowed.
 */
static inline int double_fits_float(double d) {
    if (d > FLT_MAX || d < -FLT_MAX) {
        return (d > DBL_MAX || d < -DBL_MAX); /* +/-inf is fine */
    }
    return (1);
}

/* ─────────────────────────────────────────────────────────────────────────────
 * Shared helpers defined in schema_common.c
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Parse a type string into a cfgpack_type_t.
 */
cfgpack_err_t cfgpack_sp_parse_type(const char *tok, cfgpack_type_t *out);

/**
 * @brief Check for duplicate index or name in existing entries.
 */
int cfgpack_sp_has_duplicate(const cfgpack_entry_t *entries,
                             size_t count,
                             uint16_t idx,
                             const char *name);

/**
 * @brief Find entry position by index using binary search (sorted entries).
 */
int cfgpack_sp_find_entry_pos(const cfgpack_entry_t *entries,
                              size_t count,
                              uint16_t index);

/**
 * @brief Write a fat string default into the string pool at the given position.
 */
void cfgpack_sp_fat_str_to_pool(const cfgpack_fat_value_t *fat,
                                size_t entry_pos,
                                cfgpack_value_t *values,
                                const cfgpack_entry_t *entries,
                                char *str_pool,
                                uint16_t *str_offsets);

/**
 * @brief Finalize a parsed schema: sort entries, assign schema fields, set up
 *        string pool offsets, and zero the string pool.
 *
 * Called by all three format-specific parsers between Phase 1 (entry parsing)
 * and Phase 2 (string default extraction).
 *
 * @param opts      Parse options (provides schema, entries, values, pool, etc.)
 * @param count     Number of entries parsed in Phase 1.
 * @return CFGPACK_OK on success, or CFGPACK_ERR_BOUNDS if the string pool is
 *         too small for the parsed entries.
 */
cfgpack_err_t cfgpack_sp_finalize(const cfgpack_parse_opts_t *opts,
                                  size_t count);

/**
 * @brief Initialise a parse context from opts/measure and clear state.
 *
 * @return CFGPACK_OK on success, CFGPACK_ERR_ARGS if required opts fields
 *         are missing in parse mode.
 */
cfgpack_err_t cfgpack_sp_ctx_init(parse_ctx_t *ctx,
                                  const cfgpack_parse_opts_t *opts,
                                  cfgpack_schema_measure_t *measure,
                                  cfgpack_parse_error_t *err);

/**
 * @brief Fill a cfgpack_schema_measure_t from the accumulated context counts.
 */
void cfgpack_sp_fill_measure(const parse_ctx_t *ctx,
                             cfgpack_schema_measure_t *measure);

#endif /* CFGPACK_SCHEMA_INTERNAL_H */
