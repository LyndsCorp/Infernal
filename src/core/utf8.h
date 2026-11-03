#ifndef CORE_UTF8_H
#define CORE_UTF8_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Helpers UTF-8 compartidos por eval_binop, eval_stmt, eval_index,
 * stdlib/string y stdlib/cut. Un único decodificador (estricto, RFC
 * 3629, con fallback Latin-1 para bytes inválidos) garantiza que un
 * mismo string se cuenta y recorre igual desde cualquier consumidor:
 * length(), string[i], slices, +=/-= de caracteres, cut*, etc.
 *
 * Las funciones son static inline: el compilador inlinea o duplica
 * en cada TU según convenga, pero el comportamiento es idéntico. No
 * hace falta añadir un .c al Makefile.
 */

static inline size_t utf8_decode_cp(const char *p, uint32_t *out_cp) {
    const unsigned char *u = (const unsigned char *)p;
    if (u[0] < 0x80) {
        *out_cp = u[0];
        return 1;
    }

    if ((u[0] & 0xE0) == 0xC0 && u[1] && (u[1] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(u[0] & 0x1F) << 6) | (u[1] & 0x3F);
        if (cp >= 0x80) {
            *out_cp = cp;
            return 2;
        }
    } else if ((u[0] & 0xF0) == 0xE0 && u[1] && u[2] && (u[1] & 0xC0) == 0x80 &&
               (u[2] & 0xC0) == 0x80) {
        uint32_t cp =
            ((uint32_t)(u[0] & 0x0F) << 12) | ((uint32_t)(u[1] & 0x3F) << 6) | (u[2] & 0x3F);
        if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
            *out_cp = cp;
            return 3;
        }
    } else if ((u[0] & 0xF8) == 0xF0 && u[1] && u[2] && u[3] && (u[1] & 0xC0) == 0x80 &&
               (u[2] & 0xC0) == 0x80 && (u[3] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(u[0] & 0x07) << 18) | ((uint32_t)(u[1] & 0x3F) << 12) |
                      ((uint32_t)(u[2] & 0x3F) << 6) | (u[3] & 0x3F);
        if (cp >= 0x10000 && cp <= 0x10FFFF) {
            *out_cp = cp;
            return 4;
        }
    }
    /* Fallback Latin-1: byte inválido o secuencia truncada. */
    *out_cp = u[0];
    return 1;
}

static inline size_t utf8_encode_cp(uint32_t cp, char out[4]) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static inline const char *utf8_next(const char *p) {
    if ((unsigned char)*p == 0)
        return p;
    uint32_t cp;
    return p + utf8_decode_cp(p, &cp);
}

static inline size_t utf8_len(const char *s) {
    if (!s)
        return 0;
    size_t n = 0;
    while (*s) {
        s = utf8_next(s);
        n++;
    }
    return n;
}

static inline const char *utf8_advance(const char *s, size_t n) {
    while (*s && n > 0) {
        s = utf8_next(s);
        n--;
    }
    return s;
}

static inline bool utf8_is_space(uint32_t cp) {
    return cp == 0x09 || cp == 0x0A || cp == 0x0B || cp == 0x0C || cp == 0x0D || cp == 0x20 ||
           cp == 0x85 || cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) ||
           cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

#endif
