# CFGPack API Reference

This document covers the complete public API surface. Include just `cfgpack/cfgpack.h`; it re-exports all public headers.

## Errors

```c
#include "cfgpack/error.h"

typedef enum {
    CFGPACK_OK = 0,
    CFGPACK_ERR_PARSE = -1,
    CFGPACK_ERR_INVALID_TYPE = -2,
    CFGPACK_ERR_DUPLICATE = -3,
    CFGPACK_ERR_BOUNDS = -4,
    CFGPACK_ERR_MISSING = -5,
    CFGPACK_ERR_TYPE_MISMATCH = -6,
    CFGPACK_ERR_STR_TOO_LONG = -7,
    CFGPACK_ERR_IO = -8,
    CFGPACK_ERR_ENCODE = -9,
    CFGPACK_ERR_DECODE = -10,
    CFGPACK_ERR_RESERVED_INDEX = -11,
    CFGPACK_ERR_ARGS = -12,
    CFGPACK_ERR_CRC = -13
} cfgpack_err_t;
```

| Code | When returned |
|------|---------------|
| `CFGPACK_OK` | Operation succeeded. |
| `CFGPACK_ERR_PARSE` | General parse failure (malformed `.map` or JSON syntax). |
| `CFGPACK_ERR_INVALID_TYPE` | Unknown or out-of-range type code in a schema. |
| `CFGPACK_ERR_DUPLICATE` | Duplicate entry index or name in a schema. |
| `CFGPACK_ERR_BOUNDS` | Index, length, or count out of range (e.g. string pool too small, entry name > 5 chars, values array smaller than entry count). Returned when arguments are non-NULL but the sizes don't add up. |
| `CFGPACK_ERR_MISSING` | Requested entry not found or not present in the context. |
| `CFGPACK_ERR_TYPE_MISMATCH` | Value type incompatible with schema entry: (1) default value wire format does not match declared type during schema parsing (e.g. float default for a string entry), (2) narrowing type coercion during remap (e.g. u16 to u8), or (3) wrong-family wire type at runtime pagein. |
| `CFGPACK_ERR_STR_TOO_LONG` | String value exceeds `CFGPACK_STR_MAX` (64) or `CFGPACK_FSTR_MAX` (16). |
| `CFGPACK_ERR_IO` | File I/O failure (read/write error). |
| `CFGPACK_ERR_ENCODE` | Encoding failure or output buffer too small. |
| `CFGPACK_ERR_DECODE` | Decoding failure or malformed msgpack input. |
| `CFGPACK_ERR_RESERVED_INDEX` | Attempt to use reserved index 0 (reserved for schema name). |
| `CFGPACK_ERR_ARGS` | Missing or bad arguments (NULL pointer passed to any public API function, or NULL required field in `cfgpack_parse_opts_t`). Distinguished from `CFGPACK_ERR_BOUNDS` — `ERR_ARGS` means a required pointer is NULL; `ERR_BOUNDS` means a non-NULL buffer is too small. |
| `CFGPACK_ERR_CRC` | CRC-32C integrity check failed. The stored CRC trailer does not match the computed CRC of the payload. Returned by `cfgpack_pagein_buf()` and `cfgpack_pagein_remap()`. |

## Values

```c
#include "cfgpack/value.h"

#define CFGPACK_STR_MAX 64
#define CFGPACK_FSTR_MAX 16

typedef enum {
    CFGPACK_TYPE_U8, CFGPACK_TYPE_U16, CFGPACK_TYPE_U32, CFGPACK_TYPE_U64,
    CFGPACK_TYPE_I8, CFGPACK_TYPE_I16, CFGPACK_TYPE_I32, CFGPACK_TYPE_I64,
    CFGPACK_TYPE_F32, CFGPACK_TYPE_F64,
    CFGPACK_TYPE_STR, CFGPACK_TYPE_FSTR
} cfgpack_type_t;

/* Compact runtime value (strings use offset + length into external pool) */
typedef struct {
    cfgpack_type_t type;
    union {
        uint64_t u64;
        int64_t i64;
        float   f32;
        double  f64;
        struct { uint16_t offset; uint16_t len; } str;
        struct { uint16_t offset; uint8_t len; uint8_t _pad; } fstr;
    } v;
} cfgpack_value_t;
```

String data is stored in a caller-owned pool buffer; the `str` and `fstr` union members contain an offset into that pool and the current length.

