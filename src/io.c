#include "cfgpack/api.h"
#include "cfgpack/error.h"
#include "cfgpack/msgpack.h"
#include "cfgpack/schema.h"
#include "cfgpack/value.h"

#include "crc32.h"
#include "typecheck.h"

#include <string.h>

/**
 * @brief Encode a cfgpack value into msgpack format.
 * @param buf  Output buffer.
 * @param ctx  Context (for string pool access).
 * @param v    Value to encode.
 * @return CFGPACK_OK on success, CFGPACK_ERR_ENCODE on buffer overflow,
 *         CFGPACK_ERR_BOUNDS on pool corruption, CFGPACK_ERR_INVALID_TYPE on failure.
 */
static cfgpack_err_t encode_value(cfgpack_buf_t *buf,
                                  const cfgpack_ctx_t *ctx,
                                  const cfgpack_value_t *v) {
    /* All unsigned integer types are stored in v.u64 regardless of width (see
     * cfgpack_value_t in value.h).  encode_uint64 / encode_int64 already emit
     * the smallest msgpack encoding for the actual value, so no per-width
     * encoder is needed. */
    switch (v->type) {
    case CFGPACK_TYPE_U8: return cfgpack_msgpack_encode_uint64(buf, v->v.u64);
    case CFGPACK_TYPE_U16: return cfgpack_msgpack_encode_uint64(buf, v->v.u64);
    case CFGPACK_TYPE_U32: return cfgpack_msgpack_encode_uint64(buf, v->v.u64);
    case CFGPACK_TYPE_U64: return cfgpack_msgpack_encode_uint64(buf, v->v.u64);
    case CFGPACK_TYPE_I8: return cfgpack_msgpack_encode_int64(buf, v->v.i64);
    case CFGPACK_TYPE_I16: return cfgpack_msgpack_encode_int64(buf, v->v.i64);
    case CFGPACK_TYPE_I32: return cfgpack_msgpack_encode_int64(buf, v->v.i64);
    case CFGPACK_TYPE_I64: return cfgpack_msgpack_encode_int64(buf, v->v.i64);
    case CFGPACK_TYPE_F32: return cfgpack_msgpack_encode_f32(buf, v->v.f32);
    case CFGPACK_TYPE_F64: return cfgpack_msgpack_encode_f64(buf, v->v.f64);
    case CFGPACK_TYPE_STR: {
        const char *str;
        if ((size_t)v->v.str.offset + v->v.str.len > ctx->str_pool_cap) {
            return (CFGPACK_ERR_BOUNDS);
        }
        str = ctx->str_pool + v->v.str.offset;
        return (cfgpack_msgpack_encode_str(buf, str, v->v.str.len));
    }
    case CFGPACK_TYPE_FSTR: {
        const char *str;
        if ((size_t)v->v.fstr.offset + v->v.fstr.len > ctx->str_pool_cap) {
            return (CFGPACK_ERR_BOUNDS);
        }
        str = ctx->str_pool + v->v.fstr.offset;
        return (cfgpack_msgpack_encode_str(buf, str, v->v.fstr.len));
    }
    }
    return (CFGPACK_ERR_INVALID_TYPE);
}

/**
 * @brief Core pageout logic shared by cfgpack_pageout and cfgpack_pageout_measure.
 *
 * Encodes present values into the buffer.  Overflow errors from the msgpack
 * encoders are ignored — buf->len tracks the total needed size regardless.
 * Real errors (pool corruption, invalid type) are propagated.
 */
