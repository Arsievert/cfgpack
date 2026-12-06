#include "cfgpack/api.h"
#include "cfgpack/config.h"
#include "cfgpack/error.h"
#include "cfgpack/msgpack.h"
#include "cfgpack/schema.h"
#include "cfgpack/value.h"

#include "tokens.h"
#include "typecheck.h"
#include "wbuf.h"

#include <errno.h>
#include <float.h>
#include <stdlib.h>
#include <string.h>

#define MAX_LINE_LEN 256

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
 * Parser Helpers
 * ───────────────────────────────────────────────────────────────────────────── */

/**
 * @brief Record a parse error code and line, if the caller wants them.
 *
 * NULL-safe.  Only the code and line are stored; the library never writes
 * message text, so no diagnostic strings reach an embedded image.
 */
static void set_err(cfgpack_parse_error_t *err,
                    size_t line,
                    cfgpack_parse_code_t code) {
    if (!err) {
        return;
    }
    err->line = line;
    err->code = code;
}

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
 * @brief Parse a type string into a cfgpack_type_t.
 */
static cfgpack_err_t parse_type(const char *tok, cfgpack_type_t *out) {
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
 * @brief Check if an entry name exceeds the allowed length.
 */
static int name_too_long(const char *name) {
    return (strlen(name) > 5 || strlen(name) == 0);
}

/**
 * @brief Check that a double can be narrowed to float without overflow.
 *
 * Converting a finite double outside float's range is undefined behaviour
 * (C99 6.3.1.5).  Infinities and NaN convert cleanly and are allowed.
 */
static int double_fits_float(double d) {
    if (d > FLT_MAX || d < -FLT_MAX) {
        return (d > DBL_MAX || d < -DBL_MAX); /* +/-inf is fine */
    }
    return (1);
}

/**
 * @brief Check for duplicate index or name in existing entries.
 */
static int has_duplicate(const cfgpack_entry_t *entries,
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
static int find_entry_pos(const cfgpack_entry_t *entries,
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

/**
 * @brief Write a fat string default into the string pool at the given position.
 */
static void fat_str_to_pool(const cfgpack_fat_value_t *fat,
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
static cfgpack_err_t schema_finalize(const cfgpack_parse_opts_t *opts,
                                     size_t count) {
    size_t pool_needed;
    size_t str_slots = 0;

    sort_entries(opts->entries, opts->values, count);
    opts->out_schema->entries = opts->entries;
    opts->out_schema->entry_count = count;

    /* Every string entry needs a slot in str_offsets; compute_str_offsets
     * skips out-of-range writes, so an undersized array would otherwise be
     * read out of bounds later by fat_str_to_pool. */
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
 * Parse context — bundles shared locals across all three format parsers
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

/**
 * @brief Initialise a parse context from opts/measure and clear state.
 *
 * @return CFGPACK_OK on success, CFGPACK_ERR_ARGS if required opts fields
 *         are missing in parse mode.
 */
static cfgpack_err_t parse_ctx_init(parse_ctx_t *ctx,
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
static void fill_measure(const parse_ctx_t *ctx,
                         cfgpack_schema_measure_t *measure) {
    measure->entry_count = ctx->count;
    measure->str_count = ctx->str_count;
    measure->fstr_count = ctx->fstr_count;
    measure->str_pool_size = ctx->str_count * (CFGPACK_STR_MAX + 1) +
                             ctx->fstr_count * (CFGPACK_FSTR_MAX + 1);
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
    trc = parse_type(tok->index[2], &type);
    if (trc != CFGPACK_OK) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_INVALID_TYPE);
        return (trc);
    }
    if (name_too_long(tok->index[1])) {
        set_err(ctx->err, line_no, CFGPACK_PARSE_NAME_TOO_LONG);
        return (CFGPACK_ERR_BOUNDS);
    }
    if (!ctx->measuring && has_duplicate(ctx->entries, ctx->count,
                                         (uint16_t)idx_ul, tok->index[1])) {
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
        parse_type(tok.index[2], &type);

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
            pos = find_entry_pos(ctx->entries, ctx->count, (uint16_t)idx_ul);
            if (pos >= 0) {
                fat_str_to_pool(&fat_default, (size_t)pos, ctx->values,
                                ctx->entries, ctx->str_pool, ctx->str_offsets);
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

    rc = parse_ctx_init(&ctx, opts, measure, err);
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
        fill_measure(&ctx, measure);
        return (CFGPACK_OK);
    }

    /* ── Parse mode: finalize and extract string defaults ──────────────── */
    rc = schema_finalize(opts, ctx.count);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    /* ── Phase 2: Re-parse input to extract string defaults ───────────── */
    map_phase2(&ctx, data, data_len);

    return (CFGPACK_OK);
}

/* ─────────────────────────────────────────────────────────────────────────────
 * .map Schema Parser — public wrapper
 * ───────────────────────────────────────────────────────────────────────────── */

cfgpack_err_t cfgpack_parse_schema(const char *data,
                                   size_t data_len,
                                   const cfgpack_parse_opts_t *opts) {
    if (!opts || !data) {
        return (CFGPACK_ERR_ARGS);
    }
    return (parse_schema_map_impl(data, data_len, opts, NULL, opts->err));
}

void cfgpack_schema_free(cfgpack_schema_t *schema) {
    (void)schema; /* no-op: caller owns buffers */
}

/* ─────────────────────────────────────────────────────────────────────────────
 * Type to String Helper
 * ───────────────────────────────────────────────────────────────────────────── */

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

/* ─────────────────────────────────────────────────────────────────────────────
 * JSON Writer (buffer-based) - reads from cfgpack_ctx_t
 * ───────────────────────────────────────────────────────────────────────────── */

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

/* ─────────────────────────────────────────────────────────────────────────────
 * JSON Parser (buffer-based, no malloc)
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

/* ─────────────────────────────────────────────────────────────────────────────
 * Schema Measure (.map format) — public wrapper
 * ───────────────────────────────────────────────────────────────────────────── */

cfgpack_err_t cfgpack_schema_measure(const char *data,
                                     size_t data_len,
                                     cfgpack_schema_measure_t *out,
                                     cfgpack_parse_error_t *err) {
    if (!data || !out) {
        return (CFGPACK_ERR_ARGS);
    }
    return (parse_schema_map_impl(data, data_len, NULL, out, err));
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
                trc = parse_type(type_buf, &f->entry_type);
            } else {
                trc = parse_type(type_buf, &e->type);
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
    if (has_duplicate(ctx->entries, ctx->count, e->index, e->name)) {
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
                        parse_type(type_buf, &entry_type);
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
                    int pos = find_entry_pos(ctx->entries, ctx->count,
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
                        fat_str_to_pool(&fat, (size_t)pos, ctx->values,
                                        ctx->entries, ctx->str_pool,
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

    rc = parse_ctx_init(&ctx, opts, measure, err);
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
        fill_measure(&ctx, measure);
        return (CFGPACK_OK);
    }

    /* ── Parse mode: finalize and extract string defaults ──────────────── */
    rc = schema_finalize(opts, ctx.count);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    /* ── Phase 2: Re-parse JSON to extract string defaults ────────────── */
    json_phase2(&ctx, data, data_len);

    return (CFGPACK_OK);
}

/* ─────────────────────────────────────────────────────────────────────────────
 * Schema Measure (JSON) — public wrapper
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

/* ─────────────────────────────────────────────────────────────────────────────
 * JSON Schema Parser — public wrapper
 * ───────────────────────────────────────────────────────────────────────────── */

cfgpack_err_t cfgpack_schema_parse_json(const char *data,
                                        size_t data_len,
                                        const cfgpack_parse_opts_t *opts) {
    if (!opts || !data) {
        return (CFGPACK_ERR_ARGS);
    }
    return (parse_schema_json_impl(data, data_len, opts, NULL, opts->err));
}

/* ─────────────────────────────────────────────────────────────────────────────
 * MessagePack Schema - Helpers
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

/* Number of valid cfgpack_type_t enum values */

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

        if (has_duplicate(ctx->entries, ctx->count, e->index, e->name)) {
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
 * the sorted position, using fat_str_to_pool for string types.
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
        fat_str_to_pool(&fat, (size_t)pos, ctx->values, ctx->entries,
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
 * After schema_finalize has sorted entries, this re-reads the original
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

                pos = find_entry_pos(ctx->entries, ctx->count, p2.entry_index);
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

    rc = parse_ctx_init(&ctx, opts, measure, err);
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
        fill_measure(&ctx, measure);
        return (CFGPACK_OK);
    }

    /* ── Parse mode: check required fields, finalize, Phase 2 ──────────── */
    if (!got_name || !got_version) {
        set_err(err, 0, CFGPACK_PARSE_MISSING_FIELD);
        return (CFGPACK_ERR_DECODE);
    }

    rc = schema_finalize(opts, ctx.count);
    if (rc != CFGPACK_OK) {
        return (rc);
    }

    return (mp_phase2(&ctx, data, data_len));
}

/* ─────────────────────────────────────────────────────────────────────────────
 * MessagePack Schema Measure — public wrapper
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

/* ─────────────────────────────────────────────────────────────────────────────
 * MessagePack Schema Parser — public wrapper
 * ───────────────────────────────────────────────────────────────────────────── */

cfgpack_err_t cfgpack_schema_parse_msgpack(const uint8_t *data,
                                           size_t data_len,
                                           const cfgpack_parse_opts_t *opts) {
    if (!opts || !data) {
        return (CFGPACK_ERR_ARGS);
    }
    return (parse_schema_msgpack_impl(data, data_len, opts, NULL, opts->err));
}

/* ─────────────────────────────────────────────────────────────────────────────
 * MessagePack Schema Writer (binary output from cfgpack_ctx_t)
 * ───────────────────────────────────────────────────────────────────────────── */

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
    cfgpack_err_t rc;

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
    rc = mp_encode_array_header(&buf, (uint32_t)schema->entry_count);
    if (rc != CFGPACK_OK && rc != CFGPACK_ERR_ENCODE) {
        set_err(err, 0, CFGPACK_PARSE_TOO_MANY_ENTRIES);
        return (rc);
    }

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