## Schema

```c
#include "cfgpack/schema.h"

typedef struct {
    uint16_t index;       /* 0-65535 */
    char     name[6];     /* 5 chars + NUL */
    cfgpack_type_t type;  /* one of the supported types */
    uint8_t  has_default; /* 1 if default value exists, 0 otherwise */
    uint8_t  str_slot;    /* string pool slot index, or CFGPACK_STR_SLOT_NONE */
} cfgpack_entry_t;

#define CFGPACK_STR_SLOT_NONE UINT8_MAX  /* entry is not a string type */

typedef struct {
    char map_name[64];
    uint32_t version;
    cfgpack_entry_t *entries;
    size_t entry_count;
} cfgpack_schema_t;

typedef struct {
    size_t line;                /* 1-based line for text formats, else 0 */
    cfgpack_parse_code_t code;  /* CFGPACK_PARSE_* enum, no message text */
} cfgpack_parse_error_t;

/* Hosted only: implemented in src/parse_error_str.c, not in libcfgpack.a */
const char *cfgpack_parse_error_str(cfgpack_parse_code_t code);
```

The library records only a code and a line, so no diagnostic strings are
linked into an embedded build. Tools and examples compile
`src/parse_error_str.c` alongside the archive to print the text.

### Schema Sizing

Use `cfgpack_schema_get_sizing()` after parsing to determine how much memory to allocate for the string pool and offsets array:

```c
typedef struct {
    size_t str_pool_size; /* Total bytes needed for string pool */
    size_t str_count;     /* Number of str-type entries */
    size_t fstr_count;    /* Number of fstr-type entries */
} cfgpack_schema_sizing_t;

cfgpack_err_t cfgpack_schema_get_sizing(const cfgpack_schema_t *schema,
                                        cfgpack_schema_sizing_t *out);
```

### String Pool Architecture

String values (`str` and `fstr`) are not stored inline in `cfgpack_value_t`. Instead, each string-typed entry is assigned a fixed-size slot in a caller-provided pool buffer. This design avoids heap allocation and fragmentation.

**Pool layout:**

Each `str` entry reserves `CFGPACK_STR_MAX + 1` (65) bytes. Each `fstr` entry reserves `CFGPACK_FSTR_MAX + 1` (17) bytes. Slots are assigned in entry order (all `str` entries first, then `fstr` entries), and the total pool size is:

```
pool_size = (str_count × 65) + (fstr_count × 17)
```

**Three data structures work together:**

| Structure | Purpose |
|-----------|---------|
| `str_pool` (`char *`) | Contiguous byte buffer holding all string data. |
| `str_offsets` (`uint16_t[]`) | Maps slot index → byte offset into `str_pool`. One slot per string-typed entry. |
| `entry.str_slot` (`uint8_t`) | Per-entry field mapping the entry to its slot in `str_offsets`. Non-string entries have `CFGPACK_STR_SLOT_NONE`. |

**Lookup path** (O(1)):

```
entry.str_slot  →  str_offsets[slot]  →  &str_pool[offset]
```

The `cfgpack_value_t` for a string entry stores the pool offset and current length, not the string bytes themselves. When you call `cfgpack_get_str()`, it returns a pointer directly into the pool.

**Sizing in practice:**

Use `cfgpack_schema_measure()` or `cfgpack_schema_get_sizing()` to compute exact sizes — you don't need to calculate the formula manually. The measure functions report `str_pool_size`, `str_count`, and `fstr_count`, from which you allocate:

- `str_pool`: `m.str_pool_size` bytes
- `str_offsets`: `m.str_count + m.fstr_count` slots

If a schema has no string-typed entries, both can be NULL/0.

### Parse Options

All parse functions accept a `cfgpack_parse_opts_t` struct that bundles the output schema, entry/value arrays, string pool, and error output:

```c
typedef struct {
    cfgpack_schema_t *out_schema;       /* Output schema to populate */
    cfgpack_entry_t *entries;           /* Caller-provided entry array */
    size_t max_entries;                 /* Capacity of entries array */
    cfgpack_value_t *values;           /* Caller-provided values array */
    char *str_pool;                     /* Caller-provided string pool */
    size_t str_pool_cap;               /* Capacity of string pool in bytes */
    uint16_t *str_offsets;             /* Caller-provided string offset array */
    size_t str_offsets_count;          /* Number of string offset slots */
    cfgpack_parse_error_t *err;        /* Output parse error details */
} cfgpack_parse_opts_t;
```

