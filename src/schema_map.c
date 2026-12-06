/**
 * @file schema_map.c
 * @brief .map text schema parser and measure (cfgpack_parse_schema,
 *        cfgpack_schema_measure).
 */

#include "cfgpack/error.h"
#include "cfgpack/schema.h"
#include "cfgpack/value.h"

#include "schema_internal.h"
#include "tokens.h"

#include <errno.h>
#include <float.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINE_LEN 256

/* ─────────────────────────────────────────────────────────────────────────────
 * Line Iterator - reads lines from buffer without modifying it
 * ───────────────────────────────────────────────────────────────────────────── */

typedef struct {
    const char *data;
    size_t len;
    size_t pos;
} line_iter_t;

static void line_iter_init(line_iter_t *it, const char *data, size_t len) {
    it->data = data;
    it->len = len;
    it->pos = 0;
}

/* Returns pointer to line start, sets *line_len, advances pos.
 * Returns NULL when no more lines. Line does NOT include newline. */
static const char *line_iter_next(line_iter_t *it, size_t *line_len) {
    const char *start;
    size_t remaining;
    size_t i = 0;

    if (it->pos >= it->len) {
        return (NULL);
    }

    start = it->data + it->pos;
    remaining = it->len - it->pos;

    /* Find end of line (newline or end of buffer) */
    while (i < remaining && start[i] != '\n' && start[i] != '\r') {
        i++;
    }

    *line_len = i;

    /* Advance past the line and any newline characters */
    it->pos += i;
    if (it->pos < it->len && it->data[it->pos] == '\r') {
        it->pos++;
    }
    if (it->pos < it->len && it->data[it->pos] == '\n') {
        it->pos++;
    }

    return (start);
}

/* ─────────────────────────────────────────────────────────────────────────────
 * Default value parsing
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Check if a character is whitespace.
 */
static int is_space(unsigned char c) {
    return (c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' ||
            c == '\r');
}

/**
 * @brief Check if a line is blank or a comment.
 */
static int is_blank_or_comment_n(const char *line, size_t len) {
    size_t i = 0;
    while (i < len && is_space((unsigned char)line[i])) {
        i++;
    }
    return (i >= len || line[i] == '#');
}

/**
 * @brief Skip whitespace and return pointer to next non-space character.
 */
static const char *skip_space(const char *p) {
    while (*p && is_space((unsigned char)*p)) {
        p++;
    }
    return (p);
}

/**
 * @brief Parse a quoted string default value into a fat value.
 */
static cfgpack_err_t parse_quoted_string(const char *p,
                                         cfgpack_fat_value_t *out,
                                         cfgpack_type_t type,
                                         const char **endp) {
    size_t max_len = (type == CFGPACK_TYPE_FSTR) ? CFGPACK_FSTR_MAX
                                                 : CFGPACK_STR_MAX;
    char *dst = (type == CFGPACK_TYPE_FSTR) ? out->v.fstr.data
                                            : out->v.str.data;
    size_t len = 0;

    if (*p != '"') {
        return (CFGPACK_ERR_PARSE);
    }
    p++; /* skip opening quote */

    while (*p && *p != '"') {
        if (len >= max_len) {
            return (CFGPACK_ERR_STR_TOO_LONG);
        }
        if (*p == '\\' && *(p + 1)) {
            p++;
            switch (*p) {
            case 'n': dst[len++] = '\n'; break;
            case 't': dst[len++] = '\t'; break;
            case 'r': dst[len++] = '\r'; break;
            case '\\': dst[len++] = '\\'; break;
            case '"': dst[len++] = '"'; break;
            default: dst[len++] = *p; break;
            }
        } else {
            dst[len++] = *p;
        }
        p++;
    }

    if (*p != '"') {
        return (CFGPACK_ERR_PARSE); /* unterminated string */
    }
    p++; /* skip closing quote */

    dst[len] = '\0';
    out->type = type;
    if (type == CFGPACK_TYPE_FSTR) {
        out->v.fstr.len = (uint8_t)len;
    } else {
        out->v.str.len = (uint16_t)len;
    }

    if (endp) {
        *endp = p;
    }
    return (CFGPACK_OK);
}

