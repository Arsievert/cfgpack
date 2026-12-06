#include "cfgpack/api.h"
#include "cfgpack/config.h"

#include "typecheck.h"

#include <string.h>

/**
 * @brief Find a schema entry by index using binary search.
 *
 * @param schema Schema containing sorted entries.
 * @param index  Entry index to locate.
 * @return Pointer to entry or NULL if not found.
 */
static const cfgpack_entry_t *find_entry(const cfgpack_schema_t *schema,
                                         uint16_t index) {
    size_t hi = schema->entry_count;
    size_t lo = 0;

    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint16_t mid_idx = schema->entries[mid].index;
        if (mid_idx == index) {
            return (&schema->entries[mid]);
        }
        if (mid_idx < index) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return (NULL);
}

/**
 * @brief Find a schema entry by name using linear search.
 *
 * @param schema Schema containing entries.
 * @param name   Entry name to locate (NUL-terminated).
 * @return Pointer to entry or NULL if not found.
 */
static const cfgpack_entry_t *find_entry_by_name(const cfgpack_schema_t *schema,
                                                 const char *name) {
    for (size_t i = 0; i < schema->entry_count; ++i) {
        if (strcmp(schema->entries[i].name, name) == 0) {
            return (&schema->entries[i]);
        }
    }
    return (NULL);
}

/**
 * @brief Compute offset of an entry within the schema entries array.
 *
 * @param schema Schema containing the entry.
 * @param entry  Entry pointer inside @p schema.
 * @return Zero-based offset for the entry.
 */
static size_t entry_offset(const cfgpack_schema_t *schema,
                           const cfgpack_entry_t *entry) {
    return (size_t)(entry - schema->entries);
}