### Schema Measurement (Pre-Parse)

Use the measure functions to determine buffer sizes **before** parsing, without allocating any output buffers. This is the recommended approach when schema size is not known at compile time (e.g., loading from external storage). The measure pass requires only ~32 bytes of stack vs ~8KB for a full discovery parse into oversized buffers.

```c
typedef struct {
    size_t entry_count;   /* Number of entries in the schema */
    size_t str_pool_size; /* Total bytes needed for string pool */
    size_t str_count;     /* Number of str-type entries */
    size_t fstr_count;    /* Number of fstr-type entries */
} cfgpack_schema_measure_t;

/* Measure a .map schema buffer */
cfgpack_err_t cfgpack_schema_measure(const char *data, size_t data_len,
                                     cfgpack_schema_measure_t *out,
                                     cfgpack_parse_error_t *err);

/* Measure a JSON schema buffer */
cfgpack_err_t cfgpack_schema_measure_json(const char *data, size_t data_len,
                                          cfgpack_schema_measure_t *out,
                                          cfgpack_parse_error_t *err);

/* Measure a MessagePack binary schema buffer */
cfgpack_err_t cfgpack_schema_measure_msgpack(const uint8_t *data, size_t data_len,
                                             cfgpack_schema_measure_t *out,
                                             cfgpack_parse_error_t *err);
```

All three functions validate structure, types, reserved index 0, name length, and default values. Duplicate checking (which requires O(n) storage) is deferred to the subsequent parse call.

After measuring, allocate exact-sized buffers and parse:

```c
cfgpack_schema_measure_t m;
cfgpack_schema_measure(data, len, &m, &err);

cfgpack_entry_t *entries   = malloc(m.entry_count * sizeof(cfgpack_entry_t));
cfgpack_value_t *values    = malloc(m.entry_count * sizeof(cfgpack_value_t));
char            *str_pool  = malloc(m.str_pool_size);
uint16_t        *str_off   = malloc((m.str_count + m.fstr_count) * sizeof(uint16_t));

cfgpack_parse_opts_t opts = {
    .out_schema       = &schema,
    .entries          = entries,
    .max_entries      = m.entry_count,
    .values           = values,
    .str_pool         = str_pool,
    .str_pool_cap     = m.str_pool_size,
    .str_offsets      = str_off,
    .str_offsets_count = m.str_count + m.fstr_count,
    .err              = &err,
};
cfgpack_parse_schema(data, len, &opts);
```

### Parsing and Serialization

Default values are written directly into the caller-provided `values` array and `str_pool` during parsing. There is no separate defaults storage.

```c
/* Parse schema from .map buffer */
cfgpack_err_t cfgpack_parse_schema(const char *data, size_t data_len,
                                   const cfgpack_parse_opts_t *opts);

/* Parse schema from JSON buffer */
cfgpack_err_t cfgpack_schema_parse_json(const char *data, size_t data_len,
                                        const cfgpack_parse_opts_t *opts);

/* Parse schema from MessagePack binary buffer */
cfgpack_err_t cfgpack_schema_parse_msgpack(const uint8_t *data, size_t data_len,
                                           const cfgpack_parse_opts_t *opts);

/* Write schema and current values to JSON buffer */
cfgpack_err_t cfgpack_schema_write_json(const cfgpack_ctx_t *ctx,
                                        char *out, size_t out_cap, size_t *out_len,
                                        cfgpack_parse_error_t *err);

/* Write schema and current values to MessagePack binary buffer */
cfgpack_err_t cfgpack_schema_write_msgpack(const cfgpack_ctx_t *ctx,
                                           uint8_t *out, size_t out_cap, size_t *out_len,
                                           cfgpack_parse_error_t *err);

void cfgpack_schema_free(cfgpack_schema_t *schema); /* no-op for caller-owned arrays */
```

### JSON Schema Format

Schemas can be read from and written to JSON for interoperability with other tools:

```json
{
  "name": "demo",
  "version": 1,
  "entries": [
    {"index": 1, "name": "speed", "type": "u16", "default": 100},
    {"index": 2, "name": "label", "type": "fstr", "default": "hello"},
    {"index": 3, "name": "desc", "type": "str", "default": null}
  ]
}
```

