/**
 * @file schema_json.c
 * @brief JSON schema parser and measure (cfgpack_schema_parse_json,
 *        cfgpack_schema_measure_json).
 */

#include "cfgpack/error.h"
#include "cfgpack/schema.h"
#include "cfgpack/value.h"

#include "schema_internal.h"
#include "typecheck.h"

#include <errno.h>
#include <float.h>
#include <stdlib.h>
#include <string.h>

/* ─────────────────────────────────────────────────────────────────────────────
 * JSON tokenizer (buffer-based, no malloc)
 * ───────────────────────────────────────────────────────────────────────────── */

typedef struct {
    const char *data;
    size_t len;
    size_t pos;
    size_t line;
} json_parser_t;

static void json_skip_ws(json_parser_t *p) {
    while (p->pos < p->len) {
        char c = p->data[p->pos];
        if (c == '\n') {
            p->line++;
            p->pos++;
        } else if (c == ' ' || c == '\t' || c == '\r') {
            p->pos++;
        } else {
            break;
        }
    }
}

static char json_peek(json_parser_t *p) {
    json_skip_ws(p);
    return (p->pos < p->len) ? p->data[p->pos] : '\0';
}

static int json_expect(json_parser_t *p, char c) {
    json_skip_ws(p);
    if (p->pos < p->len && p->data[p->pos] == c) {
        p->pos++;
        return (1);
    }
    return (0);
}

/**
 * @brief Parse a JSON string literal into @p out (NUL-terminated).
 *
 * Accepts the single-character RFC 8259 escapes.  \u escapes are not
 * supported: schema names and defaults are ASCII, and the writer never
 * emits them.  Any other backslash sequence is an error.
 * @return 1 on success, 0 on malformed input or overflow.
 */
static int json_parse_string(json_parser_t *p,
                             char *out,
                             size_t out_cap,
                             size_t *out_len) {
    size_t len = 0;

    json_skip_ws(p);
    if (!json_expect(p, '"')) {
        return (0);
    }

    while (p->pos < p->len && p->data[p->pos] != '"') {
        char c = p->data[p->pos];

        if (len >= out_cap - 1) {
            return (0); /* overflow */
        }

        if (c != '\\') {
            if (c == '\n') {
                p->line++;
            }
            out[len++] = c;
            p->pos++;
            continue;
        }

        p->pos++; /* consume the backslash */
        if (p->pos >= p->len) {
            return (0);
        }
        c = p->data[p->pos++];
        switch (c) {
        case 'n': out[len++] = '\n'; break;
        case 't': out[len++] = '\t'; break;
        case 'r': out[len++] = '\r'; break;
        case 'b': out[len++] = '\b'; break;
        case 'f': out[len++] = '\f'; break;
        case '/': out[len++] = '/'; break;
        case '\\': out[len++] = '\\'; break;
        case '"': out[len++] = '"'; break;
        default: return (0); /* unknown or unsupported escape */
        }
    }

    if (!json_expect(p, '"')) {
        return (0);
    }
    out[len] = '\0';
    if (out_len) {
        *out_len = len;
    }
    return (1);
}

/**
 * @brief Decoded JSON number.
 *
 * Integers keep their full width: a non-negative integer is in @c u, a
 * negative one in @c i (with @c is_neg set).  Floats are in @c f.
 */
typedef struct {
    double f;
    uint64_t u;
    int64_t i;
    int is_float;
    int is_neg;
} json_number_t;

/**
 * @brief Scan one run of ASCII digits.
 * @return Number of digits consumed.
 */
static size_t json_scan_digits(json_parser_t *p) {
    size_t start = p->pos;
    while (p->pos < p->len && p->data[p->pos] >= '0' &&
           p->data[p->pos] <= '9') {
        p->pos++;
    }
    return (p->pos - start);
}

/**
 * @brief Parse a JSON number with the RFC 8259 grammar.
 *
 * Requires at least one digit in the integer part, after a decimal point,
 * and in an exponent.  Integers that do not fit their width and floats that
 * overflow to infinity are rejected; float underflow to a subnormal or zero
 * is accepted.
 * @return 1 on success, 0 on a malformed or out-of-range literal.
 */