/**
 * @brief Pick the strto*ll base for a .map integer literal.
 *
 * Decimal, or hexadecimal with an explicit 0x/0X prefix.  Base 0 is not
 * used because it reads a leading zero as octal, which JSON does not, so
 * the same literal would mean different things in the two formats.
 */
static int int_literal_base(const char *tok) {
    if (tok[0] == '-' || tok[0] == '+') {
        tok++;
    }
    return (tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) ? 16 : 10;
}

/**
 * @brief Parse an unsigned integer default value.
 */
static cfgpack_err_t parse_uint(const char *tok,
                                cfgpack_fat_value_t *out,
                                cfgpack_type_t type) {
    char *endp = NULL;
    uint64_t max_val;
    uint64_t val;

    /* strtoull silently wraps negative literals ("-1" -> ULLONG_MAX) */
    if (tok[0] == '-') {
        return (CFGPACK_ERR_BOUNDS);
    }

    errno = 0;
    val = strtoull(tok, &endp, int_literal_base(tok));
    if (tok[0] == '\0' || (endp && *endp != '\0') || errno == ERANGE) {
        return (CFGPACK_ERR_PARSE);
    }

    switch (type) {
    case CFGPACK_TYPE_U8: max_val = 0xFFULL; break;
    case CFGPACK_TYPE_U16: max_val = 0xFFFFULL; break;
    case CFGPACK_TYPE_U32: max_val = 0xFFFFFFFFULL; break;
    case CFGPACK_TYPE_U64: max_val = 0xFFFFFFFFFFFFFFFFULL; break;
    default: return CFGPACK_ERR_INVALID_TYPE;
    }

    if (val > max_val) {
        return (CFGPACK_ERR_BOUNDS);
    }

    out->type = type;
    out->v.u64 = val;
    return (CFGPACK_OK);
}

/**
 * @brief Parse a signed integer default value.
 */
static cfgpack_err_t parse_int(const char *tok,
                               cfgpack_fat_value_t *out,
                               cfgpack_type_t type) {
    char *endp = NULL;
    int64_t min_val;
    int64_t max_val;
    int64_t val;

    errno = 0;
    val = strtoll(tok, &endp, int_literal_base(tok));
    if (tok[0] == '\0' || (endp && *endp != '\0') || errno == ERANGE) {
        return (CFGPACK_ERR_PARSE);
    }

    switch (type) {
    case CFGPACK_TYPE_I8:
        min_val = -128;
        max_val = 127;
        break;
    case CFGPACK_TYPE_I16:
        min_val = -32768;
        max_val = 32767;
        break;
    case CFGPACK_TYPE_I32:
        min_val = -2147483648LL;
        max_val = 2147483647LL;
        break;
    case CFGPACK_TYPE_I64:
        min_val = INT64_MIN;
        max_val = INT64_MAX;
        break;
    default: return CFGPACK_ERR_INVALID_TYPE;
    }

    if (val < min_val || val > max_val) {
        return (CFGPACK_ERR_BOUNDS);
    }

    out->type = type;
    out->v.i64 = val;
    return (CFGPACK_OK);
}

/**
 * @brief Parse a float default value.
 */
static cfgpack_err_t parse_float(const char *tok,
                                 cfgpack_fat_value_t *out,
                                 cfgpack_type_t type) {
    char *endp = NULL;
    double val;

    /* Decimal literals only.  strtod also accepts "nan", "inf" and hex
     * floats, none of which JSON can express: the JSON writer would emit
     * null for the first two and silently drop the default. */
    for (const char *p = tok; *p; ++p) {
        if (!((*p >= '0' && *p <= '9') || *p == '.' || *p == 'e' || *p == 'E' ||
              *p == '+' || *p == '-')) {
            return (CFGPACK_ERR_PARSE);
        }
    }

    errno = 0;
    val = strtod(tok, &endp);
    if (tok[0] == '\0' || (endp && *endp != '\0')) {
        return (CFGPACK_ERR_PARSE);
    }
    if (errno == ERANGE && (val > DBL_MAX || val < -DBL_MAX)) {
        return (CFGPACK_ERR_PARSE); /* overflow; underflow is fine */
    }

    out->type = type;
    if (type == CFGPACK_TYPE_F32) {
        if (!double_fits_float(val)) {
            return (CFGPACK_ERR_BOUNDS);
        }
        out->v.f32 = (float)val;
    } else {
        out->v.f64 = val;
    }
    return (CFGPACK_OK);
}