- `default` is `null` for NIL (no default value)
- Strings are JSON-escaped
- Numbers are output as JSON numbers (integers or floats)
- Note: Index 0 is reserved for schema name; user entries should start at 1

### MessagePack Binary Schema Format

Schemas can also be stored and transmitted as compact MessagePack binary, which is typically 50-60% smaller than equivalent JSON and requires no tokenizer or string-to-number conversion on the device. The wire format uses integer keys and integer type codes for maximum compactness:

```
map(3) {
  0 : str  "demo"          // name
  1 : uint 1               // version
  2 : array(N) [           // entries
    map(4) {
      0 : uint 1           // index
      1 : str  "speed"     // name
      2 : uint 1           // type (cfgpack_type_t enum: U16=1)
      3 : uint 100         // value
    }
    map(4) {
      0 : uint 2           // index
      1 : str  "label"     // name
      2 : uint 11          // type (FSTR=11)
      3 : str  "hello"     // value
    }
    map(4) {
      0 : uint 3           // index
      1 : str  "desc"      // name
      2 : uint 10          // type (STR=10)
      3 : nil              // value (no default)
    }
  ]
}
```

**Top-level keys:** 0=name, 1=version, 2=entries
**Per-entry keys:** 0=index, 1=name, 2=type, 3=value
**Type encoding:** `cfgpack_type_t` enum integer (U8=0, U16=1, U32=2, U64=3, I8=4, I16=5, I32=6, I64=7, F32=8, F64=9, STR=10, FSTR=11)

- `value` is `nil` (0xC0) for entries with no default
- Integer defaults use msgpack uint/int encoding
- Float defaults use msgpack float32 (0xCA) or float64 (0xCB) encoding
- String defaults use msgpack str encoding

Use the `cfgpack-schema-pack` CLI tool to convert `.map` or JSON schemas to msgpack binary:

```bash
./build/out/cfgpack-schema-pack input.json output.msgpack
./build/out/cfgpack-schema-pack input.map output.msgpack
```

## Runtime API

```c
#include "cfgpack/api.h"

/* Remap table entry for migrating config between schema versions */
typedef struct {
    uint16_t old_index; /* Index in the old schema */
    uint16_t new_index; /* Corresponding index in the new schema */
} cfgpack_remap_entry_t;

/* Initialize runtime context. The values and string pool should already
 * contain defaults from schema parsing. Presence bitmap is embedded in
 * cfgpack_ctx_t (sized by CFGPACK_MAX_ENTRIES, default 128). Returns
 * CFGPACK_ERR_ARGS if the caller and the library were compiled with
 * different CFGPACK_MAX_ENTRIES values. */
cfgpack_err_t cfgpack_init(cfgpack_ctx_t *ctx, cfgpack_schema_t *schema,
                           cfgpack_value_t *values, size_t values_count,
                           char *str_pool, size_t str_pool_cap,
                           uint16_t *str_offsets, size_t str_offsets_count);
void          cfgpack_free(cfgpack_ctx_t *ctx);

cfgpack_err_t cfgpack_set(cfgpack_ctx_t *ctx, uint16_t index, const cfgpack_value_t *value);
cfgpack_err_t cfgpack_get(const cfgpack_ctx_t *ctx, uint16_t index, cfgpack_value_t *out_value);
cfgpack_err_t cfgpack_set_by_name(cfgpack_ctx_t *ctx, const char *name, const cfgpack_value_t *value);
cfgpack_err_t cfgpack_get_by_name(const cfgpack_ctx_t *ctx, const char *name, cfgpack_value_t *out_value);

cfgpack_err_t cfgpack_pageout(const cfgpack_ctx_t *ctx, uint8_t *out, size_t out_cap, size_t *out_len);
cfgpack_err_t cfgpack_pageout_measure(const cfgpack_ctx_t *ctx, size_t *out_len);
cfgpack_err_t cfgpack_pagein_buf(cfgpack_ctx_t *ctx, const uint8_t *data, size_t len);

/* Schema versioning and remapping */
cfgpack_err_t cfgpack_peek_name(const uint8_t *data, size_t len, char *out_name, size_t out_cap);
cfgpack_err_t cfgpack_peek_version(const uint8_t *data, size_t len, uint32_t *out_version);
cfgpack_err_t cfgpack_pagein_remap(cfgpack_ctx_t *ctx, const uint8_t *data, size_t len,
                                    const cfgpack_remap_entry_t *remap, size_t remap_count);

/* Print a single present value to stdout (no-op in CFGPACK_EMBEDDED mode) */
cfgpack_err_t cfgpack_print(const cfgpack_ctx_t *ctx, uint16_t index);

/* Print all present values to stdout (no-op in CFGPACK_EMBEDDED mode) */
cfgpack_err_t cfgpack_print_all(const cfgpack_ctx_t *ctx);

/* Return schema version */
uint32_t cfgpack_get_version(const cfgpack_ctx_t *ctx);

/* Return count of present values */
size_t cfgpack_get_size(const cfgpack_ctx_t *ctx);
```