cfgpack_err_t cfgpack_init_checked(cfgpack_ctx_t *ctx,
                                   cfgpack_schema_t *schema,
                                   cfgpack_value_t *values,
                                   size_t values_count,
                                   char *str_pool,
                                   size_t str_pool_cap,
                                   uint16_t *str_offsets,
                                   size_t str_offsets_count,
                                   size_t max_entries) {
    size_t pool_offset = 0;
    size_t str_slot = 0;

    if (!ctx || !schema) {
        return (CFGPACK_ERR_ARGS);
    }
    /* The caller's cfgpack_ctx_t is laid out for its own CFGPACK_MAX_ENTRIES.
     * If that differs from ours, every field after the presence bitmap sits
     * at a different offset, so refuse before writing anything. */
    if (max_entries != CFGPACK_MAX_ENTRIES) {
        return (CFGPACK_ERR_ARGS);
    }
    if ((!values && schema->entry_count > 0) ||
        (!str_pool && str_pool_cap > 0) ||
        (!str_offsets && str_offsets_count > 0)) {
        return (CFGPACK_ERR_ARGS);
    }

    if (schema->entry_count > CFGPACK_MAX_ENTRIES) {
        return (CFGPACK_ERR_BOUNDS);
    }

    if (values_count < schema->entry_count) {
        return (CFGPACK_ERR_BOUNDS);
    }

    /* Compute string slot offsets and verify pool capacity */
    for (size_t i = 0; i < schema->entry_count; ++i) {
        cfgpack_type_t t = schema->entries[i].type;
        if (t == CFGPACK_TYPE_STR) {
            if (str_slot >= str_offsets_count ||
                str_slot >= CFGPACK_STR_SLOT_NONE) {
                return (CFGPACK_ERR_BOUNDS);
            }
            if (pool_offset > UINT16_MAX) {
                return (CFGPACK_ERR_BOUNDS);
            }
            schema->entries[i].str_slot = (uint8_t)str_slot;
            str_offsets[str_slot] = (uint16_t)pool_offset;
            str_slot++;
            pool_offset += CFGPACK_STR_MAX + 1;
        } else if (t == CFGPACK_TYPE_FSTR) {
            if (str_slot >= str_offsets_count ||
                str_slot >= CFGPACK_STR_SLOT_NONE) {
                return (CFGPACK_ERR_BOUNDS);
            }
            if (pool_offset > UINT16_MAX) {
                return (CFGPACK_ERR_BOUNDS);
            }
            schema->entries[i].str_slot = (uint8_t)str_slot;
            str_offsets[str_slot] = (uint16_t)pool_offset;
            str_slot++;
            pool_offset += CFGPACK_FSTR_MAX + 1;
        } else {
            schema->entries[i].str_slot = CFGPACK_STR_SLOT_NONE;
        }
    }
    if (pool_offset > str_pool_cap) {
        return (CFGPACK_ERR_BOUNDS);
    }

    /* Entries with defaults become present below, so their value slots must
     * already hold what the schema parser wrote.  A fresh or mismatched
     * values array would otherwise be exposed as typed garbage. */
    for (size_t i = 0; i < schema->entry_count; ++i) {
        const cfgpack_entry_t *e = &schema->entries[i];
        const cfgpack_value_t *v = &values[i];

        if (!e->has_default) {
            continue;
        }
        if (v->type != e->type) {
            return (CFGPACK_ERR_TYPE_MISMATCH);
        }
        if (e->type == CFGPACK_TYPE_STR &&
            (v->v.str.offset != str_offsets[e->str_slot] ||
             v->v.str.len > CFGPACK_STR_MAX)) {
            return (CFGPACK_ERR_BOUNDS);
        }
        if (e->type == CFGPACK_TYPE_FSTR &&
            (v->v.fstr.offset != str_offsets[e->str_slot] ||
             v->v.fstr.len > CFGPACK_FSTR_MAX)) {
            return (CFGPACK_ERR_BOUNDS);
        }
    }

    /* Set up context fields — values and str_pool already contain defaults
     * from schema parsing, so we must NOT zero them. */
    memset(ctx->present, 0, sizeof(ctx->present));
    ctx->schema = schema;
    ctx->values = values;
    ctx->values_count = values_count;
    ctx->str_pool = str_pool;
    ctx->str_pool_cap = str_pool_cap;
    ctx->str_offsets = str_offsets;
    ctx->str_offsets_count = str_offsets_count;

    /* Mark entries with defaults as present */
    for (size_t i = 0; i < schema->entry_count; ++i) {
        if (schema->entries[i].has_default) {
            cfgpack_presence_set(ctx, i);
        }
    }

    return (CFGPACK_OK);
}

void cfgpack_free(cfgpack_ctx_t *ctx) {
    (void)ctx; /* no-op: caller owns buffers */
}

static int type_matches(cfgpack_type_t expect, const cfgpack_value_t *v) {
    return (expect == v->type);
}

/**
 * @brief Validate a raw STR/FSTR value's pool reference before storing it.
 *
 * A caller-constructed value can carry an arbitrary offset; getters and
 * encoders hand out str_pool + offset, so it must be checked here.
 * Non-string types pass trivially.
 */
static cfgpack_err_t check_str_value(const cfgpack_ctx_t *ctx,
                                     const cfgpack_value_t *value) {
    size_t offset;
    size_t len;

    if (value->type == CFGPACK_TYPE_STR) {
        offset = value->v.str.offset;
        len = value->v.str.len;
        if (len > CFGPACK_STR_MAX) {
            return (CFGPACK_ERR_STR_TOO_LONG);
        }
    } else if (value->type == CFGPACK_TYPE_FSTR) {
        offset = value->v.fstr.offset;
        len = value->v.fstr.len;
        if (len > CFGPACK_FSTR_MAX) {
            return (CFGPACK_ERR_STR_TOO_LONG);
        }
    } else {
        return (CFGPACK_OK);
    }

    /* +1 for the NUL terminator the pool invariant guarantees */
    if (offset + len + 1 > ctx->str_pool_cap) {
        return (CFGPACK_ERR_BOUNDS);
    }
    return (CFGPACK_OK);
}

