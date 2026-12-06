/**
 * @file schema_msgpack.c
 * @brief MessagePack binary schema parser and measure
 *        (cfgpack_schema_parse_msgpack, cfgpack_schema_measure_msgpack).
 */

#include "cfgpack/error.h"
#include "cfgpack/msgpack.h"
#include "cfgpack/schema.h"
#include "cfgpack/value.h"

#include "schema_internal.h"
#include "typecheck.h"

#include <string.h>

/**
 * @brief Decode a msgpack array header from the reader.
 */
static cfgpack_err_t mp_decode_array_header(cfgpack_reader_t *r,
                                            uint32_t *count) {
    uint8_t b;

    if (r->pos >= r->len) {
        return (CFGPACK_ERR_DECODE);
    }
    b = r->data[r->pos];
    if ((b & 0xF0) == 0x90) {
        *count = b & 0x0F;
        r->pos++;
        return (CFGPACK_OK);
    }
    if (b == 0xdc) {
        if (r->pos + 3 > r->len) {
            return (CFGPACK_ERR_DECODE);
        }
        r->pos++;
        *count = ((uint32_t)r->data[r->pos] << 8) |
                 (uint32_t)r->data[r->pos + 1];
        r->pos += 2;
        return (CFGPACK_OK);
    }
    if (b == 0xdd) {
        if (r->pos + 5 > r->len) {
            return (CFGPACK_ERR_DECODE);
        }
        r->pos++;
        *count = ((uint32_t)r->data[r->pos] << 24) |
                 ((uint32_t)r->data[r->pos + 1] << 16) |
                 ((uint32_t)r->data[r->pos + 2] << 8) |
                 (uint32_t)r->data[r->pos + 3];
        r->pos += 4;
        return (CFGPACK_OK);
    }
    return (CFGPACK_ERR_DECODE);
}

/* ─────────────────────────────────────────────────────────────────────────────
 * MessagePack Schema — sub-functions for parse_schema_msgpack_impl
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Parse the "name" field from msgpack (top-level key 0).
 *
 * In measure mode the value is skipped.  In parse mode it is decoded into
 * ctx->out_schema->map_name.
 */
static cfgpack_err_t mp_parse_header_name(parse_ctx_t *ctx,
                                          cfgpack_reader_t *r) {
    cfgpack_err_t rc;

    if (ctx->measuring) {
        rc = cfgpack_msgpack_skip_value(r);
        if (rc != CFGPACK_OK) {
            set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_TOP_LEVEL);
            return (CFGPACK_ERR_DECODE);
        }
    } else {
        const uint8_t *nptr;
        uint32_t nlen;

        rc = cfgpack_msgpack_decode_str(r, &nptr, &nlen);
        if (rc != CFGPACK_OK) {
            set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_NAME);
            return (CFGPACK_ERR_DECODE);
        }
        if (nlen >= sizeof(ctx->out_schema->map_name)) {
            set_err(ctx->err, 0, CFGPACK_PARSE_NAME_TOO_LONG);
            return (CFGPACK_ERR_BOUNDS);
        }
        memcpy(ctx->out_schema->map_name, nptr, nlen);
        ctx->out_schema->map_name[nlen] = '\0';
    }
    return (CFGPACK_OK);
}

/**
 * @brief Parse the "version" field from msgpack (top-level key 1).
 *
 * In measure mode the value is skipped.  In parse mode it is decoded into
 * ctx->out_schema->version.
 */
static cfgpack_err_t mp_parse_header_version(parse_ctx_t *ctx,
                                             cfgpack_reader_t *r) {
    cfgpack_err_t rc;

    if (ctx->measuring) {
        rc = cfgpack_msgpack_skip_value(r);
        if (rc != CFGPACK_OK) {
            set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_TOP_LEVEL);
            return (CFGPACK_ERR_DECODE);
        }
    } else {
        uint64_t ver;

        rc = cfgpack_msgpack_decode_uint64(r, &ver);
        if (rc != CFGPACK_OK) {
            set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_VERSION);
            return (CFGPACK_ERR_DECODE);
        }
        if (ver > UINT32_MAX) {
            set_err(ctx->err, 0, CFGPACK_PARSE_VERSION_OUT_OF_RANGE);
            return (CFGPACK_ERR_BOUNDS);
        }
        ctx->out_schema->version = (uint32_t)ver;
    }
    return (CFGPACK_OK);
}