After decoding all entries from the old data, `cfgpack_pagein_remap()` restores presence for any new-schema entries that have `has_default` set but were not in the incoming payload. This ensures new entries with defaults are immediately accessible after migration without explicit code to set them. Entries without defaults that were not in the old data remain absent.

### CRC-32C Integrity Checking

All serialized blobs include a 4-byte CRC-32C (Castagnoli) trailer for data integrity verification. This is always on — there is no compile flag or option to disable it.

**Wire format:**

```
[msgpack map data ... N bytes] [CRC-32C little-endian ... 4 bytes]
```

- `cfgpack_pageout()` always appends the 4-byte CRC trailer after the msgpack data.
- `cfgpack_pagein_buf()` and `cfgpack_pagein_remap()` verify the CRC and return `CFGPACK_ERR_CRC` on mismatch. The CRC is stripped before decoding.
- `cfgpack_peek_name()` strips the trailer before parsing but does not verify the CRC (it is a lightweight probe; the caller will verify CRC when they call `cfgpack_pagein_buf()` later).

**CRC algorithm:** CRC-32C with polynomial 0x82F63B78 (Castagnoli, reflected). Per Koopman's published CRC data, this polynomial achieves Hamming distance 6 (detects all 1–5 bit errors) for data words up to 5243 bits (~655 bytes) — covering typical cfgpack blobs — and HD=4 for larger blobs. Implemented as a nibble-at-a-time lookup table (16 entries = 64 bytes ROM).

**Interaction with compression:** The CRC covers the uncompressed msgpack data. Decompression functions (`cfgpack_pagein_lz4`, `cfgpack_pagein_heatshrink`) decompress first, then call `cfgpack_pagein_buf` — CRC verification happens automatically on the decompressed payload.

### Measure-Then-Allocate for Serialization

`cfgpack_pageout_measure()` computes the exact number of bytes that `cfgpack_pageout()` will produce, including the 4-byte CRC trailer, without writing any data:

```c
cfgpack_err_t cfgpack_pageout_measure(const cfgpack_ctx_t *ctx, size_t *out_len);
```

This enables the measure-then-allocate pattern for serialization, matching the existing `cfgpack_schema_measure()` pattern for schema parsing:

```c
size_t needed;
cfgpack_pageout_measure(&ctx, &needed);

uint8_t *buf = malloc(needed);
size_t len;
cfgpack_pageout(&ctx, buf, needed, &len);
/* len == needed */
```

Returns `CFGPACK_ERR_ARGS` if `ctx` or `out_len` is NULL. The measured size always matches the actual `cfgpack_pageout()` output length.

If `cfgpack_pageout()` is called with a buffer that is too small, it returns `CFGPACK_ERR_ENCODE` and sets `*out_len` to the required size (the same value `cfgpack_pageout_measure()` reports); the buffer contents are unspecified in that case.

### Presence Bitmap

The context embeds an inline bitmap (sized by `CFGPACK_MAX_ENTRIES`, default 128) to track which entries have been set. Three inline helper functions are provided in `api.h`:

```c
/* Mark entry index as present */
static inline void cfgpack_presence_set(cfgpack_ctx_t *ctx, size_t idx);

/* Test presence bit for entry index (returns 1 if present, 0 otherwise) */
static inline int cfgpack_presence_get(const cfgpack_ctx_t *ctx, size_t idx);

/* Clear presence bit for entry index */
static inline void cfgpack_presence_clear(cfgpack_ctx_t *ctx, size_t idx);
```

