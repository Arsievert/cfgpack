/**
 * @file schema_write_json.c
 * @brief JSON schema writer (cfgpack_schema_write_json).
 */

#include "cfgpack/api.h"
#include "cfgpack/error.h"
#include "cfgpack/schema.h"
#include "cfgpack/value.h"

#include "schema_internal.h"
#include "wbuf.h"

#include <string.h>

static const char *type_to_str(cfgpack_type_t type) {
    switch (type) {
    case CFGPACK_TYPE_U8: return "u8";
    case CFGPACK_TYPE_U16: return "u16";
    case CFGPACK_TYPE_U32: return "u32";
    case CFGPACK_TYPE_U64: return "u64";
    case CFGPACK_TYPE_I8: return "i8";
    case CFGPACK_TYPE_I16: return "i16";
    case CFGPACK_TYPE_I32: return "i32";
    case CFGPACK_TYPE_I64: return "i64";
    case CFGPACK_TYPE_F32: return "f32";
    case CFGPACK_TYPE_F64: return "f64";
    case CFGPACK_TYPE_STR: return "str";
    case CFGPACK_TYPE_FSTR: return "fstr";
    }
    return ("unknown");
}

static void write_json_string_to_wbuf(wbuf_t *w, const char *str, size_t len) {
    wbuf_putc(w, '"');
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)str[i];
        switch (c) {
        case '"': wbuf_puts(w, "\\\""); break;
        case '\\': wbuf_puts(w, "\\\\"); break;
        case '\n': wbuf_puts(w, "\\n"); break;
        case '\r': wbuf_puts(w, "\\r"); break;
        case '\t': wbuf_puts(w, "\\t"); break;
        case '\b': wbuf_puts(w, "\\b"); break;
        case '\f': wbuf_puts(w, "\\f"); break;
        default: wbuf_putc(w, (char)c); break;
        }
    }
    wbuf_putc(w, '"');
}

static void write_json_value_to_wbuf(wbuf_t *w,
                                     const cfgpack_entry_t *entry,
                                     const cfgpack_value_t *val,
                                     const char *str_pool) {
    if (!entry->has_default) {
        wbuf_puts(w, "null");
        return;
    }

    switch (entry->type) {
    case CFGPACK_TYPE_U8:
    case CFGPACK_TYPE_U16:
    case CFGPACK_TYPE_U32:
    case CFGPACK_TYPE_U64: wbuf_put_uint(w, val->v.u64); break;
    case CFGPACK_TYPE_I8:
    case CFGPACK_TYPE_I16:
    case CFGPACK_TYPE_I32:
    case CFGPACK_TYPE_I64: wbuf_put_int(w, val->v.i64); break;
    /* NaN and infinity have no JSON form (x - x is 0 only for finite x) */
    case CFGPACK_TYPE_F32:
        if (val->v.f32 - val->v.f32 != 0) {
            wbuf_puts(w, "null");
        } else {
            wbuf_put_float(w, val->v.f32);
        }
        break;
    case CFGPACK_TYPE_F64:
        if (val->v.f64 - val->v.f64 != 0) {
            wbuf_puts(w, "null");
        } else {
            wbuf_put_double(w, val->v.f64);
        }
        break;
    case CFGPACK_TYPE_STR:
        write_json_string_to_wbuf(w, str_pool + val->v.str.offset,
                                  val->v.str.len);
        break;
    case CFGPACK_TYPE_FSTR:
        write_json_string_to_wbuf(w, str_pool + val->v.fstr.offset,
                                  val->v.fstr.len);
        break;
    }
}

cfgpack_err_t cfgpack_schema_write_json(const cfgpack_ctx_t *ctx,
                                        char *out,
                                        size_t out_cap,
                                        size_t *out_len,
                                        cfgpack_parse_error_t *err) {
    const cfgpack_schema_t *schema;
    wbuf_t w;

    if (!ctx || (!out && out_cap > 0)) {
        return (CFGPACK_ERR_ARGS);
    }
    schema = ctx->schema;
    wbuf_init(&w, out, out_cap);

    wbuf_puts(&w, "{\n");
    wbuf_puts(&w, "  \"name\": ");
    write_json_string_to_wbuf(&w, schema->map_name, strlen(schema->map_name));
    wbuf_puts(&w, ",\n");
    wbuf_puts(&w, "  \"version\": ");
    wbuf_put_uint(&w, schema->version);
    wbuf_puts(&w, ",\n");
    wbuf_puts(&w, "  \"entries\": [\n");

    for (size_t i = 0; i < schema->entry_count; ++i) {
        const cfgpack_entry_t *e = &schema->entries[i];
        wbuf_puts(&w, "    {\"index\": ");
        wbuf_put_uint(&w, e->index);
        wbuf_puts(&w, ", \"name\": ");
        write_json_string_to_wbuf(&w, e->name, strlen(e->name));
        wbuf_puts(&w, ", \"type\": \"");
        wbuf_puts(&w, type_to_str(e->type));
        wbuf_puts(&w, "\", \"value\": ");
        write_json_value_to_wbuf(&w, e, &ctx->values[i], ctx->str_pool);
        if (i + 1 < schema->entry_count) {
            wbuf_puts(&w, "},\n");
        } else {
            wbuf_puts(&w, "}\n");
        }
    }

    wbuf_puts(&w, "  ]\n");
    wbuf_puts(&w, "}\n");

    if (out_len) {
        *out_len = w.len;
    }

    if (w.len > out_cap) {
        set_err(err, 0, CFGPACK_PARSE_BUFFER_TOO_SMALL);
        return (CFGPACK_ERR_BOUNDS);
    }

    return (CFGPACK_OK);
}