/**
 * @brief Parse one entry from the entries array during Phase 1.
 *
 * Decodes entry fields (index, name, type, value) and validates them.
 * In measure mode only the type is tracked (for str/fstr counting).
 * In parse mode the entry is populated and checked for duplicates.
 * The default value is skipped — Phase 2 will re-decode it.
 *
 * Increments ctx->count on success.
 */
static cfgpack_err_t mp_parse_one_entry(parse_ctx_t *ctx, cfgpack_reader_t *r) {
    cfgpack_type_t entry_type = CFGPACK_TYPE_U8;
    cfgpack_entry_t *e = NULL;
    int default_is_nil = 0;
    int got_default = 0;
    int got_ename = 0;
    int got_type = 0;
    cfgpack_err_t rc;
    int got_idx = 0;
    uint32_t ecount;

    if (!ctx->measuring && ctx->count >= ctx->max_entries) {
        set_err(ctx->err, 0, CFGPACK_PARSE_TOO_MANY_ENTRIES);
        return (CFGPACK_ERR_BOUNDS);
    }

    rc = cfgpack_msgpack_decode_map_header(r, &ecount);
    if (rc != CFGPACK_OK) {
        set_err(ctx->err, 0, CFGPACK_PARSE_EXPECTED_ENTRY_MAP);
        return (CFGPACK_ERR_DECODE);
    }

    if (!ctx->measuring) {
        e = &ctx->entries[ctx->count];
        memset(e, 0, sizeof(*e));
    }

    for (uint32_t ek = 0; ek < ecount; ++ek) {
        uint64_t ekey;

        rc = cfgpack_msgpack_decode_uint64(r, &ekey);
        if (rc != CFGPACK_OK) {
            set_err(ctx->err, 0, CFGPACK_PARSE_EXPECTED_ENTRY_KEY);
            return (CFGPACK_ERR_DECODE);
        }

        if (ekey == MP_ENTRY_KEY_INDEX) {
            uint64_t idx;

            rc = cfgpack_msgpack_decode_uint64(r, &idx);
            if (rc != CFGPACK_OK) {
                set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_INDEX);
                return (CFGPACK_ERR_DECODE);
            }
            if (idx == 0) {
                set_err(ctx->err, 0, CFGPACK_PARSE_RESERVED_INDEX);
                return (CFGPACK_ERR_RESERVED_INDEX);
            }
            if (idx > 65535) {
                set_err(ctx->err, 0, CFGPACK_PARSE_INDEX_OUT_OF_RANGE);
                return (CFGPACK_ERR_BOUNDS);
            }
            if (!ctx->measuring) {
                e->index = (uint16_t)idx;
            }
            got_idx = 1;
        } else if (ekey == MP_ENTRY_KEY_NAME) {
            const uint8_t *nptr;
            uint32_t nlen;

            rc = cfgpack_msgpack_decode_str(r, &nptr, &nlen);
            if (rc != CFGPACK_OK) {
                set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_ENTRY_NAME);
                return (CFGPACK_ERR_DECODE);
            }
            if (nlen > 5 || nlen == 0) {
                set_err(ctx->err, 0, CFGPACK_PARSE_NAME_TOO_LONG);
                return (CFGPACK_ERR_BOUNDS);
            }
            if (!ctx->measuring) {
                memcpy(e->name, nptr, nlen);
                e->name[nlen] = '\0';
            }
            got_ename = 1;
        } else if (ekey == MP_ENTRY_KEY_TYPE) {
            uint64_t type_val;

            rc = cfgpack_msgpack_decode_uint64(r, &type_val);
            if (rc != CFGPACK_OK) {
                set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_TYPE);
                return (CFGPACK_ERR_DECODE);
            }
            if (type_val >= CFGPACK_TYPE_COUNT) {
                set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_TYPE);
                return (CFGPACK_ERR_INVALID_TYPE);
            }
            entry_type = (cfgpack_type_t)type_val;
            if (!ctx->measuring) {
                e->type = entry_type;
            }
            got_type = 1;
        } else if (ekey == MP_ENTRY_KEY_VALUE) {
            if (!ctx->measuring) {
                if (r->pos < r->len && r->data[r->pos] == 0xC0) {
                    r->pos++;
                    default_is_nil = 1;
                } else {
                    rc = cfgpack_msgpack_skip_value(r);
                    if (rc != CFGPACK_OK) {
                        set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_DEFAULT);
                        return (CFGPACK_ERR_DECODE);
                    }
                }
            } else {
                rc = cfgpack_msgpack_skip_value(r);
                if (rc != CFGPACK_OK) {
                    set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_DEFAULT);
                    return (CFGPACK_ERR_DECODE);
                }
            }
            got_default = 1;
        } else {
            rc = cfgpack_msgpack_skip_value(r);
            if (rc != CFGPACK_OK) {
                set_err(ctx->err, 0, CFGPACK_PARSE_INVALID_VALUE);
                return (CFGPACK_ERR_DECODE);
            }
        }
    }

    if (ctx->measuring) {
        if (got_type) {
            if (entry_type == CFGPACK_TYPE_STR) {
                ctx->str_count++;
            } else if (entry_type == CFGPACK_TYPE_FSTR) {
                ctx->fstr_count++;
            }
        }
    } else {
        if (!got_idx || !got_ename || !got_type || !got_default) {
            set_err(ctx->err, 0, CFGPACK_PARSE_MISSING_ENTRY_FIELD);
            return (CFGPACK_ERR_DECODE);
        }
        if (default_is_nil) {
            e->has_default = 0;
        } else {
            e->has_default = 1;
        }
        ctx->values[ctx->count].type = e->type;

        if (cfgpack_sp_has_duplicate(ctx->entries, ctx->count, e->index,
                                     e->name)) {
            set_err(ctx->err, 0, CFGPACK_PARSE_DUPLICATE);
            return (CFGPACK_ERR_DUPLICATE);
        }
    }

    ctx->count++;
    return (CFGPACK_OK);
}