These operate directly on `ctx->present[]` and perform no bounds checking. The bitmap is automatically managed by `cfgpack_init()`, `cfgpack_set()`, `cfgpack_pagein_buf()`, and `cfgpack_pagein_remap()`.

## Typed Convenience Functions

For ergonomic access without manually constructing `cfgpack_value_t` structs, use the typed inline functions. All return `cfgpack_err_t` and validate type matches at runtime.

### Setters by index

```c
cfgpack_set_u8(ctx, index, val)    cfgpack_set_i8(ctx, index, val)
cfgpack_set_u16(ctx, index, val)   cfgpack_set_i16(ctx, index, val)
cfgpack_set_u32(ctx, index, val)   cfgpack_set_i32(ctx, index, val)
cfgpack_set_u64(ctx, index, val)   cfgpack_set_i64(ctx, index, val)
cfgpack_set_f32(ctx, index, val)   cfgpack_set_f64(ctx, index, val)
cfgpack_set_str(ctx, index, str)
cfgpack_set_fstr(ctx, index, str)
```

### Setters by name

```c
cfgpack_set_u8_by_name(ctx, name, val)    cfgpack_set_i8_by_name(ctx, name, val)
cfgpack_set_u16_by_name(ctx, name, val)   cfgpack_set_i16_by_name(ctx, name, val)
cfgpack_set_u32_by_name(ctx, name, val)   cfgpack_set_i32_by_name(ctx, name, val)
cfgpack_set_u64_by_name(ctx, name, val)   cfgpack_set_i64_by_name(ctx, name, val)
cfgpack_set_f32_by_name(ctx, name, val)   cfgpack_set_f64_by_name(ctx, name, val)
cfgpack_set_str_by_name(ctx, name, str)
cfgpack_set_fstr_by_name(ctx, name, str)
```

### Getters by index

```c
cfgpack_get_u8(ctx, index, &out)    cfgpack_get_i8(ctx, index, &out)
cfgpack_get_u16(ctx, index, &out)   cfgpack_get_i16(ctx, index, &out)
cfgpack_get_u32(ctx, index, &out)   cfgpack_get_i32(ctx, index, &out)
cfgpack_get_u64(ctx, index, &out)   cfgpack_get_i64(ctx, index, &out)
cfgpack_get_f32(ctx, index, &out)   cfgpack_get_f64(ctx, index, &out)
cfgpack_get_str(ctx, index, &ptr, &len)   // returns pointer + length
cfgpack_get_fstr(ctx, index, &ptr, &len)  // returns pointer + length
```

### Getters by name

```c
cfgpack_get_u8_by_name(ctx, name, &out)    cfgpack_get_i8_by_name(ctx, name, &out)
cfgpack_get_u16_by_name(ctx, name, &out)   cfgpack_get_i16_by_name(ctx, name, &out)
cfgpack_get_u32_by_name(ctx, name, &out)   cfgpack_get_i32_by_name(ctx, name, &out)
cfgpack_get_u64_by_name(ctx, name, &out)   cfgpack_get_i64_by_name(ctx, name, &out)
cfgpack_get_f32_by_name(ctx, name, &out)   cfgpack_get_f64_by_name(ctx, name, &out)
cfgpack_get_str_by_name(ctx, name, &ptr, &len)
cfgpack_get_fstr_by_name(ctx, name, &ptr, &len)
```

## Usage Example

```c
cfgpack_entry_t entries[128];
cfgpack_schema_t schema;
cfgpack_parse_error_t err;
cfgpack_value_t values[128];
char str_pool[256];
uint16_t str_offsets[128];
uint8_t scratch[4096];

/* Parse schema — defaults are written directly into values[] and str_pool[] */
cfgpack_parse_opts_t opts = {
    .out_schema       = &schema,
    .entries          = entries,
    .max_entries      = 128,
    .values           = values,
    .str_pool         = str_pool,
    .str_pool_cap     = sizeof(str_pool),
    .str_offsets      = str_offsets,
    .str_offsets_count = 128,
    .err              = &err,
};
cfgpack_parse_schema(map_data, map_len, &opts);

/* Initialize context — values and str_pool already contain defaults from parsing */
cfgpack_ctx_t ctx;
cfgpack_init(&ctx, &schema, values, 128,
             str_pool, sizeof(str_pool), str_offsets, 128);
// At this point, entries with defaults are already present and populated
// Presence bitmap is embedded in ctx (no separate allocation needed)

// Using typed convenience functions (recommended):
uint16_t speed;
cfgpack_get_u16_by_name(&ctx, "maxsp", &speed);  // may already have default value
cfgpack_set_u16_by_name(&ctx, "maxsp", 100);

const char *model;
uint8_t model_len;
cfgpack_get_fstr_by_name(&ctx, "model", &model, &model_len);
cfgpack_set_fstr_by_name(&ctx, "model", "MX600");

// Using generic API (for dynamic type handling):
cfgpack_value_t v;
cfgpack_get_by_name(&ctx, "maxsp", &v);
v.v.u64 = 120;
cfgpack_set_by_name(&ctx, "maxsp", &v);

// Measure exact output size (includes 4-byte CRC-32C trailer), then serialize
size_t needed;
cfgpack_pageout_measure(&ctx, &needed);

size_t len;
cfgpack_pageout(&ctx, scratch, sizeof(scratch), &len);
// len == needed; blob includes CRC-32C trailer

// Deserialize (CRC is verified automatically)
cfgpack_pagein_buf(&ctx, scratch, len);
```