static int json_parse_number(json_parser_t *p, json_number_t *n) {
    size_t num_len;
    size_t start;
    char buf[64];
    char *endp;

    json_skip_ws(p);
    start = p->pos;
    memset(n, 0, sizeof(*n));

    if (p->pos < p->len && p->data[p->pos] == '-') {
        n->is_neg = 1;
        p->pos++;
    }
    if (json_scan_digits(p) == 0) {
        return (0);
    }
    if (p->pos < p->len && p->data[p->pos] == '.') {
        n->is_float = 1;
        p->pos++;
        if (json_scan_digits(p) == 0) {
            return (0);
        }
    }
    if (p->pos < p->len && (p->data[p->pos] == 'e' || p->data[p->pos] == 'E')) {
        n->is_float = 1;
        p->pos++;
        if (p->pos < p->len &&
            (p->data[p->pos] == '+' || p->data[p->pos] == '-')) {
            p->pos++;
        }
        if (json_scan_digits(p) == 0) {
            return (0);
        }
    }

    num_len = p->pos - start;
    if (num_len >= sizeof(buf)) {
        return (0);
    }
    memcpy(buf, p->data + start, num_len);
    buf[num_len] = '\0';

    errno = 0;
    if (n->is_float) {
        n->f = strtod(buf, &endp);
        if (errno == ERANGE && (n->f > DBL_MAX || n->f < -DBL_MAX)) {
            return (0); /* overflow; underflow is fine */
        }
        n->is_neg = (n->f < 0.0);
    } else if (n->is_neg) {
        n->i = strtoll(buf, &endp, 10);
        if (errno == ERANGE) {
            return (0);
        }
    } else {
        n->u = strtoull(buf, &endp, 10);
        if (errno == ERANGE) {
            return (0);
        }
    }
    return (endp == buf + num_len);
}

static int json_match_literal(json_parser_t *p, const char *lit) {
    size_t lit_len = strlen(lit);

    json_skip_ws(p);
    if (p->pos + lit_len <= p->len &&
        memcmp(p->data + p->pos, lit, lit_len) == 0) {
        p->pos += lit_len;
        return (1);
    }
    return (0);
}

/**
 * @brief Step past the separator after one object member or array element.
 *
 * @param p      Parser.
 * @param closer '}' or ']'.
 * @return 1 if a comma was consumed and another element follows, 0 if the
 *         closer is next, -1 on a missing comma or a trailing comma.
 */
static int json_next_element(json_parser_t *p, char closer) {
    char c = json_peek(p);

    if (c == closer) {
        return (0);
    }
    if (c != ',') {
        return (-1);
    }
    p->pos++;
    return (json_peek(p) == closer) ? -1 : 1;
}

/* ─────────────────────────────────────────────────────────────────────────────
 * JSON Schema — sub-functions for parse_schema_json_impl
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Parse the "name" field from the top-level JSON object.
 */
static cfgpack_err_t json_parse_header_name(parse_ctx_t *ctx,
                                            json_parser_t *p) {
    if (ctx->measuring) {
        char name_buf[64];
        if (!json_parse_string(p, name_buf, sizeof(name_buf), NULL)) {
            set_err(ctx->err, p->line, CFGPACK_PARSE_INVALID_NAME);
            return (CFGPACK_ERR_PARSE);
        }
    } else {
        if (!json_parse_string(p, ctx->out_schema->map_name,
                               sizeof(ctx->out_schema->map_name), NULL)) {
            set_err(ctx->err, p->line, CFGPACK_PARSE_INVALID_NAME);
            return (CFGPACK_ERR_PARSE);
        }
    }
    return (CFGPACK_OK);
}

/**
 * @brief Parse the "version" field from the top-level JSON object.
 */
static cfgpack_err_t json_parse_header_version(parse_ctx_t *ctx,
                                               json_parser_t *p) {
    json_number_t n;

    if (!json_parse_number(p, &n) || n.is_float || n.is_neg) {
        set_err(ctx->err, p->line, CFGPACK_PARSE_INVALID_VERSION);
        return (CFGPACK_ERR_PARSE);
    }
    if (n.u > UINT32_MAX) {
        set_err(ctx->err, p->line, CFGPACK_PARSE_VERSION_OUT_OF_RANGE);
        return (CFGPACK_ERR_BOUNDS);
    }
    if (!ctx->measuring) {
        ctx->out_schema->version = (uint32_t)n.u;
    }
    return (CFGPACK_OK);
}

/**
 * @brief Temporary state for parsing one JSON entry's fields.
 */