static cfgpack_err_t pageout_impl(const cfgpack_ctx_t *ctx,
                                  cfgpack_buf_t *buf) {
    size_t present_count = 0;
    cfgpack_err_t err;

    for (size_t i = 0; i < ctx->schema->entry_count; ++i) {
        if (cfgpack_presence_get(ctx, i)) {
            present_count++;
        }
    }

    /* Overflow (ERR_ENCODE) is tolerated everywhere below: the buffer keeps
     * counting so the caller learns the required size.  The pair count
     * cannot exceed what a map16 header holds: config.h caps
     * CFGPACK_MAX_ENTRIES well below 65535. */
    cfgpack_msgpack_encode_map_header(buf, (uint32_t)(present_count + 2));
    cfgpack_msgpack_encode_uint_key(buf, CFGPACK_INDEX_RESERVED_NAME);
    cfgpack_msgpack_encode_str(buf, ctx->schema->map_name,
                               strlen(ctx->schema->map_name));
    cfgpack_msgpack_encode_uint_key(buf, CFGPACK_KEY_SCHEMA_VERSION);
    cfgpack_msgpack_encode_uint64(buf, ctx->schema->version);

    for (size_t i = 0; i < ctx->schema->entry_count; ++i) {
        const cfgpack_entry_t *e = &ctx->schema->entries[i];
        if (!cfgpack_presence_get(ctx, i)) {
            continue;
        }
        cfgpack_msgpack_encode_uint_key(buf, e->index);
        err = encode_value(buf, ctx, &ctx->values[i]);
        if (err != CFGPACK_OK && err != CFGPACK_ERR_ENCODE) {
            return (err);
        }
    }

    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_pageout(const cfgpack_ctx_t *ctx,
                              uint8_t *out,
                              size_t out_cap,
                              size_t *out_len) {
    uint8_t crc_bytes[CFGPACK_CRC_SIZE];
    cfgpack_buf_t buf;
    cfgpack_err_t rc;
    uint32_t crc;

    if (!ctx || !out) {
        return (CFGPACK_ERR_ARGS);
    }

    cfgpack_buf_init(&buf, out, out_cap);
    rc = pageout_impl(ctx, &buf);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    /* On overflow buf.len exceeds out_cap (wbuf measure semantics) and only
     * out_cap bytes were actually written — report the needed size without
     * reading past the caller's buffer. */
    if (buf.len + CFGPACK_CRC_SIZE > out_cap) {
        if (out_len) {
            *out_len = buf.len + CFGPACK_CRC_SIZE;
        }
        return (CFGPACK_ERR_ENCODE);
    }

    crc = cfgpack_crc32c(out, buf.len);
    crc_bytes[0] = (uint8_t)(crc);
    crc_bytes[1] = (uint8_t)(crc >> 8);
    crc_bytes[2] = (uint8_t)(crc >> 16);
    crc_bytes[3] = (uint8_t)(crc >> 24);
    cfgpack_buf_append(&buf, crc_bytes, CFGPACK_CRC_SIZE);

    if (out_len) {
        *out_len = buf.len;
    }
    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_pageout_measure(const cfgpack_ctx_t *ctx,
                                      size_t *out_len) {
    cfgpack_buf_t buf;
    cfgpack_err_t rc;

    if (!ctx || !out_len) {
        return (CFGPACK_ERR_ARGS);
    }

    cfgpack_buf_init(&buf, NULL, 0);
    rc = pageout_impl(ctx, &buf);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    *out_len = buf.len + CFGPACK_CRC_SIZE;
    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_peek_name(const uint8_t *data,
                                size_t len,
                                char *out_name,
                                size_t out_cap) {
    uint32_t map_count;
    cfgpack_reader_t r;

    if (!data || len == 0 || !out_name || out_cap == 0) {
        return (CFGPACK_ERR_DECODE);
    }
    if (len < CFGPACK_CRC_SIZE) {
        return (CFGPACK_ERR_DECODE);
    }
    len -= CFGPACK_CRC_SIZE;

    cfgpack_reader_init(&r, data, len);
    if (cfgpack_msgpack_decode_map_header(&r, &map_count) != CFGPACK_OK) {
        return (CFGPACK_ERR_DECODE);
    }

    /* Scan map for key 0 (reserved schema name) */
    for (uint32_t i = 0; i < map_count; ++i) {
        uint64_t key;
        if (cfgpack_msgpack_decode_uint64(&r, &key) != CFGPACK_OK) {
            return (CFGPACK_ERR_DECODE);
        }

        if (key == CFGPACK_INDEX_RESERVED_NAME) {
            /* Found key 0, expect string value */
            const uint8_t *str_ptr;
            uint32_t str_len;
            if (cfgpack_msgpack_decode_str(&r, &str_ptr, &str_len) !=
                CFGPACK_OK) {
                return (CFGPACK_ERR_DECODE);
            }

            /* Check if name fits in output buffer (need space for null terminator) */
            if (str_len + 1 > out_cap) {
                return (CFGPACK_ERR_BOUNDS);
            }

            memcpy(out_name, str_ptr, str_len);
            out_name[str_len] = '\0';
            return (CFGPACK_OK);
        }

        /* Skip this value and continue searching */
        if (cfgpack_msgpack_skip_value(&r) != CFGPACK_OK) {
            return (CFGPACK_ERR_DECODE);
        }
    }

    /* Key 0 not found */
    return (CFGPACK_ERR_MISSING);
}

cfgpack_err_t cfgpack_peek_version(const uint8_t *data,
                                   size_t len,
                                   uint32_t *out_version) {
    uint32_t map_count;
    cfgpack_reader_t r;

    if (!out_version) {
        return (CFGPACK_ERR_ARGS);
    }
    if (!data || len < CFGPACK_CRC_SIZE) {
        return (CFGPACK_ERR_DECODE);
    }
    len -= CFGPACK_CRC_SIZE;

    cfgpack_reader_init(&r, data, len);
    if (cfgpack_msgpack_decode_map_header(&r, &map_count) != CFGPACK_OK) {
        return (CFGPACK_ERR_DECODE);
    }

    for (uint32_t i = 0; i < map_count; ++i) {
        uint64_t key;
        if (cfgpack_msgpack_decode_uint64(&r, &key) != CFGPACK_OK) {
            return (CFGPACK_ERR_DECODE);
        }

        if (key == CFGPACK_KEY_SCHEMA_VERSION) {
            uint64_t version;
            if (cfgpack_msgpack_decode_uint64(&r, &version) != CFGPACK_OK ||
                version > UINT32_MAX) {
                return (CFGPACK_ERR_DECODE);
            }
            *out_version = (uint32_t)version;
            return (CFGPACK_OK);
        }

        if (cfgpack_msgpack_skip_value(&r) != CFGPACK_OK) {
            return (CFGPACK_ERR_DECODE);
        }
    }

    /* Blob predates the version key */
    return (CFGPACK_ERR_MISSING);
}

/**
 * @brief Decode a msgpack value into a cfgpack value, writing strings to pool.
 * @param r          Reader state.
 * @param ctx        Context (for string pool access).
 * @param entry_off  Entry offset in schema (for string slot lookup).
 * @param type       Expected type to decode.
 * @param out        Output value structure.
 * @param commit     Non-zero to copy string bytes into the pool; zero to
 *                   validate only (length, slot and pool bounds) and leave
 *                   the pool untouched.
 * @return CFGPACK_OK on success, error code on failure.
 */
static cfgpack_err_t decode_value(cfgpack_reader_t *r,
                                  cfgpack_ctx_t *ctx,
                                  size_t entry_off,
                                  cfgpack_type_t type,
                                  cfgpack_value_t *out,
                                  int commit) {
    out->type = type;
    switch (type) {
    case CFGPACK_TYPE_U8:
    case CFGPACK_TYPE_U16:
    case CFGPACK_TYPE_U32:
    case CFGPACK_TYPE_U64: return cfgpack_msgpack_decode_uint64(r, &out->v.u64);
    case CFGPACK_TYPE_I8:
    case CFGPACK_TYPE_I16:
    case CFGPACK_TYPE_I32:
    case CFGPACK_TYPE_I64: return cfgpack_msgpack_decode_int64(r, &out->v.i64);
    case CFGPACK_TYPE_F32: return cfgpack_msgpack_decode_f32(r, &out->v.f32);
    case CFGPACK_TYPE_F64: return cfgpack_msgpack_decode_f64(r, &out->v.f64);
    case CFGPACK_TYPE_STR: {
        const uint8_t *ptr;
        uint16_t pool_off;
        uint32_t len;
        char *dst;
        uint8_t str_slot;

        if (cfgpack_msgpack_decode_str(r, &ptr, &len) != CFGPACK_OK) {
            return (CFGPACK_ERR_DECODE);
        }
        if (len > CFGPACK_STR_MAX) {
            return (CFGPACK_ERR_STR_TOO_LONG);
        }

        /* Get string slot and write to pool */
        str_slot = ctx->schema->entries[entry_off].str_slot;
        if (str_slot == CFGPACK_STR_SLOT_NONE ||
            (size_t)str_slot >= ctx->str_offsets_count) {
            return (CFGPACK_ERR_BOUNDS);
        }

        pool_off = ctx->str_offsets[str_slot];
        if ((size_t)pool_off + len + 1 > ctx->str_pool_cap) {
            return (CFGPACK_ERR_BOUNDS);
        }
        if (commit) {
            dst = ctx->str_pool + pool_off;
            memcpy(dst, ptr, len);
            dst[len] = '\0';
        }

        out->v.str.offset = pool_off;
        out->v.str.len = (uint16_t)len;
        return (CFGPACK_OK);
    }
    case CFGPACK_TYPE_FSTR: {
        const uint8_t *ptr;
        uint16_t pool_off;
        uint32_t len;
        char *dst;
        uint8_t str_slot;

        if (cfgpack_msgpack_decode_str(r, &ptr, &len) != CFGPACK_OK) {
            return (CFGPACK_ERR_DECODE);
        }
        if (len > CFGPACK_FSTR_MAX) {
            return (CFGPACK_ERR_STR_TOO_LONG);
        }

        /* Get string slot and write to pool */
        str_slot = ctx->schema->entries[entry_off].str_slot;
        if (str_slot == CFGPACK_STR_SLOT_NONE ||
            (size_t)str_slot >= ctx->str_offsets_count) {
            return (CFGPACK_ERR_BOUNDS);
        }

        pool_off = ctx->str_offsets[str_slot];
        if ((size_t)pool_off + len + 1 > ctx->str_pool_cap) {
            return (CFGPACK_ERR_BOUNDS);
        }
        if (commit) {
            dst = ctx->str_pool + pool_off;
            memcpy(dst, ptr, len);
            dst[len] = '\0';
        }

        out->v.fstr.offset = pool_off;
        out->v.fstr.len = (uint8_t)len;
        return (CFGPACK_OK);
    }
    }
    return (CFGPACK_ERR_INVALID_TYPE);
}

/**
 * @brief Type coercion lookup table indexed by [wire_type][schema_type].
 *
 * Encodes all permitted widening coercions (and exact matches) as a 12x12
 * boolean matrix.  Row = wire type, column = schema type.
 *
 * Rules:
 * - Exact match is always allowed (diagonal).
 * - Unsigned widening: u8->u16/u32/u64, u16->u32/u64, u32->u64.
 * - Unsigned to signed: u8->i8/i16/i32/i64, u16->i16/i32/i64,
 *   u32->i32/i64, u64->i64.  The value must also fit the signed width;
 *   decode_value_with_coercion checks that with cfgpack_int_fits().
 * - Signed widening: i8->i16/i32/i64, i16->i32/i64, i32->i64.
 * - Float widening: f32->f64.
 * - String widening: fstr->str.
 */
/* clang-format off */
static const uint8_t coerce_table[CFGPACK_TYPE_COUNT][CFGPACK_TYPE_COUNT] = {
    /*               U8 U16 U32 U64  I8 I16 I32 I64 F32 F64 STR FSTR */
    /* U8   */ {      1,  1,  1,  1,  1,  1,  1,  1,  0,  0,  0,  0 },
    /* U16  */ {      0,  1,  1,  1,  0,  1,  1,  1,  0,  0,  0,  0 },
    /* U32  */ {      0,  0,  1,  1,  0,  0,  1,  1,  0,  0,  0,  0 },
    /* U64  */ {      0,  0,  0,  1,  0,  0,  0,  1,  0,  0,  0,  0 },
    /* I8   */ {      0,  0,  0,  0,  1,  1,  1,  1,  0,  0,  0,  0 },
    /* I16  */ {      0,  0,  0,  0,  0,  1,  1,  1,  0,  0,  0,  0 },
    /* I32  */ {      0,  0,  0,  0,  0,  0,  1,  1,  0,  0,  0,  0 },
    /* I64  */ {      0,  0,  0,  0,  0,  0,  0,  1,  0,  0,  0,  0 },
    /* F32  */ {      0,  0,  0,  0,  0,  0,  0,  0,  1,  1,  0,  0 },
    /* F64  */ {      0,  0,  0,  0,  0,  0,  0,  0,  0,  1,  0,  0 },
    /* STR  */ {      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  1,  0 },
    /* FSTR */ {      0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  1,  1 },
};
/* clang-format on */

/**
 * @brief Check whether a wire type can be coerced to a schema type.
 *
 * @param wire_type   Type detected from msgpack wire format.
 * @param schema_type Type declared in schema.
 * @return 1 if coercion is allowed (or exact match), 0 otherwise.
 */
static int can_coerce_type(cfgpack_type_t wire_type,
                           cfgpack_type_t schema_type) {
    if ((unsigned)wire_type >= CFGPACK_TYPE_COUNT ||
        (unsigned)schema_type >= CFGPACK_TYPE_COUNT) {
        return (0);
    }
    return (coerce_table[wire_type][schema_type]);
}

/**
 * @brief Detect the type of the next msgpack value and decode it.
 *
 * Peeks at the format byte to determine the wire type, then decodes
 * the value accordingly. Supports type coercion during decode.
 *
 * @param r           Reader state.
 * @param ctx         Context (for string pool access).
 * @param entry_off   Entry offset in schema.
 * @param schema_type Expected schema type (for coercion check).
 * @param out         Output value structure.
 * @param commit      Passed to decode_value(); zero validates without
 *                    writing to the string pool.
 * @return CFGPACK_OK on success, CFGPACK_ERR_TYPE_MISMATCH if incompatible,
 *         CFGPACK_ERR_DECODE on parse error.
 */
static cfgpack_err_t decode_value_with_coercion(cfgpack_reader_t *r,
                                                cfgpack_ctx_t *ctx,
                                                size_t entry_off,
                                                cfgpack_type_t schema_type,
                                                cfgpack_value_t *out,
                                                int commit) {
    cfgpack_type_t wire_type;
    int wire_is_unsigned;
    int schema_is_signed;
    uint8_t b;

    if (r->pos >= r->len) {
        return (CFGPACK_ERR_DECODE);
    }

    b = r->data[r->pos];

    /* Detect wire type from format byte (don't consume yet) */
    if (b <= 0x7f) {
        /* Positive fixint: treat as smallest unsigned that fits */
        wire_type = CFGPACK_TYPE_U8;
    } else if (b >= 0xe0) {
        /* Negative fixint: treat as smallest signed that fits */
        wire_type = CFGPACK_TYPE_I8;
    } else if (b == 0xcc) {
        wire_type = CFGPACK_TYPE_U8;
    } else if (b == 0xcd) {
        wire_type = CFGPACK_TYPE_U16;
    } else if (b == 0xce) {
        wire_type = CFGPACK_TYPE_U32;
    } else if (b == 0xcf) {
        wire_type = CFGPACK_TYPE_U64;
    } else if (b == 0xd0) {
        wire_type = CFGPACK_TYPE_I8;
    } else if (b == 0xd1) {
        wire_type = CFGPACK_TYPE_I16;
    } else if (b == 0xd2) {
        wire_type = CFGPACK_TYPE_I32;
    } else if (b == 0xd3) {
        wire_type = CFGPACK_TYPE_I64;
    } else if (b == 0xca) {
        wire_type = CFGPACK_TYPE_F32;
    } else if (b == 0xcb) {
        wire_type = CFGPACK_TYPE_F64;
    } else if ((b & 0xe0) == 0xa0 || b == 0xd9 || b == 0xda) {
        /* String: peek at length to decide fstr vs str */
        /* For simplicity, we'll detect based on what we're coercing to */
        if (schema_type == CFGPACK_TYPE_FSTR ||
            schema_type == CFGPACK_TYPE_STR) {
            wire_type = schema_type; /* Match schema expectation for strings */
        } else {
            return (CFGPACK_ERR_TYPE_MISMATCH);
        }
    } else {
        return (CFGPACK_ERR_TYPE_MISMATCH);
    }

    /* Check if coercion is allowed */
    if (!can_coerce_type(wire_type, schema_type)) {
        return (CFGPACK_ERR_TYPE_MISMATCH);
    }

    /* If wire type matches schema type (or same decode family), decode directly */
    if (wire_type == schema_type) {
        return (decode_value(r, ctx, entry_off, schema_type, out, commit));
    }

    /*
     * Cross-type coercion.  Same-family widening (u8->u16, i8->i16, ...)
     * decodes directly with the schema type.  Two cases are handled
     * explicitly: unsigned wire -> signed schema, so that a value above the
     * signed width reports TYPE_MISMATCH rather than the decoder's generic
     * DECODE, and f32 wire -> f64 schema, which needs a float widening.
     */
    wire_is_unsigned = (wire_type == CFGPACK_TYPE_U8 ||
                        wire_type == CFGPACK_TYPE_U16 ||
                        wire_type == CFGPACK_TYPE_U32 ||
                        wire_type == CFGPACK_TYPE_U64);
    schema_is_signed = (schema_type == CFGPACK_TYPE_I8 ||
                        schema_type == CFGPACK_TYPE_I16 ||
                        schema_type == CFGPACK_TYPE_I32 ||
                        schema_type == CFGPACK_TYPE_I64);

    if (wire_is_unsigned && schema_is_signed) {
        /* Decode as uint64, then convert to int64 */
        cfgpack_value_t tmp;
        cfgpack_err_t err = decode_value(r, ctx, entry_off, wire_type, &tmp,
                                         commit);
        if (err != CFGPACK_OK) {
            return (err);
        }
        /* The value must fit the schema's signed width, not just int64_t:
         * u8 wire 200 into an i8 entry is a narrowing, not a widening. */
        if (tmp.v.u64 > (uint64_t)INT64_MAX) {
            return (CFGPACK_ERR_TYPE_MISMATCH);
        }
        out->type = schema_type;
        out->v.i64 = (int64_t)tmp.v.u64;
        if (!cfgpack_int_fits(schema_type, out)) {
            return (CFGPACK_ERR_TYPE_MISMATCH);
        }
        return (CFGPACK_OK);
    }

    if (wire_type == CFGPACK_TYPE_F32 && schema_type == CFGPACK_TYPE_F64) {
        /* Decode as f32, then widen to f64 */
        cfgpack_value_t tmp;
        cfgpack_err_t err = decode_value(r, ctx, entry_off, CFGPACK_TYPE_F32,
                                         &tmp, commit);
        if (err != CFGPACK_OK) {
            return (err);
        }
        out->type = CFGPACK_TYPE_F64;
        out->v.f64 = (double)tmp.v.f32;
        return (CFGPACK_OK);
    }

    /* All other allowed coercions (signed widening, unsigned widening,
     * fstr->str) work via decode_value with the schema type directly */
    return (decode_value(r, ctx, entry_off, schema_type, out, commit));
}

/**
 * @brief One walk over a CRC-verified msgpack map.
 *
 * In validate mode (@p commit == 0) every key is resolved and every value is
 * decoded into a stack temporary; string bytes are bounds-checked but not
 * copied, and the context is never written.  In commit mode the same walk
 * stores values, copies strings into the pool and sets presence bits.
 *
 * Running the validate pass first makes cfgpack_pagein_remap() all-or-nothing:
 * a blob that fails part-way through leaves the context exactly as it was.
 *
 * @param ctx         Context to validate against or load into.
 * @param data        Map bytes (CRC trailer already stripped).
 * @param len         Length of @p data.
 * @param remap       Optional remap table.
 * @param remap_count Number of entries in @p remap.
 * @param commit      Zero to validate only, non-zero to store.
 * @return CFGPACK_OK on success; CFGPACK_ERR_DECODE, CFGPACK_ERR_TYPE_MISMATCH,
 *         CFGPACK_ERR_STR_TOO_LONG or CFGPACK_ERR_BOUNDS on failure.
 */
static cfgpack_err_t pagein_pass(cfgpack_ctx_t *ctx,
                                 const uint8_t *data,
                                 size_t len,
                                 const cfgpack_remap_entry_t *remap,
                                 size_t remap_count,
                                 int commit) {
    uint32_t map_count = 0;
    cfgpack_reader_t r;

    cfgpack_reader_init(&r, data, len);
    if (cfgpack_msgpack_decode_map_header(&r, &map_count) != CFGPACK_OK) {
        return (CFGPACK_ERR_DECODE);
    }

    for (uint32_t i = 0; i < map_count; ++i) {
        const cfgpack_entry_t *entry;
        cfgpack_value_t scratch;
        cfgpack_value_t *dest;
        uint16_t target_index;
        cfgpack_err_t err;
        uint64_t key;
        size_t idx;

        if (cfgpack_msgpack_decode_uint64(&r, &key) != CFGPACK_OK) {
            return (CFGPACK_ERR_DECODE);
        }

        /* Skip reserved index 0 (schema name) */
        if (key == CFGPACK_INDEX_RESERVED_NAME) {
            if (cfgpack_msgpack_skip_value(&r) != CFGPACK_OK) {
                return (CFGPACK_ERR_DECODE);
            }
            continue;
        }

        /* Keys above the schema index range are not entries: this covers
         * CFGPACK_KEY_SCHEMA_VERSION and anything a future release adds.
         * Skip them like any other unknown key rather than letting the
         * uint16_t cast alias a valid index. */
        if (key > UINT16_MAX) {
            if (cfgpack_msgpack_skip_value(&r) != CFGPACK_OK) {
                return (CFGPACK_ERR_DECODE);
            }
            continue;
        }

        /* Apply remap if provided */
        target_index = (uint16_t)key;
        if (remap != NULL) {
            for (size_t ri = 0; ri < remap_count; ++ri) {
                if (remap[ri].old_index == (uint16_t)key) {
                    target_index = remap[ri].new_index;
                    break;
                }
                /* Another old entry moves into this index, so unless a
                 * later row maps this key too, it was removed: drop it
                 * (index 0 never matches a schema entry). */
                if (remap[ri].new_index == (uint16_t)key) {
                    target_index = CFGPACK_INDEX_RESERVED_NAME;
                }
            }
        }

        /* Find matching entry in schema */
        entry = NULL;
        idx = 0;
        for (size_t j = 0; j < ctx->schema->entry_count; ++j) {
            if (ctx->schema->entries[j].index == target_index) {
                entry = &ctx->schema->entries[j];
                idx = j;
                break;
            }
        }

        /* Unknown key: silently skip */
        if (!entry) {
            if (cfgpack_msgpack_skip_value(&r) != CFGPACK_OK) {
                return (CFGPACK_ERR_DECODE);
            }
            continue;
        }

        /* Decode value with type coercion support */
        dest = commit ? &ctx->values[idx] : &scratch;
        err = decode_value_with_coercion(&r, ctx, idx, entry->type, dest,
                                         commit);
        if (err != CFGPACK_OK) {
            return (err);
        }
        if (commit) {
            cfgpack_presence_set(ctx, idx);
        }
    }

    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_pagein_remap(cfgpack_ctx_t *ctx,
                                   const uint8_t *data,
                                   size_t len,
                                   const cfgpack_remap_entry_t *remap,
                                   size_t remap_count) {
    uint32_t stored_crc;
    uint32_t actual_crc;
    cfgpack_err_t err;

    if (!ctx) {
        return (CFGPACK_ERR_ARGS);
    }
    if (!data || len == 0) {
        return (CFGPACK_ERR_DECODE);
    }

    if (len < CFGPACK_CRC_SIZE) {
        return (CFGPACK_ERR_DECODE);
    }
    stored_crc = (uint32_t)data[len - 4] | ((uint32_t)data[len - 3] << 8) |
                 ((uint32_t)data[len - 2] << 16) |
                 ((uint32_t)data[len - 1] << 24);
    actual_crc = cfgpack_crc32c(data, len - CFGPACK_CRC_SIZE);
    if (stored_crc != actual_crc) {
        return (CFGPACK_ERR_CRC);
    }
    len -= CFGPACK_CRC_SIZE;

    /* Validate the whole blob before touching the context */
    err = pagein_pass(ctx, data, len, remap, remap_count, 0);
    if (err != CFGPACK_OK) {
        return (err);
    }

    memset(ctx->present, 0, sizeof(ctx->present));
    err = pagein_pass(ctx, data, len, remap, remap_count, 1);
    if (err != CFGPACK_OK) {
        /* Unreachable: the validate pass accepted this exact input */
        return (err);
    }

    /* Entries absent from the blob: an entry with a schema default keeps
     * whatever value it currently holds (the default, or the last value set)
     * and stays present; entries without a default become not-present. */
    for (size_t i = 0; i < ctx->schema->entry_count; ++i) {
        if (!cfgpack_presence_get(ctx, i) &&
            ctx->schema->entries[i].has_default) {
            cfgpack_presence_set(ctx, i);
        }
    }

    return (CFGPACK_OK);
}

cfgpack_err_t cfgpack_pagein_buf(cfgpack_ctx_t *ctx,
                                 const uint8_t *data,
                                 size_t len) {
    return (cfgpack_pagein_remap(ctx, data, len, NULL, 0));
}