## Dynamic Allocation Example

When schema size is not known at compile time, use `cfgpack_schema_measure()` to learn buffer sizes before allocating. This is the pattern used in the `examples/allocate-once/` example.

```c
/* 1. Measure — only 32 bytes of stack */
cfgpack_schema_measure_t m;
cfgpack_parse_error_t err;
cfgpack_schema_measure(map_data, map_len, &m, &err);

/* 2. Allocate right-sized buffers */
cfgpack_entry_t *entries  = malloc(m.entry_count * sizeof(cfgpack_entry_t));
cfgpack_value_t *values   = malloc(m.entry_count * sizeof(cfgpack_value_t));
char            *str_pool = malloc(m.str_pool_size);
uint16_t        *str_off  = malloc((m.str_count + m.fstr_count) * sizeof(uint16_t));

/* 3. Parse into exact-sized buffers */
cfgpack_schema_t schema;
cfgpack_parse_opts_t opts = {
    .out_schema        = &schema,
    .entries           = entries,
    .max_entries       = m.entry_count,
    .values            = values,
    .str_pool          = str_pool,
    .str_pool_cap      = m.str_pool_size,
    .str_offsets       = str_off,
    .str_offsets_count = m.str_count + m.fstr_count,
    .err               = &err,
};
cfgpack_parse_schema(map_data, map_len, &opts);

/* 4. Initialize context — identical to the static example from here on */
cfgpack_ctx_t ctx;
cfgpack_init(&ctx, &schema, values, m.entry_count,
             str_pool, m.str_pool_size, str_off, m.str_count + m.fstr_count);
```

The same pattern works with `cfgpack_schema_measure_json()` / `cfgpack_schema_parse_json()` for JSON schemas and `cfgpack_schema_measure_msgpack()` / `cfgpack_schema_parse_msgpack()` for MessagePack binary schemas.

## File I/O Wrappers (Optional)

These functions use `FILE*` operations and are provided for convenience on desktop/POSIX systems. For embedded systems without file I/O, use the buffer-based functions in `api.h` and `schema.h` instead. To use these, compile and link `src/io_file.c` with your project.

```c
#include "cfgpack/io_file.h"

/* Measure a .map schema from a file */
cfgpack_err_t cfgpack_schema_measure_file(const char *path,
                                          cfgpack_schema_measure_t *out,
                                          char *scratch, size_t scratch_cap,
                                          cfgpack_parse_error_t *err);

/* Measure a JSON schema from a file */
cfgpack_err_t cfgpack_schema_measure_json_file(const char *path,
                                               cfgpack_schema_measure_t *out,
                                               char *scratch, size_t scratch_cap,
                                               cfgpack_parse_error_t *err);

/* Parse a .map schema from a file */
cfgpack_err_t cfgpack_parse_schema_file(const char *path,
                                        const cfgpack_parse_opts_t *opts,
                                        char *scratch, size_t scratch_cap);

/* Parse a JSON schema from a file */
cfgpack_err_t cfgpack_schema_parse_json_file(const char *path,
                                             const cfgpack_parse_opts_t *opts,
                                             char *scratch, size_t scratch_cap);

/* Write schema and values as JSON to a file */
cfgpack_err_t cfgpack_schema_write_json_file(const cfgpack_ctx_t *ctx, const char *path,
                                             char *scratch, size_t scratch_cap,
                                             cfgpack_parse_error_t *err);

/* Encode to a file using caller scratch buffer */
cfgpack_err_t cfgpack_pageout_file(const cfgpack_ctx_t *ctx, const char *path,
                                   uint8_t *scratch, size_t scratch_cap);

/* Decode from a file using caller scratch buffer */
cfgpack_err_t cfgpack_pagein_file(cfgpack_ctx_t *ctx, const char *path,
                                  uint8_t *scratch, size_t scratch_cap);
```