/**
 * @brief Temporary state for one entry during Phase 2 default decoding.
 */
typedef struct {
    uint16_t entry_index;
    cfgpack_type_t entry_type;
    int entry_has_default;
    int has_string_default;
    const uint8_t
        *str_ptr; /* raw string default, typed once all keys are read */
    uint32_t str_len;
    uint64_t def_u64;
    int64_t def_i64;
    float def_f32;
    double def_f64;
    int def_is_uint;
    int def_is_int;
    int def_is_f32;
    int def_is_f64;
} mp_p2_entry_t;

/**
 * @brief Initialise Phase 2 per-entry temporaries to zero/defaults.
 */
static void mp_p2_entry_init(mp_p2_entry_t *p2) {
    p2->entry_index = 0;
    p2->entry_type = CFGPACK_TYPE_U8;
    p2->entry_has_default = 0;
    p2->has_string_default = 0;
    p2->str_ptr = NULL;
    p2->str_len = 0;
    p2->def_u64 = 0;
    p2->def_i64 = 0;
    p2->def_f32 = 0;
    p2->def_f64 = 0;
    p2->def_is_uint = 0;
    p2->def_is_int = 0;
    p2->def_is_f32 = 0;
    p2->def_is_f64 = 0;
}

/**
 * @brief Decode the default value for one entry during Phase 2.
 *
 * Reads the wire-format byte and dispatches to the appropriate msgpack
 * decoder (f32, f64, int64, str, or uint64).  Updates p2->def_is_*
 * and p2->has_string_default flags accordingly.
 *
 * Returns CFGPACK_OK on success (including nil / no-default).
 */