/**
 * @brief Extract the default value token from a line (handles quoted strings).
 */
static const char *extract_default_token(const char *line,
                                         char *out_tok,
                                         size_t tok_size,
                                         size_t *consumed) {
    const char *p = skip_space(line);
    size_t len = 0;

    if (*p == '"') {
        /* Quoted string: copy until closing quote */
        out_tok[len++] = *p++;
        while (*p && *p != '"' && len < tok_size - 2) {
            if (*p == '\\' && *(p + 1)) {
                out_tok[len++] = *p++;
            }
            out_tok[len++] = *p++;
        }
        if (*p == '"' && len < tok_size - 1) {
            out_tok[len++] = *p++;
        }
        out_tok[len] = '\0';
    } else {
        /* Unquoted: copy until whitespace */
        while (*p && !is_space((unsigned char)*p) && len < tok_size - 1) {
            out_tok[len++] = *p++;
        }
        out_tok[len] = '\0';
    }

    if (consumed) {
        *consumed = (size_t)(p - line);
    }
    return (len > 0) ? out_tok : NULL;
}

/**
 * @brief Parse a default value based on type.
 */
static cfgpack_err_t parse_default(const char *tok,
                                   cfgpack_type_t type,
                                   cfgpack_fat_value_t *out,
                                   uint8_t *has_def) {
    if (strcmp(tok, "NIL") == 0) {
        *has_def = 0;
        memset(out, 0, sizeof(*out));
        out->type = type;
        return (CFGPACK_OK);
    }

    *has_def = 1;

    switch (type) {
    case CFGPACK_TYPE_U8:
    case CFGPACK_TYPE_U16:
    case CFGPACK_TYPE_U32:
    case CFGPACK_TYPE_U64: return parse_uint(tok, out, type);

    case CFGPACK_TYPE_I8:
    case CFGPACK_TYPE_I16:
    case CFGPACK_TYPE_I32:
    case CFGPACK_TYPE_I64: return parse_int(tok, out, type);

    case CFGPACK_TYPE_F32:
    case CFGPACK_TYPE_F64: return parse_float(tok, out, type);

    case CFGPACK_TYPE_STR:
    case CFGPACK_TYPE_FSTR: return parse_quoted_string(tok, out, type, NULL);
    }

    return (CFGPACK_ERR_INVALID_TYPE);
}

/**
 * @brief Copy a scalar default from fat value into compact value.
 */
static void fat_to_compact_scalar(const cfgpack_fat_value_t *fat,
                                  cfgpack_value_t *out) {
    out->type = fat->type;
    switch (fat->type) {
    case CFGPACK_TYPE_U8:
    case CFGPACK_TYPE_U16:
    case CFGPACK_TYPE_U32:
    case CFGPACK_TYPE_U64: out->v.u64 = fat->v.u64; break;
    case CFGPACK_TYPE_I8:
    case CFGPACK_TYPE_I16:
    case CFGPACK_TYPE_I32:
    case CFGPACK_TYPE_I64: out->v.i64 = fat->v.i64; break;
    case CFGPACK_TYPE_F32: out->v.f32 = fat->v.f32; break;
    case CFGPACK_TYPE_F64: out->v.f64 = fat->v.f64; break;
    default: break;
    }
}

/* ─────────────────────────────────────────────────────────────────────────────
 * .map Schema — sub-functions for parse_schema_map_impl
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Parse the header line of a .map file (name + version).
 *
 * @return CFGPACK_OK on success, or an error code.
 */
