/* FR : Lecteur JSON (RFC 8259) écrit pour le projet : manifestes des mods (DEC-101), entrée non fiable. */
/* Small JSON reader (RFC 8259) for mod manifests (DEC-101). Inputs are
 * untrusted: nesting is limited to PS2_JSON_MAX_DEPTH, the text to
 * PS2_JSON_MAX_TEXT bytes, strings must be valid UTF-8 and \u escapes are
 * turned into UTF-8 (surrogate pairs joined, lone surrogates refused). A
 * duplicate key in an object is refused. No external library. */
#ifndef PS2_JSON_H
#define PS2_JSON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS2_JSON_MAX_DEPTH 32
#define PS2_JSON_MAX_TEXT ((size_t)16 << 20)

typedef enum Ps2JsonType {
    PS2_JSON_NULL = 0,
    PS2_JSON_FALSE,
    PS2_JSON_TRUE,
    PS2_JSON_NUMBER,
    PS2_JSON_STRING,
    PS2_JSON_ARRAY,
    PS2_JSON_OBJECT
} Ps2JsonType;

typedef struct Ps2Json {
    Ps2JsonType type;
    double num;           /* NUMBER */
    char* str;            /* STRING: UTF-8, NUL-terminated (may hold \u0000: see len) */
    size_t len;           /* STRING: bytes; ARRAY / OBJECT: items */
    struct Ps2Json* item; /* ARRAY / OBJECT: len values */
    char** key;           /* OBJECT: len keys, in file order */
} Ps2Json;

/* Parses text[0..n). NULL on error, with "line L: what" in err. */
Ps2Json* ps2_json_parse(const char* text, size_t n, char* err, size_t err_size);
void ps2_json_free(Ps2Json* j);

/* Member of an object (NULL if absent or j is not an object). */
const Ps2Json* ps2_json_get(const Ps2Json* j, const char* key);
/* Item i of an array (NULL if out of range or not an array). */
const Ps2Json* ps2_json_at(const Ps2Json* j, size_t i);
size_t ps2_json_count(const Ps2Json* j);
/* The string, or def when j is not a string. */
const char* ps2_json_string(const Ps2Json* j, const char* def);
/* 1 if j is a boolean (*out set), 0 otherwise. */
int ps2_json_bool(const Ps2Json* j, int* out);
/* An unsigned 32-bit integer: a JSON number without fraction in range, or a
 * string "0x..." (hexadecimal) or decimal digits. 1 if valid. */
int ps2_json_u32(const Ps2Json* j, uint32_t* out);

#ifdef __cplusplus
}
#endif
#endif