typedef struct {
    json_number_t default_num;
    size_t default_str_len;
    int got_index;
    int got_ename;
    int got_type;
    int got_default;
    cfgpack_type_t entry_type;
    int default_is_null;
    int default_is_string;
    int default_is_number;
    char default_str[CFGPACK_STR_MAX + 1];
} json_entry_fields_t;

/**
 * @brief Parse the inner key-value pairs of one JSON entry object.
 *
 * Dispatches on entry keys: index, name, type, value.
 */
static cfgpack_err_t json_parse_entry_fields(parse_ctx_t *ctx,
                                             json_parser_t *p,
                                             cfgpack_entry_t *e,
                                             json_entry_fields_t *f) {
    int step;

    while (json_peek(p) != '}' && json_peek(p) != '\0') {
        size_t ekey_len;
        char ekey[32];

        if (!json_parse_string(p, ekey, sizeof(ekey), &ekey_len)) {
            set_err(ctx->err, p->line, CFGPACK_PARSE_EXPECTED_ENTRY_KEY);
            return (CFGPACK_ERR_PARSE);
        }
        if (!json_expect(p, ':')) {
            set_err(ctx->err, p->line, CFGPACK_PARSE_EXPECTED_COLON);
            return (CFGPACK_ERR_PARSE);
        }

        if (strcmp(ekey, "index") == 0) {
            json_number_t idx;
            if (!json_parse_number(p, &idx) || idx.is_float || idx.is_neg ||
                idx.u > 65535) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_INVALID_INDEX);
                return (CFGPACK_ERR_BOUNDS);
            }
            if (idx.u == 0) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_RESERVED_INDEX);
                return (CFGPACK_ERR_RESERVED_INDEX);
            }
            if (!ctx->measuring) {
                e->index = (uint16_t)idx.u;
            }
            f->got_index = 1;
        } else if (strcmp(ekey, "name") == 0) {
            char name_buf[32];
            if (!json_parse_string(p, name_buf, sizeof(name_buf), NULL)) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_INVALID_ENTRY_NAME);
                return (CFGPACK_ERR_PARSE);
            }
            if (name_too_long(name_buf)) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_NAME_TOO_LONG);
                return (CFGPACK_ERR_BOUNDS);
            }
            if (!ctx->measuring) {
                size_t name_len = strlen(name_buf);
                memcpy(e->name, name_buf, name_len + 1);
            }
            f->got_ename = 1;
        } else if (strcmp(ekey, "type") == 0) {
            char type_buf[16];
            cfgpack_err_t trc;
            if (!json_parse_string(p, type_buf, sizeof(type_buf), NULL)) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_INVALID_TYPE);
                return (CFGPACK_ERR_PARSE);
            }
            if (ctx->measuring) {
                trc = cfgpack_sp_parse_type(type_buf, &f->entry_type);
            } else {
                trc = cfgpack_sp_parse_type(type_buf, &e->type);
                f->entry_type = e->type;
            }
            if (trc != CFGPACK_OK) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_INVALID_TYPE);
                return (trc);
            }
            f->got_type = 1;
        } else if (strcmp(ekey, "value") == 0) {
            char c = json_peek(p);
            if (json_match_literal(p, "null")) {
                f->default_is_null = 1;
            } else if (c == '"') {
                if (!json_parse_string(p, f->default_str,
                                       sizeof(f->default_str),
                                       &f->default_str_len)) {
                    set_err(ctx->err, p->line,
                            CFGPACK_PARSE_INVALID_STRING_DEFAULT);
                    return (CFGPACK_ERR_PARSE);
                }
                /* Validate string length against type if known */
                if (ctx->measuring && f->got_type &&
                    f->entry_type == CFGPACK_TYPE_FSTR &&
                    f->default_str_len > CFGPACK_FSTR_MAX) {
                    set_err(ctx->err, p->line, CFGPACK_PARSE_FSTR_TOO_LONG);
                    return (CFGPACK_ERR_STR_TOO_LONG);
                }
                f->default_is_string = 1;
            } else {
                if (!json_parse_number(p, &f->default_num)) {
                    set_err(ctx->err, p->line, CFGPACK_PARSE_INVALID_DEFAULT);
                    return (CFGPACK_ERR_PARSE);
                }
                f->default_is_number = 1;
            }
            f->got_default = 1;
        } else {
            set_err(ctx->err, p->line, CFGPACK_PARSE_UNKNOWN_ENTRY_KEY);
            return (CFGPACK_ERR_PARSE);
        }

        step = json_next_element(p, '}');
        if (step < 0) {
            set_err(ctx->err, p->line, CFGPACK_PARSE_UNEXPECTED_TOKEN);
            return (CFGPACK_ERR_PARSE);
        }
        if (step == 0) {
            break;
        }
    }
    return (CFGPACK_OK);
}