static cfgpack_err_t mp_phase2_decode_value(cfgpack_reader_t *rp,
                                            mp_p2_entry_t *p2,
                                            cfgpack_parse_error_t *err) {
    cfgpack_err_t rc;
    uint8_t vb;

    if (rp->pos < rp->len && rp->data[rp->pos] == 0xC0) {
        rp->pos++;
        return CFGPACK_OK; /* nil — no default */
    }
    if (rp->pos >= rp->len) {
        set_err(err, 0, CFGPACK_PARSE_TRUNCATED_DEFAULT);
        return (CFGPACK_ERR_DECODE);
    }

    p2->entry_has_default = 1;
    vb = rp->data[rp->pos];

    if (vb == 0xCA) {
        rc = cfgpack_msgpack_decode_f32(rp, &p2->def_f32);
        if (rc != CFGPACK_OK) {
            set_err(err, 0, CFGPACK_PARSE_PHASE2_DECODE);
            return (CFGPACK_ERR_DECODE);
        }
        p2->def_is_f32 = 1;
    } else if (vb == 0xCB) {
        rc = cfgpack_msgpack_decode_f64(rp, &p2->def_f64);
        if (rc != CFGPACK_OK) {
            set_err(err, 0, CFGPACK_PARSE_PHASE2_DECODE);
            return (CFGPACK_ERR_DECODE);
        }
        p2->def_is_f64 = 1;
    } else if ((vb & 0xE0) == 0xE0 || vb == 0xD0 || vb == 0xD1 || vb == 0xD2 ||
               vb == 0xD3) {
        rc = cfgpack_msgpack_decode_int64(rp, &p2->def_i64);
        if (rc != CFGPACK_OK) {
            set_err(err, 0, CFGPACK_PARSE_PHASE2_DECODE);
            return (CFGPACK_ERR_DECODE);
        }
        p2->def_is_int = 1;
    } else if ((vb & 0xE0) == 0xA0 || vb == 0xD9 || vb == 0xDA || vb == 0xDB) {
        /* The entry's type key may come later (or again), so only record
         * the raw string here; it is sized and copied once the type is final. */
        rc = cfgpack_msgpack_decode_str(rp, &p2->str_ptr, &p2->str_len);
        if (rc != CFGPACK_OK) {
            set_err(err, 0, CFGPACK_PARSE_PHASE2_DECODE);
            return (CFGPACK_ERR_DECODE);
        }
        p2->has_string_default = 1;
    } else {
        rc = cfgpack_msgpack_decode_uint64(rp, &p2->def_u64);
        if (rc != CFGPACK_OK) {
            set_err(err, 0, CFGPACK_PARSE_PHASE2_DECODE);
            return (CFGPACK_ERR_DECODE);
        }
        p2->def_is_uint = 1;
    }
    return (CFGPACK_OK);
}

/**
 * @brief Convert a decoded numeric default to the entry's declared type.
 *
 * The wire format of a msgpack default says nothing about the schema type,
 * so every combination is checked here: integer types reject float wire
 * values, every integer type enforces its own range, and float types accept
 * any numeric wire format but write only their own union member.
 *
 * @param out Value slot for the entry (type is set here).
 * @param p2  Decoded Phase 2 temporaries.
 * @param err Optional error info.
 * @return CFGPACK_OK; CFGPACK_ERR_TYPE_MISMATCH for a float wire value on an
 *         integer entry; CFGPACK_ERR_BOUNDS if the value does not fit.
 */