static cfgpack_err_t map_parse_header(parse_ctx_t *ctx,
                                      tokens_t *tok,
                                      char *line_buf,
                                      size_t line_no) {
    unsigned long long ver;
    char *endp = NULL;
    size_t stop_offset;
    const char *rest;
    size_t name_len;

    tokens_find(tok, line_buf, " \t\r\n", 2, &stop_offset);
    if (tok->used != 2) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_INVALID_HEADER);
        return (CFGPACK_ERR_PARSE);
    }
    if (ctx->measuring) {
        if (strlen(tok->index[0]) >= 64) {
            set_err(ctx->err, line_no, CFGPACK_PARSE_MAP_NAME_TOO_LONG);
            return (CFGPACK_ERR_BOUNDS);
        }
    } else {
        if (strlen(tok->index[0]) >= sizeof(ctx->out_schema->map_name)) {
            set_err(ctx->err, line_no, CFGPACK_PARSE_MAP_NAME_TOO_LONG);
            return (CFGPACK_ERR_BOUNDS);
        }
    }
    errno = 0;
    ver = strtoull(tok->index[1], &endp, 10);
    if (tok->index[1][0] == '\0' || tok->index[1][0] == '-' ||
        tok->index[1][0] == '+' || (endp && *endp != '\0')) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_INVALID_HEADER);
        return (CFGPACK_ERR_PARSE);
    }
    if (errno == ERANGE || ver > UINT32_MAX) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_VERSION_OUT_OF_RANGE);
        return (CFGPACK_ERR_BOUNDS);
    }
    rest = skip_space(line_buf + stop_offset);
    if (*rest != '\0' && *rest != '#') {
        set_err(ctx->err, line_no, CFGPACK_PARSE_UNEXPECTED_TOKEN);
        return (CFGPACK_ERR_PARSE);
    }
    if (!ctx->measuring) {
        name_len = strlen(tok->index[0]);
        memcpy(ctx->out_schema->map_name, tok->index[0], name_len + 1);
        ctx->out_schema->version = (uint32_t)ver;
    }
    return (CFGPACK_OK);
}

/**
 * @brief Parse one entry line from a .map file, validate, and store.
 *
 * @return CFGPACK_OK on success, or an error code.
 */
static cfgpack_err_t map_parse_entry(parse_ctx_t *ctx,
                                     tokens_t *tok,
                                     char *line_buf,
                                     size_t stop_offset,
                                     size_t line_no) {
    cfgpack_fat_value_t fat_default;
    char default_tok[MAX_LINE_LEN];
    unsigned long long idx_ul;
    const char *remainder;
    const char *def_str;
    cfgpack_type_t type;
    char *endp = NULL;
    const char *rest;
    cfgpack_err_t drc;
    cfgpack_err_t trc;
    size_t consumed;
    uint8_t has_def;
    size_t name_len;

    if (!ctx->measuring && ctx->count >= ctx->max_entries) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_TOO_MANY_ENTRIES);
        return (CFGPACK_ERR_BOUNDS);
    }

    errno = 0;
    idx_ul = strtoull(tok->index[0], &endp, 10);
    if (tok->index[0][0] < '0' || tok->index[0][0] > '9' ||
        (endp && *endp != '\0')) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_INVALID_INDEX);
        return (CFGPACK_ERR_PARSE);
    }
    if (errno == ERANGE || idx_ul > 65535ull) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_INDEX_OUT_OF_RANGE);
        return (CFGPACK_ERR_BOUNDS);
    }
    if (idx_ul == 0) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_RESERVED_INDEX);
        return (CFGPACK_ERR_RESERVED_INDEX);
    }
    trc = cfgpack_sp_parse_type(tok->index[2], &type);
    if (trc != CFGPACK_OK) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_INVALID_TYPE);
        return (trc);
    }
    if (name_too_long(tok->index[1])) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_NAME_TOO_LONG);
        return (CFGPACK_ERR_BOUNDS);
    }
    if (!ctx->measuring &&
        cfgpack_sp_has_duplicate(ctx->entries, ctx->count, (uint16_t)idx_ul,
                                 tok->index[1])) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_DUPLICATE);
        return (CFGPACK_ERR_DUPLICATE);
    }

    /* Extract default value from remainder of line */
    remainder = line_buf + stop_offset;
    def_str = extract_default_token(remainder, default_tok, sizeof(default_tok),
                                    &consumed);
    if (!def_str || def_str[0] == '\0') {
        set_err(ctx->err, line_no, CFGPACK_PARSE_MISSING_DEFAULT);
        return (CFGPACK_ERR_PARSE);
    }
    /* Only an inline comment may follow the default */
    rest = skip_space(remainder + consumed);
    if (*rest != '\0' && *rest != '#') {
        set_err(ctx->err, line_no, CFGPACK_PARSE_UNEXPECTED_TOKEN);
        return (CFGPACK_ERR_PARSE);
    }

    /* Parse default into stack-local fat value */
    has_def = 0;
    drc = parse_default(def_str, type, &fat_default, &has_def);
    if (drc != CFGPACK_OK) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_INVALID_DEFAULT);
        return (drc);
    }

    if (ctx->measuring) {
        if (type == CFGPACK_TYPE_STR) {
            ctx->str_count++;
        } else if (type == CFGPACK_TYPE_FSTR) {
            ctx->fstr_count++;
        }
    } else {
        ctx->entries[ctx->count].index = (uint16_t)idx_ul;
        name_len = strlen(tok->index[1]);
        memcpy(ctx->entries[ctx->count].name, tok->index[1], name_len + 1);
        ctx->entries[ctx->count].type = type;
        ctx->entries[ctx->count].has_default = has_def;

        /* Store scalar defaults directly into compact values */
        if (has_def && type != CFGPACK_TYPE_STR && type != CFGPACK_TYPE_FSTR) {
            fat_to_compact_scalar(&fat_default, &ctx->values[ctx->count]);
        } else {
            ctx->values[ctx->count].type = type;
        }
    }

    ctx->count++;
    return (CFGPACK_OK);
}