/**
 * @brief Store numeric defaults and check duplicates after parsing one entry.
 *
 * String defaults are deferred to Phase 2.
 */
static cfgpack_err_t json_store_entry_defaults(parse_ctx_t *ctx,
                                               json_parser_t *p,
                                               cfgpack_entry_t *e,
                                               const json_entry_fields_t *f) {
    if (f->default_is_null) {
        e->has_default = 0;
        ctx->values[ctx->count].type = e->type;
    } else if (f->default_is_string) {
        if (e->type != CFGPACK_TYPE_STR && e->type != CFGPACK_TYPE_FSTR) {
            set_err(ctx->err, p->line, CFGPACK_PARSE_STRING_FOR_NUMERIC);
            return (CFGPACK_ERR_TYPE_MISMATCH);
        }
        e->has_default = 1;
        ctx->values[ctx->count].type = e->type;
        if (e->type == CFGPACK_TYPE_FSTR) {
            if (f->default_str_len > CFGPACK_FSTR_MAX) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_FSTR_TOO_LONG);
                return (CFGPACK_ERR_STR_TOO_LONG);
            }
        } else {
            if (f->default_str_len > CFGPACK_STR_MAX) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_STR_TOO_LONG);
                return (CFGPACK_ERR_STR_TOO_LONG);
            }
        }
    } else if (f->default_is_number) {
        /* Match the .map parser: integer types reject float literals and
         * enforce per-type ranges instead of storing a raw cast. */
        const json_number_t *n = &f->default_num;
        cfgpack_value_t *v = &ctx->values[ctx->count];

        if (e->type == CFGPACK_TYPE_STR || e->type == CFGPACK_TYPE_FSTR) {
            set_err(ctx->err, p->line, CFGPACK_PARSE_NUMERIC_FOR_STRING);
            return (CFGPACK_ERR_TYPE_MISMATCH);
        }
        e->has_default = 1;
        v->type = e->type;
        switch (e->type) {
        case CFGPACK_TYPE_U8:
        case CFGPACK_TYPE_U16:
        case CFGPACK_TYPE_U32:
        case CFGPACK_TYPE_U64:
            if (n->is_float) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_INVALID_DEFAULT);
                return (CFGPACK_ERR_PARSE);
            }
            if (n->is_neg) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_DEFAULT_OUT_OF_RANGE);
                return (CFGPACK_ERR_BOUNDS);
            }
            v->v.u64 = n->u;
            break;
        case CFGPACK_TYPE_I8:
        case CFGPACK_TYPE_I16:
        case CFGPACK_TYPE_I32:
        case CFGPACK_TYPE_I64:
            if (n->is_float) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_INVALID_DEFAULT);
                return (CFGPACK_ERR_PARSE);
            }
            if (!n->is_neg && n->u > (uint64_t)INT64_MAX) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_DEFAULT_OUT_OF_RANGE);
                return (CFGPACK_ERR_BOUNDS);
            }
            v->v.i64 = n->is_neg ? n->i : (int64_t)n->u;
            break;
        case CFGPACK_TYPE_F32:
            if (n->is_float && !double_fits_float(n->f)) {
                set_err(ctx->err, p->line, CFGPACK_PARSE_DEFAULT_OUT_OF_RANGE);
                return (CFGPACK_ERR_BOUNDS);
            }
            v->v.f32 = n->is_float ? (float)n->f
                       : n->is_neg ? (float)n->i
                                   : (float)n->u;
            break;
        case CFGPACK_TYPE_F64:
            v->v.f64 = n->is_float ? n->f
                       : n->is_neg ? (double)n->i
                                   : (double)n->u;
            break;
        default: break;
        }
        if (!cfgpack_int_fits(e->type, v)) {
            set_err(ctx->err, p->line, CFGPACK_PARSE_DEFAULT_OUT_OF_RANGE);
            return (CFGPACK_ERR_BOUNDS);
        }
    }

    /* Check for duplicates */
    if (cfgpack_sp_has_duplicate(ctx->entries, ctx->count, e->index, e->name)) {
        set_err(ctx->err, p->line, CFGPACK_PARSE_DUPLICATE);
        return (CFGPACK_ERR_DUPLICATE);
    }
    return (CFGPACK_OK);
}