static cfgpack_err_t mp_store_numeric_default(cfgpack_value_t *out,
                                              const mp_p2_entry_t *p2,
                                              cfgpack_parse_error_t *err) {
    int is_float = p2->def_is_f32 || p2->def_is_f64;
    cfgpack_type_t type = p2->entry_type;

    out->type = type;
    switch (type) {
    case CFGPACK_TYPE_U8:
    case CFGPACK_TYPE_U16:
    case CFGPACK_TYPE_U32:
    case CFGPACK_TYPE_U64:
        if (is_float) {
            set_err(err, 0, CFGPACK_PARSE_FLOAT_FOR_INT);
            return (CFGPACK_ERR_TYPE_MISMATCH);
        }
        if (p2->def_is_int) {
            if (p2->def_i64 < 0) {
                set_err(err, 0, CFGPACK_PARSE_DEFAULT_OUT_OF_RANGE);
                return (CFGPACK_ERR_BOUNDS);
            }
            out->v.u64 = (uint64_t)p2->def_i64;
        } else {
            out->v.u64 = p2->def_u64;
        }
        break;
    case CFGPACK_TYPE_I8:
    case CFGPACK_TYPE_I16:
    case CFGPACK_TYPE_I32:
    case CFGPACK_TYPE_I64:
        if (is_float) {
            set_err(err, 0, CFGPACK_PARSE_FLOAT_FOR_INT);
            return (CFGPACK_ERR_TYPE_MISMATCH);
        }
        if (p2->def_is_uint) {
            if (p2->def_u64 > (uint64_t)INT64_MAX) {
                set_err(err, 0, CFGPACK_PARSE_DEFAULT_OUT_OF_RANGE);
                return (CFGPACK_ERR_BOUNDS);
            }
            out->v.i64 = (int64_t)p2->def_u64;
        } else {
            out->v.i64 = p2->def_i64;
        }
        break;
    case CFGPACK_TYPE_F32:
        if (p2->def_is_f32) {
            out->v.f32 = p2->def_f32;
        } else if (p2->def_is_f64) {
            if (!double_fits_float(p2->def_f64)) {
                set_err(err, 0, CFGPACK_PARSE_DEFAULT_OUT_OF_RANGE);
                return (CFGPACK_ERR_BOUNDS);
            }
            out->v.f32 = (float)p2->def_f64;
        } else if (p2->def_is_uint) {
            out->v.f32 = (float)p2->def_u64;
        } else {
            out->v.f32 = (float)p2->def_i64;
        }
        return (CFGPACK_OK);
    case CFGPACK_TYPE_F64:
        if (p2->def_is_f64) {
            out->v.f64 = p2->def_f64;
        } else if (p2->def_is_f32) {
            out->v.f64 = (double)p2->def_f32;
        } else if (p2->def_is_uint) {
            out->v.f64 = (double)p2->def_u64;
        } else {
            out->v.f64 = (double)p2->def_i64;
        }
        return (CFGPACK_OK);
    default:
        set_err(err, 0, CFGPACK_PARSE_NUMERIC_FOR_STRING);
        return (CFGPACK_ERR_TYPE_MISMATCH);
    }

    if (!cfgpack_int_fits(type, out)) {
        set_err(err, 0, CFGPACK_PARSE_DEFAULT_OUT_OF_RANGE);
        return (CFGPACK_ERR_BOUNDS);
    }
    return (CFGPACK_OK);
}

/**
 * @brief Validate type/value compatibility and store the decoded default.
 *
 * Checks that string-typed entries get string defaults and numeric-typed
 * entries get numeric defaults.  Stores the value into ctx->values at
 * the sorted position, using cfgpack_sp_fat_str_to_pool for string types.
 */