/**
 * @brief Validate a value against its schema entry and store it.
 *
 * Shared by cfgpack_set and cfgpack_set_by_name.  Rejects a type-tag
 * mismatch, an integer outside the entry's width (which pageout would
 * otherwise emit in a wider wire format that pagein must refuse), and a
 * raw string value whose pool reference is out of bounds.
 */
static cfgpack_err_t store_value(cfgpack_ctx_t *ctx,
                                 const cfgpack_entry_t *entry,
                                 const cfgpack_value_t *value) {
    cfgpack_err_t rc;
    size_t off;

    if (!type_matches(entry->type, value)) {
        return (CFGPACK_ERR_TYPE_MISMATCH);
    }
    if (!cfgpack_int_fits(entry->type, value)) {
        return (CFGPACK_ERR_BOUNDS);
    }
    rc = check_str_value(ctx, value);
    if (rc != CFGPACK_OK) {
        return (rc);
    }
    off = entry_offset(ctx->schema, entry);

    if (entry->type == CFGPACK_TYPE_STR || entry->type == CFGPACK_TYPE_FSTR) {
        /* A raw string value only references pool bytes.  Copy them into
         * this entry's own slot rather than storing the reference, which
         * could alias another entry's slot (e.g. a value obtained from
         * cfgpack_get() on a different entry). */
        size_t src_off = (entry->type == CFGPACK_TYPE_STR)
                             ? value->v.str.offset
                             : value->v.fstr.offset;
        size_t len = (entry->type == CFGPACK_TYPE_STR) ? value->v.str.len
                                                       : value->v.fstr.len;
        uint16_t pool_off;
        char *dst;

        if (entry->str_slot == CFGPACK_STR_SLOT_NONE ||
            (size_t)entry->str_slot >= ctx->str_offsets_count) {
            return (CFGPACK_ERR_BOUNDS);
        }
        pool_off = ctx->str_offsets[entry->str_slot];
        if ((size_t)pool_off + len + 1 > ctx->str_pool_cap) {
            return (CFGPACK_ERR_BOUNDS);
        }
        dst = ctx->str_pool + pool_off;
        memmove(dst, ctx->str_pool + src_off, len);
        dst[len] = '\0';

        ctx->values[off].type = entry->type;
        if (entry->type == CFGPACK_TYPE_STR) {
            ctx->values[off].v.str.offset = pool_off;
            ctx->values[off].v.str.len = (uint16_t)len;
        } else {
            ctx->values[off].v.fstr.offset = pool_off;
            ctx->values[off].v.fstr.len = (uint8_t)len;
        }
    } else {
        ctx->values[off] = *value;
    }
    cfgpack_presence_set(ctx, off);
    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_set(cfgpack_ctx_t *ctx,
                          uint16_t index,
                          const cfgpack_value_t *value) {
    const cfgpack_entry_t *entry;

    if (!ctx || !value) {
        return (CFGPACK_ERR_ARGS);
    }

    if (index == 0) {
        return (CFGPACK_ERR_RESERVED_INDEX);
    }
    entry = find_entry(ctx->schema, index);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    return (store_value(ctx, entry, value));
}

cfgpack_err_t cfgpack_get(const cfgpack_ctx_t *ctx,
                          uint16_t index,
                          cfgpack_value_t *out_value) {
    const cfgpack_entry_t *entry;
    size_t off;

    if (!ctx || !out_value) {
        return (CFGPACK_ERR_ARGS);
    }

    if (index == 0) {
        return (CFGPACK_ERR_RESERVED_INDEX);
    }
    entry = find_entry(ctx->schema, index);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    off = entry_offset(ctx->schema, entry);
    if (!cfgpack_presence_get(ctx, off)) {
        return (CFGPACK_ERR_MISSING);
    }
    *out_value = ctx->values[off];
    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_set_by_name(cfgpack_ctx_t *ctx,
                                  const char *name,
                                  const cfgpack_value_t *value) {
    const cfgpack_entry_t *entry;

    if (!ctx || !name || !value) {
        return (CFGPACK_ERR_ARGS);
    }

    entry = find_entry_by_name(ctx->schema, name);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    return (store_value(ctx, entry, value));
}

cfgpack_err_t cfgpack_get_by_name(const cfgpack_ctx_t *ctx,
                                  const char *name,
                                  cfgpack_value_t *out_value) {
    const cfgpack_entry_t *entry;
    size_t off;

    if (!ctx || !name || !out_value) {
        return (CFGPACK_ERR_ARGS);
    }

    entry = find_entry_by_name(ctx->schema, name);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    off = entry_offset(ctx->schema, entry);
    if (!cfgpack_presence_get(ctx, off)) {
        return (CFGPACK_ERR_MISSING);
    }
    *out_value = ctx->values[off];
    return (CFGPACK_OK);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * String Setter/Getter Implementations (use string pool)
 * ═══════════════════════════════════════════════════════════════════════════ */

cfgpack_err_t cfgpack_set_str(cfgpack_ctx_t *ctx,
                              uint16_t index,
                              const char *str) {
    const cfgpack_entry_t *entry;
    uint16_t pool_off;
    size_t off;
    size_t len;
    char *dst;

    if (!ctx || !str) {
        return (CFGPACK_ERR_ARGS);
    }

    if (index == 0) {
        return (CFGPACK_ERR_RESERVED_INDEX);
    }

    entry = find_entry(ctx->schema, index);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    if (entry->type != CFGPACK_TYPE_STR) {
        return (CFGPACK_ERR_TYPE_MISMATCH);
    }

    len = strlen(str);
    if (len > CFGPACK_STR_MAX) {
        return (CFGPACK_ERR_STR_TOO_LONG);
    }

    off = entry_offset(ctx->schema, entry);
    if (entry->str_slot == CFGPACK_STR_SLOT_NONE ||
        (size_t)entry->str_slot >= ctx->str_offsets_count) {
        return (CFGPACK_ERR_BOUNDS);
    }

    pool_off = ctx->str_offsets[entry->str_slot];
    if ((size_t)pool_off + len + 1 > ctx->str_pool_cap) {
        return (CFGPACK_ERR_BOUNDS);
    }
    dst = ctx->str_pool + pool_off;
    memcpy(dst, str, len);
    dst[len] = '\0';

    ctx->values[off].type = CFGPACK_TYPE_STR;
    ctx->values[off].v.str.offset = pool_off;
    ctx->values[off].v.str.len = (uint16_t)len;
    cfgpack_presence_set(ctx, off);

    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_set_fstr(cfgpack_ctx_t *ctx,
                               uint16_t index,
                               const char *str) {
    const cfgpack_entry_t *entry;
    uint16_t pool_off;
    size_t off;
    size_t len;
    char *dst;

    if (!ctx || !str) {
        return (CFGPACK_ERR_ARGS);
    }

    if (index == 0) {
        return (CFGPACK_ERR_RESERVED_INDEX);
    }

    entry = find_entry(ctx->schema, index);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    if (entry->type != CFGPACK_TYPE_FSTR) {
        return (CFGPACK_ERR_TYPE_MISMATCH);
    }

    len = strlen(str);
    if (len > CFGPACK_FSTR_MAX) {
        return (CFGPACK_ERR_STR_TOO_LONG);
    }

    off = entry_offset(ctx->schema, entry);
    if (entry->str_slot == CFGPACK_STR_SLOT_NONE ||
        (size_t)entry->str_slot >= ctx->str_offsets_count) {
        return (CFGPACK_ERR_BOUNDS);
    }

    pool_off = ctx->str_offsets[entry->str_slot];
    if ((size_t)pool_off + len + 1 > ctx->str_pool_cap) {
        return (CFGPACK_ERR_BOUNDS);
    }
    dst = ctx->str_pool + pool_off;
    memcpy(dst, str, len);
    dst[len] = '\0';

    ctx->values[off].type = CFGPACK_TYPE_FSTR;
    ctx->values[off].v.fstr.offset = pool_off;
    ctx->values[off].v.fstr.len = (uint8_t)len;
    cfgpack_presence_set(ctx, off);

    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_set_str_by_name(cfgpack_ctx_t *ctx,
                                      const char *name,
                                      const char *str) {
    const cfgpack_entry_t *entry;

    if (!ctx || !name) {
        return (CFGPACK_ERR_ARGS);
    }

    entry = find_entry_by_name(ctx->schema, name);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    return (cfgpack_set_str(ctx, entry->index, str));
}

cfgpack_err_t cfgpack_set_fstr_by_name(cfgpack_ctx_t *ctx,
                                       const char *name,
                                       const char *str) {
    const cfgpack_entry_t *entry;

    if (!ctx || !name) {
        return (CFGPACK_ERR_ARGS);
    }

    entry = find_entry_by_name(ctx->schema, name);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    return (cfgpack_set_fstr(ctx, entry->index, str));
}

cfgpack_err_t cfgpack_get_str(const cfgpack_ctx_t *ctx,
                              uint16_t index,
                              const char **out,
                              uint16_t *len) {
    const cfgpack_entry_t *entry;
    size_t off;

    if (!ctx || !out || !len) {
        return (CFGPACK_ERR_ARGS);
    }

    if (index == 0) {
        return (CFGPACK_ERR_RESERVED_INDEX);
    }

    entry = find_entry(ctx->schema, index);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    if (entry->type != CFGPACK_TYPE_STR) {
        return (CFGPACK_ERR_TYPE_MISMATCH);
    }

    off = entry_offset(ctx->schema, entry);
    if (!cfgpack_presence_get(ctx, off)) {
        return (CFGPACK_ERR_MISSING);
    }
    if (check_str_value(ctx, &ctx->values[off]) != CFGPACK_OK) {
        return (CFGPACK_ERR_BOUNDS);
    }

    *out = ctx->str_pool + ctx->values[off].v.str.offset;
    *len = ctx->values[off].v.str.len;
    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_get_fstr(const cfgpack_ctx_t *ctx,
                               uint16_t index,
                               const char **out,
                               uint8_t *len) {
    const cfgpack_entry_t *entry;
    size_t off;

    if (!ctx || !out || !len) {
        return (CFGPACK_ERR_ARGS);
    }

    if (index == 0) {
        return (CFGPACK_ERR_RESERVED_INDEX);
    }

    entry = find_entry(ctx->schema, index);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    if (entry->type != CFGPACK_TYPE_FSTR) {
        return (CFGPACK_ERR_TYPE_MISMATCH);
    }

    off = entry_offset(ctx->schema, entry);
    if (!cfgpack_presence_get(ctx, off)) {
        return (CFGPACK_ERR_MISSING);
    }
    if (check_str_value(ctx, &ctx->values[off]) != CFGPACK_OK) {
        return (CFGPACK_ERR_BOUNDS);
    }

    *out = ctx->str_pool + ctx->values[off].v.fstr.offset;
    *len = ctx->values[off].v.fstr.len;
    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_get_str_by_name(const cfgpack_ctx_t *ctx,
                                      const char *name,
                                      const char **out,
                                      uint16_t *len) {
    const cfgpack_entry_t *entry;

    if (!ctx || !name) {
        return (CFGPACK_ERR_ARGS);
    }

    entry = find_entry_by_name(ctx->schema, name);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    return (cfgpack_get_str(ctx, entry->index, out, len));
}

cfgpack_err_t cfgpack_get_fstr_by_name(const cfgpack_ctx_t *ctx,
                                       const char *name,
                                       const char **out,
                                       uint8_t *len) {
    const cfgpack_entry_t *entry;

    if (!ctx || !name) {
        return (CFGPACK_ERR_ARGS);
    }

    entry = find_entry_by_name(ctx->schema, name);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    return (cfgpack_get_fstr(ctx, entry->index, out, len));
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Utility Functions
 * ═══════════════════════════════════════════════════════════════════════════ */

uint32_t cfgpack_get_version(const cfgpack_ctx_t *ctx) {
    if (!ctx || !ctx->schema) {
        return (0);
    }
    return (ctx->schema->version);
}

size_t cfgpack_get_size(const cfgpack_ctx_t *ctx) {
    size_t count = 0;

    if (!ctx || !ctx->schema) {
        return (0);
    }
    for (size_t i = 0; i < ctx->schema->entry_count; ++i) {
        if (cfgpack_presence_get(ctx, i)) {
            count++;
        }
    }
    return (count);
}

#ifdef CFGPACK_HOSTED
  #include <stdio.h>

static void print_value(const cfgpack_ctx_t *ctx, size_t entry_off) {
    const cfgpack_value_t *v = &ctx->values[entry_off];
    switch (v->type) {
    case CFGPACK_TYPE_U8: printf("%u", (unsigned)v->v.u64); break;
    case CFGPACK_TYPE_U16: printf("%u", (unsigned)v->v.u64); break;
    case CFGPACK_TYPE_U32: printf("%u", (unsigned)v->v.u64); break;
    case CFGPACK_TYPE_U64: printf("%llu", (unsigned long long)v->v.u64); break;
    case CFGPACK_TYPE_I8: printf("%d", (int)v->v.i64); break;
    case CFGPACK_TYPE_I16: printf("%d", (int)v->v.i64); break;
    case CFGPACK_TYPE_I32: printf("%d", (int)v->v.i64); break;
    case CFGPACK_TYPE_I64: printf("%lld", (long long)v->v.i64); break;
    case CFGPACK_TYPE_F32: printf("%f", v->v.f32); break;
    case CFGPACK_TYPE_F64: printf("%lf", v->v.f64); break;
    case CFGPACK_TYPE_STR:
        printf("%.*s", v->v.str.len, ctx->str_pool + v->v.str.offset);
        break;
    case CFGPACK_TYPE_FSTR:
        printf("%.*s", v->v.fstr.len, ctx->str_pool + v->v.fstr.offset);
        break;
    }
}

cfgpack_err_t cfgpack_print(const cfgpack_ctx_t *ctx, uint16_t index) {
    const cfgpack_entry_t *entry;
    size_t off;

    if (!ctx) {
        return (CFGPACK_ERR_ARGS);
    }
    if (index == 0) {
        return (CFGPACK_ERR_RESERVED_INDEX);
    }
    entry = find_entry(ctx->schema, index);
    if (!entry) {
        return (CFGPACK_ERR_MISSING);
    }
    off = entry_offset(ctx->schema, entry);
    if (!cfgpack_presence_get(ctx, off)) {
        return (CFGPACK_ERR_MISSING);
    }
    printf("[%u] %s = ", entry->index, entry->name);
    print_value(ctx, off);
    printf("\n");
    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_print_all(const cfgpack_ctx_t *ctx) {
    if (!ctx) {
        return (CFGPACK_ERR_ARGS);
    }
    for (size_t i = 0; i < ctx->schema->entry_count; ++i) {
        const cfgpack_entry_t *e = &ctx->schema->entries[i];
        if (!cfgpack_presence_get(ctx, i)) {
            continue;
        }
        printf("[%u] %s = ", e->index, e->name);
        print_value(ctx, i);
        printf("\n");
    }
    return (CFGPACK_OK);
}

#else /* CFGPACK_EMBEDDED */

cfgpack_err_t cfgpack_print(const cfgpack_ctx_t *ctx, uint16_t index) {
    if (!ctx) {
        return (CFGPACK_ERR_ARGS);
    }
    if (index == 0) {
        return (CFGPACK_ERR_RESERVED_INDEX);
    }
    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_print_all(const cfgpack_ctx_t *ctx) {
    if (!ctx) {
        return (CFGPACK_ERR_ARGS);
    }
    return (CFGPACK_OK);
}

#endif /* CFGPACK_HOSTED */