/**
 * @brief Phase 2 of .map parsing: re-iterate lines and extract string defaults
 *        into the string pool at sorted positions.
 */
static void map_phase2(parse_ctx_t *ctx, const char *data, size_t data_len) {
    char line_buf[MAX_LINE_LEN];
    int header_read = 0;
    const char *line;
    line_iter_t iter;
    size_t line_len;

    line_iter_init(&iter, data, data_len);

    while ((line = line_iter_next(&iter, &line_len)) != NULL) {
        cfgpack_fat_value_t fat_default;
        char default_tok[MAX_LINE_LEN];
        unsigned long idx_ul;
        const char *remainder;
        size_t stop_offset = 0;
        const char *def_str;
        cfgpack_type_t type;
        uint8_t has_def;
        char *slots[4];
        tokens_t tok;
        int pos;
        if (is_blank_or_comment_n(line, line_len)) {
            continue;
        }

        if (line_len >= sizeof(line_buf)) {
            continue; /* already validated */
        }
        memcpy(line_buf, line, line_len);
        line_buf[line_len] = '\0';

        if (tokens_create(&tok, 4, slots) != 0) {
            continue;
        }

        if (!header_read) {
            tokens_destroy(&tok);
            header_read = 1;
            continue;
        }

        tokens_find(&tok, line_buf, " \t\r\n", 3, &stop_offset);
        if (tok.used < 3) {
            tokens_destroy(&tok);
            continue;
        }

        idx_ul = strtoul(tok.index[0], NULL, 10);
        cfgpack_sp_parse_type(tok.index[2], &type);

        /* Only process string entries with defaults */
        if (type != CFGPACK_TYPE_STR && type != CFGPACK_TYPE_FSTR) {
            tokens_destroy(&tok);
            continue;
        }

        remainder = line_buf + stop_offset;
        def_str = extract_default_token(remainder, default_tok,
                                        sizeof(default_tok), NULL);
        if (!def_str || strcmp(def_str, "NIL") == 0) {
            tokens_destroy(&tok);
            continue;
        }

        /* Parse string default into stack-local fat value */
        has_def = 0;
        parse_default(def_str, type, &fat_default, &has_def);

        if (has_def) {
            /* Find this entry's position in the sorted array */
            pos = cfgpack_sp_find_entry_pos(ctx->entries, ctx->count,
                                            (uint16_t)idx_ul);
            if (pos >= 0) {
                cfgpack_sp_fat_str_to_pool(&fat_default, (size_t)pos,
                                           ctx->values, ctx->entries,
                                           ctx->str_pool, ctx->str_offsets);
            }
        }

        tokens_destroy(&tok);
    }
}