static cfgpack_err_t mp_phase2_validate_and_store(parse_ctx_t *ctx,
                                                  const mp_p2_entry_t *p2,
                                                  int pos) {
    int type_is_str = (p2->entry_type == CFGPACK_TYPE_STR ||
                       p2->entry_type == CFGPACK_TYPE_FSTR);
    int val_is_str = p2->has_string_default;
    int val_is_num = (p2->def_is_uint || p2->def_is_int || p2->def_is_f32 ||
                      p2->def_is_f64);

    if (type_is_str && val_is_num) {
        set_err(ctx->err, 0, CFGPACK_PARSE_NUMERIC_FOR_STRING);
        return (CFGPACK_ERR_TYPE_MISMATCH);
    }
    if (!type_is_str && val_is_str) {
        set_err(ctx->err, 0, CFGPACK_PARSE_STRING_FOR_NUMERIC);
        return (CFGPACK_ERR_TYPE_MISMATCH);
    }

    /* If no recognized value format was decoded, skip storing. */
    if (!val_is_str && !val_is_num) {
        return (CFGPACK_OK);
    }

    ctx->entries[pos].has_default = 1;

    if (p2->has_string_default && type_is_str) {
        cfgpack_fat_value_t fat;

        fat.type = p2->entry_type;
        if (p2->entry_type == CFGPACK_TYPE_FSTR) {
            if (p2->str_len > CFGPACK_FSTR_MAX) {
                set_err(ctx->err, 0, CFGPACK_PARSE_FSTR_TOO_LONG);
                return (CFGPACK_ERR_STR_TOO_LONG);
            }
            fat.v.fstr.len = (uint8_t)p2->str_len;
            memcpy(fat.v.fstr.data, p2->str_ptr, p2->str_len);
        } else {
            if (p2->str_len > CFGPACK_STR_MAX) {
                set_err(ctx->err, 0, CFGPACK_PARSE_STR_TOO_LONG);
                return (CFGPACK_ERR_STR_TOO_LONG);
            }
            fat.v.str.len = (uint16_t)p2->str_len;
            memcpy(fat.v.str.data, p2->str_ptr, p2->str_len);
        }
        cfgpack_sp_fat_str_to_pool(&fat, (size_t)pos, ctx->values, ctx->entries,
                                   ctx->str_pool, ctx->str_offsets);
        return (CFGPACK_OK);
    }

    return (mp_store_numeric_default(&ctx->values[pos], p2, ctx->err));
}

/**
 * @brief Decode one entry's key-value fields during Phase 2.
 *
 * Iterates over the entry map keys, extracting index, type, and default
 * value into p2.  Name and unknown keys are skipped.
 */
static cfgpack_err_t mp_phase2_decode_entry_fields(cfgpack_reader_t *rp,
                                                   mp_p2_entry_t *p2,
                                                   uint32_t ecount,
                                                   cfgpack_parse_error_t *err) {
    cfgpack_err_t rc;

    for (uint32_t ek = 0; ek < ecount; ++ek) {
        uint64_t ekey;

        rc = cfgpack_msgpack_decode_uint64(rp, &ekey);
        if (rc != CFGPACK_OK) {
            set_err(err, 0, CFGPACK_PARSE_PHASE2_DECODE);
            return (CFGPACK_ERR_DECODE);
        }

        if (ekey == MP_ENTRY_KEY_INDEX) {
            uint64_t idx;

            rc = cfgpack_msgpack_decode_uint64(rp, &idx);
            if (rc != CFGPACK_OK) {
                set_err(err, 0, CFGPACK_PARSE_PHASE2_DECODE);
                return (CFGPACK_ERR_DECODE);
            }
            p2->entry_index = (uint16_t)idx;
        } else if (ekey == MP_ENTRY_KEY_NAME) {
            const uint8_t *np;
            uint32_t nl;

            rc = cfgpack_msgpack_decode_str(rp, &np, &nl);
            if (rc != CFGPACK_OK) {
                set_err(err, 0, CFGPACK_PARSE_PHASE2_DECODE);
                return (CFGPACK_ERR_DECODE);
            }
        } else if (ekey == MP_ENTRY_KEY_TYPE) {
            uint64_t type_val;

            rc = cfgpack_msgpack_decode_uint64(rp, &type_val);
            if (rc != CFGPACK_OK) {
                set_err(err, 0, CFGPACK_PARSE_PHASE2_DECODE);
                return (CFGPACK_ERR_DECODE);
            }
            if (type_val < CFGPACK_TYPE_COUNT) {
                p2->entry_type = (cfgpack_type_t)type_val;
            }
        } else if (ekey == MP_ENTRY_KEY_VALUE) {
            rc = mp_phase2_decode_value(rp, p2, err);
            if (rc != CFGPACK_OK) {
                return (rc);
            }
        } else {
            rc = cfgpack_msgpack_skip_value(rp);
            if (rc != CFGPACK_OK) {
                set_err(err, 0, CFGPACK_PARSE_PHASE2_DECODE);
                return (CFGPACK_ERR_DECODE);
            }
        }
    }
    return (CFGPACK_OK);
}

