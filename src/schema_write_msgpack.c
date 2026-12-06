/**
 * @file schema_write_msgpack.c
 * @brief MessagePack binary schema writer (cfgpack_schema_write_msgpack).
 */

#include "cfgpack/api.h"
#include "cfgpack/error.h"
#include "cfgpack/msgpack.h"
#include "cfgpack/schema.h"
#include "cfgpack/value.h"

#include "schema_internal.h"

#include <string.h>

/**
 * @brief Encode a msgpack array header into a buffer.
 *
 * fixarray (0x90 | count) for count 0-15, array16 (0xdc + 2 bytes) for
 * count 16-65535.
 */
static cfgpack_err_t mp_encode_array_header(cfgpack_buf_t *buf,
                                            uint32_t count) {
    if (count <= 15) {
        uint8_t b = (uint8_t)(0x90 | count);
        return (cfgpack_buf_append(buf, &b, 1));
    }
    if (count <= 0xFFFF) {
        uint8_t hdr[3];
        hdr[0] = 0xdc;
        hdr[1] = (uint8_t)(count >> 8);
        hdr[2] = (uint8_t)(count & 0xFF);
        return (cfgpack_buf_append(buf, hdr, 3));
    }
    return (CFGPACK_ERR_ENCODE);
}

/**
 * @brief Encode one entry's default value (or nil) into @p buf.
 */
static void mp_write_entry_value(cfgpack_buf_t *buf,
                                 const cfgpack_ctx_t *ctx,
                                 const cfgpack_entry_t *e,
                                 const cfgpack_value_t *val) {
    uint8_t nil_byte = 0xC0;

    if (!e->has_default) {
        cfgpack_buf_append(buf, &nil_byte, 1);
        return;
    }
    switch (e->type) {
    case CFGPACK_TYPE_U8:
    case CFGPACK_TYPE_U16:
    case CFGPACK_TYPE_U32:
    case CFGPACK_TYPE_U64:
        cfgpack_msgpack_encode_uint64(buf, val->v.u64);
        break;
    case CFGPACK_TYPE_I8:
    case CFGPACK_TYPE_I16:
    case CFGPACK_TYPE_I32:
    case CFGPACK_TYPE_I64: cfgpack_msgpack_encode_int64(buf, val->v.i64); break;
    case CFGPACK_TYPE_F32: cfgpack_msgpack_encode_f32(buf, val->v.f32); break;
    case CFGPACK_TYPE_F64: cfgpack_msgpack_encode_f64(buf, val->v.f64); break;
    case CFGPACK_TYPE_STR:
        cfgpack_msgpack_encode_str(buf, ctx->str_pool + val->v.str.offset,
                                   val->v.str.len);
        break;
    case CFGPACK_TYPE_FSTR:
        cfgpack_msgpack_encode_str(buf, ctx->str_pool + val->v.fstr.offset,
                                   val->v.fstr.len);
        break;
    }
}

cfgpack_err_t cfgpack_schema_write_msgpack(const cfgpack_ctx_t *ctx,
                                           uint8_t *out,
                                           size_t out_cap,
                                           size_t *out_len,
                                           cfgpack_parse_error_t *err) {
    const cfgpack_schema_t *schema;
    cfgpack_buf_t buf;

    if (!ctx || (!out && out_cap > 0)) {
        return (CFGPACK_ERR_ARGS);
    }
    schema = ctx->schema;
    cfgpack_buf_init(&buf, out, out_cap);

    /* Overflow is not checked per call: cfgpack_buf_t keeps counting past
     * capacity, so one comparison at the end yields the required size. */

    /* map(3): name, version, entries */
    cfgpack_msgpack_encode_map_header(&buf, 3);
    cfgpack_msgpack_encode_uint64(&buf, MP_SCHEMA_KEY_NAME);
    cfgpack_msgpack_encode_str(&buf, schema->map_name,
                               strlen(schema->map_name));
    cfgpack_msgpack_encode_uint64(&buf, MP_SCHEMA_KEY_VERSION);
    cfgpack_msgpack_encode_uint64(&buf, schema->version);
    cfgpack_msgpack_encode_uint64(&buf, MP_SCHEMA_KEY_ENTRIES);
    /* entry_count <= CFGPACK_MAX_ENTRIES (checked by cfgpack_init), which
     * config.h caps below the array16 limit. */
    mp_encode_array_header(&buf, (uint32_t)schema->entry_count);

    for (size_t i = 0; i < schema->entry_count; ++i) {
        const cfgpack_entry_t *e = &schema->entries[i];

        /* map(4): index, name, type, value */
        cfgpack_msgpack_encode_map_header(&buf, 4);
        cfgpack_msgpack_encode_uint64(&buf, MP_ENTRY_KEY_INDEX);
        cfgpack_msgpack_encode_uint64(&buf, e->index);
        cfgpack_msgpack_encode_uint64(&buf, MP_ENTRY_KEY_NAME);
        cfgpack_msgpack_encode_str(&buf, e->name, strlen(e->name));
        cfgpack_msgpack_encode_uint64(&buf, MP_ENTRY_KEY_TYPE);
        cfgpack_msgpack_encode_uint64(&buf, (uint64_t)e->type);
        cfgpack_msgpack_encode_uint64(&buf, MP_ENTRY_KEY_VALUE);
        mp_write_entry_value(&buf, ctx, e, &ctx->values[i]);
    }

    if (out_len) {
        *out_len = buf.len;
    }
    if (buf.len > out_cap) {
        set_err(err, 0, CFGPACK_PARSE_BUFFER_TOO_SMALL);
        return (CFGPACK_ERR_ENCODE);
    }
    return (CFGPACK_OK);
}