/**
 * @brief Parse one complete JSON entry object (Phase 1).
 */
static cfgpack_err_t json_parse_one_entry(parse_ctx_t *ctx, json_parser_t *p) {
    cfgpack_entry_t *e = NULL;
    json_entry_fields_t f;
    cfgpack_entry_t dummy;
    cfgpack_err_t rc;

    if (!ctx->measuring && ctx->count >= ctx->max_entries) {
        set_err(ctx->err, p->line, CFGPACK_PARSE_TOO_MANY_ENTRIES);
        return (CFGPACK_ERR_BOUNDS);
    }

    if (!json_expect(p, '{')) {
        set_err(ctx->err, p->line, CFGPACK_PARSE_EXPECTED_LBRACE);
        return (CFGPACK_ERR_PARSE);
    }

    memset(&f, 0, sizeof(f));
    f.entry_type = CFGPACK_TYPE_U8;

    if (!ctx->measuring) {
        e = &ctx->entries[ctx->count];
        memset(e, 0, sizeof(*e));
    } else {
        memset(&dummy, 0, sizeof(dummy));
        e = &dummy;
    }

    rc = json_parse_entry_fields(ctx, p, e, &f);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    if (!json_expect(p, '}')) {
        set_err(ctx->err, p->line, CFGPACK_PARSE_EXPECTED_RBRACE);
        return (CFGPACK_ERR_PARSE);
    }

    if (!f.got_index || !f.got_ename || !f.got_type || !f.got_default) {
        set_err(ctx->err, p->line, CFGPACK_PARSE_MISSING_ENTRY_FIELD);
        return (CFGPACK_ERR_PARSE);
    }

    if (ctx->measuring) {
        if (f.entry_type == CFGPACK_TYPE_STR) {
            ctx->str_count++;
        } else if (f.entry_type == CFGPACK_TYPE_FSTR) {
            ctx->fstr_count++;
        }
    } else {
        if (e->index == 0) {
            set_err(ctx->err, p->line, CFGPACK_PARSE_RESERVED_INDEX);
            return (CFGPACK_ERR_RESERVED_INDEX);
        }
        rc = json_store_entry_defaults(ctx, p, e, &f);
        if (rc != CFGPACK_OK) {
            return (rc);
        }
    }

    ctx->count++;
    return (CFGPACK_OK);
}

/**
 * @brief Phase 2 of JSON parsing: re-parse to extract string/fstr defaults
 *        into the string pool at sorted positions.
 */
