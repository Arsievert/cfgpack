/**
 * @file schema_common.c
 * @brief Helpers shared by every schema format: entry bookkeeping, sorting,
 *        string-pool layout and the post-parse finalize step.
 */

#include "cfgpack/schema.h"
#include "cfgpack/value.h"

#include "schema_internal.h"

#include <string.h>

/* ─────────────────────────────────────────────────────────────────────────────
 * Entry helpers
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Parse a type string into a cfgpack_type_t.
 */
cfgpack_err_t cfgpack_sp_parse_type(const char *tok, cfgpack_type_t *out) {
    if (strcmp(tok, "u8") == 0) {
        *out = CFGPACK_TYPE_U8;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "u16") == 0) {
        *out = CFGPACK_TYPE_U16;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "u32") == 0) {
        *out = CFGPACK_TYPE_U32;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "u64") == 0) {
        *out = CFGPACK_TYPE_U64;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "i8") == 0) {
        *out = CFGPACK_TYPE_I8;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "i16") == 0) {
        *out = CFGPACK_TYPE_I16;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "i32") == 0) {
        *out = CFGPACK_TYPE_I32;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "i64") == 0) {
        *out = CFGPACK_TYPE_I64;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "f32") == 0) {
        *out = CFGPACK_TYPE_F32;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "f64") == 0) {
        *out = CFGPACK_TYPE_F64;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "str") == 0) {
        *out = CFGPACK_TYPE_STR;
        return (CFGPACK_OK);
    }
    if (strcmp(tok, "fstr") == 0) {
        *out = CFGPACK_TYPE_FSTR;
        return (CFGPACK_OK);
    }
    return (CFGPACK_ERR_INVALID_TYPE);
}

/**
 * @brief Check for duplicate index or name in existing entries.
 */
int cfgpack_sp_has_duplicate(const cfgpack_entry_t *entries,
                             size_t count,
                             uint16_t idx,
                             const char *name) {
    for (size_t i = 0; i < count; ++i) {
        if (entries[i].index == idx) {
            return (1);
        }
        if (strcmp(entries[i].name, name) == 0) {
            return (1);
        }
    }
    return (0);
}

/**
 * @brief Sort entries and values by index using insertion sort.
 */
static void sort_entries(cfgpack_entry_t *entries,
                         cfgpack_value_t *values,
                         size_t n) {
    for (size_t i = 1; i < n; ++i) {
        cfgpack_entry_t key_entry = entries[i];
        cfgpack_value_t key_value = values[i];
        size_t j = i;
        while (j > 0 && entries[j - 1].index > key_entry.index) {
            entries[j] = entries[j - 1];
            values[j] = values[j - 1];
            --j;
        }
        entries[j] = key_entry;
        values[j] = key_value;
    }
}

/**
 * @brief Compute string pool offsets for sorted entries.
 *
 * After sorting, recomputes str_offsets[] in sorted entry order.
 * Returns total pool bytes needed.
 */
static size_t compute_str_offsets(cfgpack_entry_t *entries,
                                  size_t count,
                                  uint16_t *str_offsets,
                                  size_t str_offsets_count) {
    size_t pool_offset = 0;
    size_t slot = 0;
    for (size_t i = 0; i < count; ++i) {
        cfgpack_type_t t = entries[i].type;
        if (t == CFGPACK_TYPE_STR) {
            entries[i].str_slot = (uint8_t)slot;
            if (slot < str_offsets_count && pool_offset <= UINT16_MAX) {
                str_offsets[slot] = (uint16_t)pool_offset;
            }
            slot++;
            pool_offset += CFGPACK_STR_MAX + 1;
        } else if (t == CFGPACK_TYPE_FSTR) {
            entries[i].str_slot = (uint8_t)slot;
            if (slot < str_offsets_count && pool_offset <= UINT16_MAX) {
                str_offsets[slot] = (uint16_t)pool_offset;
            }
            slot++;
            pool_offset += CFGPACK_FSTR_MAX + 1;
        } else {
            entries[i].str_slot = CFGPACK_STR_SLOT_NONE;
        }
    }
    return (pool_offset);
}

/**
 * @brief Find entry position by index using binary search (sorted entries).
 */
int cfgpack_sp_find_entry_pos(const cfgpack_entry_t *entries,
                              size_t count,
                              uint16_t index) {
    size_t hi = count;
    size_t lo = 0;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (entries[mid].index == index) {
            return (int)mid;
        }
        if (entries[mid].index < index) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return (-1);
}

/**
 * @brief Write a fat string default into the string pool at the given position.
 */
void cfgpack_sp_fat_str_to_pool(const cfgpack_fat_value_t *fat,
                                size_t entry_pos,
                                cfgpack_value_t *values,
                                const cfgpack_entry_t *entries,
                                char *str_pool,
                                uint16_t *str_offsets) {
    uint8_t slot = entries[entry_pos].str_slot;
    uint16_t offset;
    char *dst;

    if (slot == CFGPACK_STR_SLOT_NONE) {
        return;
    }

    offset = str_offsets[slot];
    dst = str_pool + offset;

    if (fat->type == CFGPACK_TYPE_STR) {
        memcpy(dst, fat->v.str.data, fat->v.str.len);
        dst[fat->v.str.len] = '\0';
        values[entry_pos].type = CFGPACK_TYPE_STR;
        values[entry_pos].v.str.offset = offset;
        values[entry_pos].v.str.len = fat->v.str.len;
    } else if (fat->type == CFGPACK_TYPE_FSTR) {
        memcpy(dst, fat->v.fstr.data, fat->v.fstr.len);
        dst[fat->v.fstr.len] = '\0';
        values[entry_pos].type = CFGPACK_TYPE_FSTR;
        values[entry_pos].v.fstr.offset = offset;
        values[entry_pos].v.fstr.len = fat->v.fstr.len;
    }
}