/* ─────────────────────────────────────────────────────────────────────────────
 * .map Schema — orchestrator
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Internal implementation shared by cfgpack_schema_measure and
 *        cfgpack_parse_schema (.map format).
 *
 * When opts is non-NULL (parse mode): full two-phase parse with output.
 * When measure is non-NULL (measure mode): single-pass tally, no output.
 * Exactly one of opts/measure must be non-NULL.
 */
static cfgpack_err_t parse_schema_map_impl(const char *data,
                                           size_t data_len,
                                           const cfgpack_parse_opts_t *opts,
                                           cfgpack_schema_measure_t *measure,
                                           cfgpack_parse_error_t *err) {
    char line_buf[MAX_LINE_LEN];
    int header_read = 0;
    size_t line_no = 0;
    line_iter_t iter;
    const char *line;
    size_t line_len;
    cfgpack_err_t rc;
    parse_ctx_t ctx;

    rc = cfgpack_sp_ctx_init(&ctx, opts, measure, err);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    /* Tolerate NUL padding after the text (a caller passing sizeof(buf)),
     * as the JSON parser does. */
    while (data_len > 0 && data[data_len - 1] == '\0') {
        data_len--;
    }

    line_iter_init(&iter, data, data_len);

    /* ── Phase 1: Parse/measure entries ────────────────────────────────── */
    while ((line = line_iter_next(&iter, &line_len)) != NULL) {
        size_t stop_offset = 0;
        char *slots[4];
        tokens_t tok;

        line_no++;

        if (is_blank_or_comment_n(line, line_len)) {
            continue;
        }

        if (line_len >= sizeof(line_buf)) {
            set_err(err, line_no, CFGPACK_PARSE_LINE_TOO_LONG);
            return (CFGPACK_ERR_PARSE);
        }
        /* The tokenizer works on C strings, so an embedded NUL would
         * silently hide the rest of the line. */
        if (memchr(line, '\0', line_len) != NULL) {
            set_err(err, line_no, CFGPACK_PARSE_UNEXPECTED_TOKEN);
            return (CFGPACK_ERR_PARSE);
        }
        memcpy(line_buf, line, line_len);
        line_buf[line_len] = '\0';

        if (tokens_create(&tok, 4, slots) != 0) {
            return (CFGPACK_ERR_PARSE);
        }

        if (!header_read) {
            rc = map_parse_header(&ctx, &tok, line_buf, line_no);
            tokens_destroy(&tok);
            if (rc != CFGPACK_OK) {
                return (rc);
            }
            header_read = 1;
            continue;
        }

        /* Parse first 3 tokens: index, name, type */
        tokens_find(&tok, line_buf, " \t\r\n", 3, &stop_offset);

        if (tok.used < 3) {
            set_err(err, line_no, CFGPACK_PARSE_INVALID_ENTRY);
            tokens_destroy(&tok);
            return (CFGPACK_ERR_PARSE);
        }

        rc = map_parse_entry(&ctx, &tok, line_buf, stop_offset, line_no);
        tokens_destroy(&tok);
        if (rc != CFGPACK_OK) {
            return (rc);
        }
    }

    if (!header_read) {
        set_err(err, 0, CFGPACK_PARSE_MISSING_HEADER);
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

    /* ── Phase 2: Re-parse input to extract string defaults ───────────── */
    map_phase2(&ctx, data, data_len);

    return (CFGPACK_OK);
}

/* ─────────────────────────────────────────────────────────────────────────────
 * .map Schema — public wrappers
 * ───────────────────────────────────────────────────────────────────────────── */

cfgpack_err_t cfgpack_parse_schema(const char *data,
                                   size_t data_len,
                                   const cfgpack_parse_opts_t *opts) {
    if (!opts || !data) {
        return (CFGPACK_ERR_ARGS);
    }
    return (parse_schema_map_impl(data, data_len, opts, NULL, opts->err));
}

cfgpack_err_t cfgpack_schema_measure(const char *data,
                                     size_t data_len,
                                     cfgpack_schema_measure_t *out,
                                     cfgpack_parse_error_t *err) {
    if (!data || !out) {
        return (CFGPACK_ERR_ARGS);
    }
    return (parse_schema_map_impl(data, data_len, NULL, out, err));
}