static void json_phase2(parse_ctx_t *ctx, const char *data, size_t data_len) {
    json_parser_t p2 = {data, data_len, 0, 1};
    json_parser_t *jp = &p2;

    if (!json_expect(jp, '{')) {
        return; /* should not happen */
    }

    while (json_peek(jp) != '}' && json_peek(jp) != '\0') {
        size_t key_len;
        char key[32];
        if (!json_parse_string(jp, key, sizeof(key), &key_len)) {
            break;
        }
        if (!json_expect(jp, ':')) {
            break;
        }

        if (strcmp(key, "entries") == 0) {
            if (!json_expect(jp, '[')) {
                break;
            }

            while (json_peek(jp) != ']' && json_peek(jp) != '\0') {
                char str_data[CFGPACK_STR_MAX + 1];
                int has_string_default;
                cfgpack_type_t entry_type;
                int entry_has_default;
                uint16_t entry_index;
                size_t str_len;

                if (!json_expect(jp, '{')) {
                    break;
                }

                entry_index = 0;
                entry_type = CFGPACK_TYPE_U8;
                has_string_default = 0;
                str_len = 0;
                entry_has_default = 0;

                while (json_peek(jp) != '}' && json_peek(jp) != '\0') {
                    size_t ekey_len;
                    char ekey[32];
                    if (!json_parse_string(jp, ekey, sizeof(ekey), &ekey_len)) {
                        break;
                    }
                    if (!json_expect(jp, ':')) {
                        break;
                    }

                    if (strcmp(ekey, "index") == 0) {
                        json_number_t idx;
                        json_parse_number(jp, &idx);
                        entry_index = (uint16_t)idx.u;
                    } else if (strcmp(ekey, "name") == 0) {
                        char tmp[32];
                        json_parse_string(jp, tmp, sizeof(tmp), NULL);
                    } else if (strcmp(ekey, "type") == 0) {
                        char type_buf[16];
                        json_parse_string(jp, type_buf, sizeof(type_buf), NULL);
                        cfgpack_sp_parse_type(type_buf, &entry_type);
                    } else if (strcmp(ekey, "value") == 0) {
                        char c = json_peek(jp);
                        if (json_match_literal(jp, "null")) {
                            /* no default */
                        } else if (c == '"') {
                            if (json_parse_string(jp, str_data,
                                                  sizeof(str_data), &str_len)) {
                                has_string_default = 1;
                                entry_has_default = 1;
                            }
                        } else {
                            json_number_t num;
                            json_parse_number(jp, &num);
                            entry_has_default = 1;
                        }
                    }
                    json_expect(jp, ',');
                }
                json_expect(jp, '}');

                /* Write string default to pool if applicable.  Phase 1
                 * already rejected oversized fstr defaults, but re-check
                 * independently: fat.v.fstr.data is only FSTR_MAX+1 bytes
                 * while str_data holds up to STR_MAX. */
                if (entry_type == CFGPACK_TYPE_FSTR &&
                    str_len > CFGPACK_FSTR_MAX) {
                    has_string_default = 0;
                }
                if (has_string_default && entry_has_default &&
                    (entry_type == CFGPACK_TYPE_STR ||
                     entry_type == CFGPACK_TYPE_FSTR)) {
                    int pos = cfgpack_sp_find_entry_pos(ctx->entries,
                                                        ctx->count,
                                                        entry_index);
                    if (pos >= 0) {
                        cfgpack_fat_value_t fat;
                        memset(&fat, 0, sizeof(fat));
                        fat.type = entry_type;
                        if (entry_type == CFGPACK_TYPE_FSTR) {
                            fat.v.fstr.len = (uint8_t)str_len;
                            memcpy(fat.v.fstr.data, str_data, str_len + 1);
                        } else {
                            fat.v.str.len = (uint16_t)str_len;
                            memcpy(fat.v.str.data, str_data, str_len + 1);
                        }
                        cfgpack_sp_fat_str_to_pool(&fat, (size_t)pos,
                                                   ctx->values, ctx->entries,
                                                   ctx->str_pool,
                                                   ctx->str_offsets);
                    }
                }

                json_expect(jp, ',');
            }
            json_expect(jp, ']');
        } else if (strcmp(key, "name") == 0) {
            char tmp[64];
            json_parse_string(jp, tmp, sizeof(tmp), NULL);
        } else if (strcmp(key, "version") == 0) {
            json_number_t num;
            json_parse_number(jp, &num);
        }
        json_expect(jp, ',');
    }
}

/* ─────────────────────────────────────────────────────────────────────────────
 * JSON Schema — orchestrator
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Internal implementation shared by cfgpack_schema_measure_json and
 *        cfgpack_schema_parse_json.
 *
 * When opts is non-NULL (parse mode): full two-phase parse with output.
 * When measure is non-NULL (measure mode): single-pass tally, no output.
 * Exactly one of opts/measure must be non-NULL.
 */