## LittleFS I/O Wrappers (Optional)

These functions use LittleFS operations and are provided for embedded systems with flash storage. The caller owns the `lfs_t` instance and must mount/unmount it externally. To use these, compile with `-DCFGPACK_LITTLEFS` and link `src/io_littlefs.c` and the LittleFS sources with your project.

The scratch buffer serves double duty: the first `lfs->cfg->cache_size` bytes are used as the LittleFS file cache (via `lfs_file_opencfg`), and the remainder holds the serialized data. This avoids `lfs_malloc`, making the wrappers compatible with `LFS_NO_MALLOC` builds. See [LittleFS Storage Wrappers](littlefs.md) for the full scratch buffer layout and usage guide.

```c
#include "cfgpack/io_littlefs.h"

/* Encode to a LittleFS file using caller scratch buffer (no heap).
 * scratch must be >= cfg->cache_size + encoded size. */
cfgpack_err_t cfgpack_pageout_lfs(const cfgpack_ctx_t *ctx,
                                  lfs_t *lfs,
                                  const char *path,
                                  uint8_t *scratch,
                                  size_t scratch_cap);

/* Decode from a LittleFS file using caller scratch buffer (no heap).
 * scratch must be >= cfg->cache_size + file size. */
cfgpack_err_t cfgpack_pagein_lfs(cfgpack_ctx_t *ctx,
                                 lfs_t *lfs,
                                 const char *path,
                                 uint8_t *scratch,
                                 size_t scratch_cap);
```

## MessagePack Helpers (Internal-Facing)

These are lower-level functions used internally. They're exposed for advanced use cases.

```c
#include "cfgpack/msgpack.h"

void cfgpack_buf_init(cfgpack_buf_t *buf, uint8_t *storage, size_t cap);
cfgpack_err_t cfgpack_buf_append(cfgpack_buf_t *buf, const void *src, size_t len);

cfgpack_err_t cfgpack_msgpack_encode_uint64(cfgpack_buf_t *buf, uint64_t v);
cfgpack_err_t cfgpack_msgpack_encode_int64(cfgpack_buf_t *buf, int64_t v);
cfgpack_err_t cfgpack_msgpack_encode_f32(cfgpack_buf_t *buf, float v);
cfgpack_err_t cfgpack_msgpack_encode_f64(cfgpack_buf_t *buf, double v);
cfgpack_err_t cfgpack_msgpack_encode_str(cfgpack_buf_t *buf, const char *s, size_t len);
cfgpack_err_t cfgpack_msgpack_encode_map_header(cfgpack_buf_t *buf, uint32_t count);
cfgpack_err_t cfgpack_msgpack_encode_uint_key(cfgpack_buf_t *buf, uint64_t v);
cfgpack_err_t cfgpack_msgpack_encode_str_key(cfgpack_buf_t *buf, const char *s, size_t len);

void cfgpack_reader_init(cfgpack_reader_t *r, const uint8_t *data, size_t len);
cfgpack_err_t cfgpack_msgpack_decode_uint64(cfgpack_reader_t *r, uint64_t *out);
cfgpack_err_t cfgpack_msgpack_decode_int64(cfgpack_reader_t *r, int64_t *out);
cfgpack_err_t cfgpack_msgpack_decode_f32(cfgpack_reader_t *r, float *out);
cfgpack_err_t cfgpack_msgpack_decode_f64(cfgpack_reader_t *r, double *out);
cfgpack_err_t cfgpack_msgpack_decode_str(cfgpack_reader_t *r, const uint8_t **ptr, uint32_t *len);
cfgpack_err_t cfgpack_msgpack_decode_map_header(cfgpack_reader_t *r, uint32_t *count);
cfgpack_err_t cfgpack_msgpack_skip_value(cfgpack_reader_t *r);
```