/**
 * @brief Phase 2: re-decode msgpack to extract default values.
 *
 * After cfgpack_sp_finalize has sorted entries, this re-reads the original
 * data to decode all default values and store them at their sorted
 * positions.  Handles numeric, string, and fstr defaults.
 */
static cfgpack_err_t mp_phase2(parse_ctx_t *ctx,
                               const uint8_t *data,
                               size_t data_len) {
    cfgpack_reader_t *rp;
    cfgpack_reader_t r2;
    cfgpack_err_t rc;
    uint32_t top2;

    cfgpack_reader_init(&r2, data, data_len);
    rp = &r2;

    rc = cfgpack_msgpack_decode_map_header(rp, &top2);
    if (rc != CFGPACK_OK) {
        set_err(ctx->err, 0, CFGPACK_PARSE_PHASE2_DECODE);
        return (CFGPACK_ERR_DECODE);
    }

    for (uint32_t ti = 0; ti < top2; ++ti) {
        uint64_t tkey;

        rc = cfgpack_msgpack_decode_uint64(rp, &tkey);
        if (rc != CFGPACK_OK) {
            set_err(ctx->err, 0, CFGPACK_PARSE_PHASE2_DECODE);
            return (CFGPACK_ERR_DECODE);
        }

        if (tkey == MP_SCHEMA_KEY_ENTRIES) {
            uint32_t arr_count;

            rc = mp_decode_array_header(rp, &arr_count);
            if (rc != CFGPACK_OK) {
                set_err(ctx->err, 0, CFGPACK_PARSE_PHASE2_DECODE);
                return (CFGPACK_ERR_DECODE);
            }

            for (uint32_t ei = 0; ei < arr_count; ++ei) {
                mp_p2_entry_t p2;
                uint32_t ecount;
                int pos;

                rc = cfgpack_msgpack_decode_map_header(rp, &ecount);
                if (rc != CFGPACK_OK) {
                    set_err(ctx->err, 0, CFGPACK_PARSE_PHASE2_DECODE);
                    return (CFGPACK_ERR_DECODE);
                }

                mp_p2_entry_init(&p2);

                rc = mp_phase2_decode_entry_fields(rp, &p2, ecount, ctx->err);
                if (rc != CFGPACK_OK) {
                    return (rc);
                }

                pos = cfgpack_sp_find_entry_pos(ctx->entries, ctx->count,
                                                p2.entry_index);
                if (pos < 0 || !p2.entry_has_default) {
                    continue;
                }

                rc = mp_phase2_validate_and_store(ctx, &p2, pos);
                if (rc != CFGPACK_OK) {
                    return (rc);
                }
            }
        } else {
            rc = cfgpack_msgpack_skip_value(rp);
            if (rc != CFGPACK_OK) {
                set_err(ctx->err, 0, CFGPACK_PARSE_PHASE2_DECODE);
                return (CFGPACK_ERR_DECODE);
            }
        }
    }

    return (CFGPACK_OK);
}

/* ─────────────────────────────────────────────────────────────────────────────
 * MessagePack Schema — shared implementation for measure and parse
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Internal implementation shared by cfgpack_schema_measure_msgpack and
 *        cfgpack_schema_parse_msgpack.
 *
 * When opts is non-NULL (parse mode): full two-phase parse with output.
 * When measure is non-NULL (measure mode): single-pass tally, no output.
 * Exactly one of opts/measure must be non-NULL.
 */