/* ─────────────────────────────────────────────────────────────────────────────
 * Schema Finalize — shared post-parse setup used by all three parsers
 * ───────────────────────────────────────────────────────────────────────────── */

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
                                  size_t count) {
    size_t pool_needed;
    size_t str_slots = 0;

    sort_entries(opts->entries, opts->values, count);
    opts->out_schema->entries = opts->entries;
    opts->out_schema->entry_count = count;

    /* Every string entry needs a slot in str_offsets; compute_str_offsets
     * skips out-of-range writes, so an undersized array would otherwise be
     * read out of bounds later by cfgpack_sp_fat_str_to_pool. */
    for (size_t i = 0; i < count; ++i) {
        cfgpack_type_t t = opts->entries[i].type;
        if (t == CFGPACK_TYPE_STR || t == CFGPACK_TYPE_FSTR) {
            str_slots++;
        }
    }
    if (str_slots > opts->str_offsets_count ||
        str_slots >= CFGPACK_STR_SLOT_NONE) {
        set_err(opts->err, 0, CFGPACK_PARSE_STR_OFFSETS_TOO_SMALL);
        return (CFGPACK_ERR_BOUNDS);
    }

    pool_needed = compute_str_offsets(opts->entries, count, opts->str_offsets,
                                      opts->str_offsets_count);
    if (pool_needed > UINT16_MAX) {
        set_err(opts->err, 0, CFGPACK_PARSE_STR_POOL_OFFSET_RANGE);
        return (CFGPACK_ERR_BOUNDS);
    }
    if (pool_needed > opts->str_pool_cap) {
        set_err(opts->err, 0, CFGPACK_PARSE_STR_POOL_TOO_SMALL);
        return (CFGPACK_ERR_BOUNDS);
    }
    if (opts->str_pool_cap > 0) {
        memset(opts->str_pool, 0, opts->str_pool_cap);
    }

    return (CFGPACK_OK);
}

/* ─────────────────────────────────────────────────────────────────────────────
 * Parse context
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Initialise a parse context from opts/measure and clear state.
 *
 * @return CFGPACK_OK on success, CFGPACK_ERR_ARGS if required opts fields
 *         are missing in parse mode.
 */
cfgpack_err_t cfgpack_sp_ctx_init(parse_ctx_t *ctx,
                                  const cfgpack_parse_opts_t *opts,
                                  cfgpack_schema_measure_t *measure,
                                  cfgpack_parse_error_t *err) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->err = err;
    ctx->measuring = (measure != NULL);

    if (!ctx->measuring) {
        if (!opts || !opts->out_schema || !opts->entries || !opts->values) {
            return (CFGPACK_ERR_ARGS);
        }
        /* Same rule as cfgpack_init(): a buffer may be NULL only if its
         * stated capacity is zero. */
        if ((!opts->str_pool && opts->str_pool_cap > 0) ||
            (!opts->str_offsets && opts->str_offsets_count > 0)) {
            return (CFGPACK_ERR_ARGS);
        }
        ctx->out_schema = opts->out_schema;
        ctx->entries = opts->entries;
        ctx->max_entries = opts->max_entries;
        ctx->values = opts->values;
        ctx->str_pool = opts->str_pool;
        ctx->str_offsets = opts->str_offsets;
        memset(ctx->values, 0, ctx->max_entries * sizeof(cfgpack_value_t));
    }
    return (CFGPACK_OK);
}

/**
 * @brief Fill a cfgpack_schema_measure_t from the accumulated context counts.
 */
void cfgpack_sp_fill_measure(const parse_ctx_t *ctx,
                             cfgpack_schema_measure_t *measure) {
    measure->entry_count = ctx->count;
    measure->str_count = ctx->str_count;
    measure->fstr_count = ctx->fstr_count;
    measure->str_pool_size = ctx->str_count * (CFGPACK_STR_MAX + 1) +
                             ctx->fstr_count * (CFGPACK_FSTR_MAX + 1);
}

/* ─────────────────────────────────────────────────────────────────────────────
 * Schema Sizing
 * ───────────────────────────────────────────────────────────────────────────── */

cfgpack_err_t cfgpack_schema_get_sizing(const cfgpack_schema_t *schema,
                                        cfgpack_schema_sizing_t *out) {
    size_t str_pool_size = 0;
    size_t fstr_count = 0;
    size_t str_count = 0;

    if (!schema || !out) {
        return (CFGPACK_ERR_ARGS);
    }

    for (size_t i = 0; i < schema->entry_count; ++i) {
        switch (schema->entries[i].type) {
        case CFGPACK_TYPE_STR:
            str_count++;
            str_pool_size += CFGPACK_STR_MAX + 1; /* Fixed slot per entry */
            break;
        case CFGPACK_TYPE_FSTR:
            fstr_count++;
            str_pool_size += CFGPACK_FSTR_MAX + 1; /* Fixed slot per entry */
            break;
        default: break;
        }
    }

    out->str_count = str_count;
    out->fstr_count = fstr_count;
    out->str_pool_size = str_pool_size;

    return (CFGPACK_OK);
}

void cfgpack_schema_free(cfgpack_schema_t *schema) {
    (void)schema; /* no-op: caller owns buffers */
}