static cfgpack_err_t parse_schema_json_impl(const char *data,
                                            size_t data_len,
                                            const cfgpack_parse_opts_t *opts,
                                            cfgpack_schema_measure_t *measure,
                                            cfgpack_parse_error_t *err) {
    json_parser_t parser = {data, data_len, 0, 1};
    json_parser_t *p = &parser;
    int got_version = 0;
    int got_entries = 0;
    int got_name = 0;
    cfgpack_err_t rc;
    parse_ctx_t ctx;
    int step;

    rc = cfgpack_sp_ctx_init(&ctx, opts, measure, err);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    /* Expect top-level object */
    if (!json_expect(p, '{')) {
        set_err(err, p->line, CFGPACK_PARSE_EXPECTED_LBRACE);
        return (CFGPACK_ERR_PARSE);
    }

    /* Parse top-level keys: name, version, entries */
    while (json_peek(p) != '}' && json_peek(p) != '\0') {
        size_t key_len;
        char key[32];
        if (!json_parse_string(p, key, sizeof(key), &key_len)) {
            set_err(err, p->line, CFGPACK_PARSE_EXPECTED_KEY);
            return (CFGPACK_ERR_PARSE);
        }
        if (!json_expect(p, ':')) {
            set_err(err, p->line, CFGPACK_PARSE_EXPECTED_COLON);
            return (CFGPACK_ERR_PARSE);
        }

        if (strcmp(key, "name") == 0) {
            rc = json_parse_header_name(&ctx, p);
            if (rc != CFGPACK_OK) {
                return (rc);
            }
            got_name = 1;
        } else if (strcmp(key, "version") == 0) {
            rc = json_parse_header_version(&ctx, p);
            if (rc != CFGPACK_OK) {
                return (rc);
            }
            got_version = 1;
        } else if (strcmp(key, "entries") == 0) {
            if (!json_expect(p, '[')) {
                set_err(err, p->line, CFGPACK_PARSE_EXPECTED_LBRACKET);
                return (CFGPACK_ERR_PARSE);
            }

            while (json_peek(p) != ']' && json_peek(p) != '\0') {
                rc = json_parse_one_entry(&ctx, p);
                if (rc != CFGPACK_OK) {
                    return (rc);
                }
                step = json_next_element(p, ']');
                if (step < 0) {
                    set_err(err, p->line, CFGPACK_PARSE_UNEXPECTED_TOKEN);
                    return (CFGPACK_ERR_PARSE);
                }
                if (step == 0) {
                    break;
                }
            }

            if (!json_expect(p, ']')) {
                set_err(err, p->line, CFGPACK_PARSE_EXPECTED_RBRACKET);
                return (CFGPACK_ERR_PARSE);
            }
            got_entries = 1;
        } else {
            set_err(err, p->line, CFGPACK_PARSE_UNKNOWN_KEY);
            return (CFGPACK_ERR_PARSE);
        }

        step = json_next_element(p, '}');
        if (step < 0) {
            set_err(err, p->line, CFGPACK_PARSE_UNEXPECTED_TOKEN);
            return (CFGPACK_ERR_PARSE);
        }
        if (step == 0) {
            break;
        }
    }

    if (!json_expect(p, '}')) {
        set_err(err, p->line, CFGPACK_PARSE_EXPECTED_RBRACE);
        return (CFGPACK_ERR_PARSE);
    }

    /* Nothing but whitespace (or NUL padding) may follow the root object */
    json_skip_ws(p);
    while (p->pos < p->len && p->data[p->pos] == '\0') {
        p->pos++;
    }
    if (p->pos != p->len) {
        set_err(err, p->line, CFGPACK_PARSE_UNEXPECTED_TOKEN);
        return (CFGPACK_ERR_PARSE);
    }

    if (!got_name || !got_version || !got_entries) {
        set_err(err, p->line, CFGPACK_PARSE_MISSING_FIELD);
        return (CFGPACK_ERR_PARSE);
    }

    /* ── Measure mode: fill output and return ──────────────────────────── */
    if (ctx.measuring) {
        cfgpack_sp_fill_measure(&ctx, measure);
        return (CFGPACK_OK);
    }

    /* ── Parse mode: finalize and extract string defaults ──────────────── */
    rc = cfgpack_sp_finalize(opts, ctx.count);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    /* ── Phase 2: Re-parse JSON to extract string defaults ────────────── */
    json_phase2(&ctx, data, data_len);

    return (CFGPACK_OK);
}

/* ─────────────────────────────────────────────────────────────────────────────
 * JSON Schema — public wrappers
 * ───────────────────────────────────────────────────────────────────────────── */

cfgpack_err_t cfgpack_schema_measure_json(const char *data,
                                          size_t data_len,
                                          cfgpack_schema_measure_t *out,
                                          cfgpack_parse_error_t *err) {
    if (!data || !out) {
        return (CFGPACK_ERR_ARGS);
    }
    return (parse_schema_json_impl(data, data_len, NULL, out, err));
}

cfgpack_err_t cfgpack_schema_parse_json(const char *data,
                                        size_t data_len,
                                        const cfgpack_parse_opts_t *opts) {
    if (!opts || !data) {
        return (CFGPACK_ERR_ARGS);
    }
    return (parse_schema_json_impl(data, data_len, opts, NULL, opts->err));
}