static cfgpack_err_t parse_schema_msgpack_impl(
    const uint8_t *data,
    size_t data_len,
    const cfgpack_parse_opts_t *opts,
    cfgpack_schema_measure_t *measure,
    cfgpack_parse_error_t *err) {
    cfgpack_reader_t reader;
    cfgpack_reader_t *r;
    int got_version = 0;
    int got_entries = 0;
    uint32_t top_count;
    int got_name = 0;
    cfgpack_err_t rc;
    parse_ctx_t ctx;

    rc = cfgpack_sp_ctx_init(&ctx, opts, measure, err);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    cfgpack_reader_init(&reader, data, data_len);
    r = &reader;

    /* Top-level map */
    rc = cfgpack_msgpack_decode_map_header(r, &top_count);
    if (rc != CFGPACK_OK) {
        set_err(err, 0, CFGPACK_PARSE_EXPECTED_TOP_LEVEL_MAP);
        return (CFGPACK_ERR_DECODE);
    }

    /* ── Phase 1: Decode/measure entries ───────────────────────────────── */
    for (uint32_t ti = 0; ti < top_count; ++ti) {
        uint64_t tkey;

        rc = cfgpack_msgpack_decode_uint64(r, &tkey);
        if (rc != CFGPACK_OK) {
            set_err(err, 0, CFGPACK_PARSE_EXPECTED_UINT_KEY);
            return (CFGPACK_ERR_DECODE);
        }

        if (tkey == MP_SCHEMA_KEY_NAME) {
            rc = mp_parse_header_name(&ctx, r);
            if (rc != CFGPACK_OK) {
                return (rc);
            }
            got_name = 1;
        } else if (tkey == MP_SCHEMA_KEY_VERSION) {
            rc = mp_parse_header_version(&ctx, r);
            if (rc != CFGPACK_OK) {
                return (rc);
            }
            got_version = 1;
        } else if (tkey == MP_SCHEMA_KEY_ENTRIES) {
            uint32_t arr_count;

            rc = mp_decode_array_header(r, &arr_count);
            if (rc != CFGPACK_OK) {
                set_err(err, 0, CFGPACK_PARSE_EXPECTED_ENTRIES_ARRAY);
                return (CFGPACK_ERR_DECODE);
            }

            for (uint32_t ei = 0; ei < arr_count; ++ei) {
                rc = mp_parse_one_entry(&ctx, r);
                if (rc != CFGPACK_OK) {
                    return (rc);
                }
            }
            got_entries = 1;
        } else {
            rc = cfgpack_msgpack_skip_value(r);
            if (rc != CFGPACK_OK) {
                set_err(err, 0, CFGPACK_PARSE_INVALID_TOP_LEVEL);
                return (CFGPACK_ERR_DECODE);
            }
        }
    }

    if (!got_entries) {
        set_err(err, 0, CFGPACK_PARSE_MISSING_FIELD);
        return (CFGPACK_ERR_DECODE);
    }

    /* ── Measure mode: fill output and return ──────────────────────────── */
    if (ctx.measuring) {
        cfgpack_sp_fill_measure(&ctx, measure);
        return (CFGPACK_OK);
    }

    /* ── Parse mode: check required fields, finalize, Phase 2 ──────────── */
    if (!got_name || !got_version) {
        set_err(err, 0, CFGPACK_PARSE_MISSING_FIELD);
        return (CFGPACK_ERR_DECODE);
    }

    rc = cfgpack_sp_finalize(opts, ctx.count);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    return (mp_phase2(&ctx, data, data_len));
}

/* ─────────────────────────────────────────────────────────────────────────────
 * MessagePack Schema — public wrappers
 * ───────────────────────────────────────────────────────────────────────────── */

cfgpack_err_t cfgpack_schema_measure_msgpack(const uint8_t *data,
                                             size_t data_len,
                                             cfgpack_schema_measure_t *out,
                                             cfgpack_parse_error_t *err) {
    if (!data || !out) {
        return (CFGPACK_ERR_ARGS);
    }
    return (parse_schema_msgpack_impl(data, data_len, NULL, out, err));
}

cfgpack_err_t cfgpack_schema_parse_msgpack(const uint8_t *data,
                                           size_t data_len,
                                           const cfgpack_parse_opts_t *opts) {
    if (!opts || !data) {
        return (CFGPACK_ERR_ARGS);
    }
    return (parse_schema_msgpack_impl(data, data_len, opts, NULL, opts->err));
}
