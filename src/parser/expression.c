/*
 * Infernal: el intérprete de Aro Infernal.
 * Copyright (C) 2026, David Baña Szymaniak
 * Este software se distribuye bajo la licencia Apache 2.0
 * Código fuente de Infernal: parser/expression.c
 */

#include "expression.h"
#include "core/ast.h"
#include "core/memory.h"
#include "developer/debug.h"
#include "lexer/lexer.h"
#include "parser.h"
#include "runtime/error.h"
#include "runtime/globals.h"
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- LIMPIEZA DE NOMBRE DE VARIABLE (elimina $ o ?) --- */
static char *clean_var_name(const char *raw) {
    if (!raw)
        return NULL;
    /* Solo '$' marca una variable Infernal. '?' NO es un alias de '$':
     * '?nombre' solo tiene sentido dentro de comandos shell, donde
     * expand_command() lo traduce a '$nombre' para que lo expanda el
     * propio shell con SU entorno. En una expresión, '?nombre' es un
     * error (lo detecta eval_var en eval_literal.c). */
    if (raw[0] == '$') {
        return infernal_strdup(raw + 1);
    }
    return infernal_strdup(raw);
}

/* --- Prototipos de funciones estáticas internas --- */
static ASTNode *parse_map_literal(int line);
static ASTNode *parse_postfix(void);
static ASTNode *parse_power(void);
static ASTNode *parse_unary(void);
static ASTNode *parse_term(void);
static ASTNode *parse_expr(void);
static ASTNode *parse_comparison(void);
static ASTNode *parse_not(void);
static ASTNode *parse_logic_and(void);
static ASTNode *parse_logic_or(void);
static void expect_index_close_bracket(int line);
static ASTNode *parse_bracket_on(ASTNode *base, int line);

static int detect_radix(const char *lex) {
    if (!lex || lex[0] != '0')
        return 0;
    if (lex[1] == 'x' || lex[1] == 'X')
        return 16;
    if (lex[1] == 'b' || lex[1] == 'B')
        return 2;
    if (lex[1] == 'o' || lex[1] == 'O')
        return 8;
    return 0;
}

static int parse_int_literal(const char *text, int line, const char *context) {
    int radix = detect_radix(text);
    if (radix != 0) {
        InfernalBigInt integer;
        if (!bigint_parse_radix(text, radix, &integer))
            error(line, "Número fuera de rango en %s", context);
        int64_t value;
        if (!bigint_to_i64(integer, &value) || value < INT_MIN || value > INT_MAX)
            error(line, "Número entero fuera de rango en %s (límite: %d..%d)", context,
                  INT_MIN, INT_MAX);
        return (int)value;
    }
    char *end = NULL;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno == ERANGE || end == text || *end != '\0' || value < INT_MIN || value > INT_MAX)
        error(line, "Número entero fuera de rango en %s (límite: %d..%d)", context, INT_MIN,
              INT_MAX);
    return (int)value;
}

static bool token_starts_expression(TokenType type) {
    switch (type) {
    case TOK_NUMBER:
    case TOK_STRING_LITERAL:
    case TOK_TRUE:
    case TOK_FALSE:
    case TOK_IDENT:
    case TOK_LBRACKET:
    case TOK_LBRACE:
    case TOK_LPAREN:
    case TOK_MINUS:
    case TOK_PLUS:
    case TOK_NOT:
        return true;
    default:
        return false;
    }
}

static void expression_expected_value(Token t, const char *context) {
    if (t.type == TOK_NEWLINE || t.type == TOK_EOF) {
        error_at(t.line, t.start_col > 0 ? t.start_col : 1,
                 "Se esperaba %s, pero la línea terminó aquí", context);
    }
    if (t.type == TOK_COMMA) {
        error_at(t.line, t.start_col, "Se esperaba %s antes de ','", context);
    }
    if (t.type == TOK_RPAREN) {
        error_at(t.line, t.start_col, "Se esperaba %s antes de ')'", context);
    }
    if (t.type == TOK_RBRACKET) {
        error_at(t.line, t.start_col, "Se esperaba %s antes de ']'", context);
    }
    if (t.type == TOK_EQ) {
        error_at(t.line, t.start_col,
                 "Se esperaba %s, pero apareció '='. Usa '=' para asignar y '==' para comparar",
                 context);
    }
    error_at(t.line, t.start_col > 0 ? t.start_col : 1, "Se esperaba %s, pero apareció '%s'",
             context, t.lexeme);
}

/* --- parse_slice_content (no static, declarada en .h) --- */
ASTNode *parse_slice_content(int line) {
    ts_skip_newlines();
    Token t = ts_peek();
    int mode = -1;
    int start = 0, end = 0;

    DEBUG_INFO("parse_slice_content: token actual '%s' (tipo %d)", t.lexeme, t.type);

    if (t.type == TOK_STAR) {
        ts_advance();
        if (ts_peek().type == TOK_RBRACKET) {
            /* [*] – todos los elementos */
            mode = 6;
            start = 0;
            end = 0;
        } else if (ts_peek().type == TOK_NUMBER) {
            Token num = ts_advance();
            if (strchr(num.lexeme, '.') != NULL) {
                error(line, "Índice inválido: no se permiten números decimales");
            }
            int val = parse_int_literal(num.lexeme, line, "índice");
            if (val < 1)
                error(line, "Índice inválido: debe ser positivo");

            TokenType after = ts_peek().type;
            if (after == TOK_STAR || after == TOK_POW) {
                /* [*N*] o [*N**] – forma larga de [**N] */
                ts_advance();
                mode = 5;
                start = -1;
                end = val;
            } else {
                /* [*N] – todo lo que está ANTES de N, sin contar N */
                mode = 3;
                start = -1;
                end = val;
            }
        } else {
            error(line, "Se esperaba número o ']' después de '*'");
        }
    } else if (t.type == TOK_POW) {
        /* [**M] o [**] */
        ts_advance();
        if (ts_peek().type == TOK_RBRACKET) {
            mode = 6;
            start = 0;
            end = 0;
        } else if (ts_peek().type == TOK_NUMBER) {
            Token num = ts_advance();
            if (strchr(num.lexeme, '.') != NULL) {
                error(line, "Índice inválido: no se permiten números decimales");
            }
            int val = parse_int_literal(num.lexeme, line, "índice");
            if (val < 1)
                error(line, "Índice inválido: debe ser positivo");
            /* [**N] – todo lo que está ANTES de N, incluyendo N */
            mode = 5;
            start = -1;
            end = val;
        } else {
            error(line, "Se esperaba número o ']' después de '**'");
        }
    } else if (t.type == TOK_NUMBER) {
        Token num = ts_advance();
        if (strchr(num.lexeme, '.') != NULL) {
            error(line, "Índice inválido: no se permiten números decimales");
        }
        int val = parse_int_literal(num.lexeme, line, "índice");
        if (val < 1)
            error(line, "Índice inválido: debe ser positivo");

        Token next = ts_peek();
        if (next.type == TOK_RBRACKET) {
            /* [N] – índice único */
            mode = 0;
            start = val;
            end = val;
        } else if (next.type == TOK_COLON) {
            ts_advance();
            Token next2 = ts_peek();
            if (next2.type == TOK_NUMBER) {
                Token num2 = ts_advance();
                if (strchr(num2.lexeme, '.') != NULL) {
                    error(line, "Índice inválido: no se permiten números decimales");
                }
                int val2 = parse_int_literal(num2.lexeme, line, "índice");
                if (val2 < 1)
                    error(line, "Índice inválido: debe ser positivo");
                mode = 1;
                start = val;
                end = val2;
                if (start > end) {
                    error(line, "Rango invertido: [%d:%d] – quizás te referías a [%d:%d]?", start,
                          end, end, start);
                }
            } else {
                error(line, "Se esperaba un número después de ':'");
            }
        } else if (next.type == TOK_STAR) {
            ts_advance();
            /* [N*] – todo lo que está DESPUÉS de N, sin contar N */
            mode = 2;
            start = val;
            end = -1;
        } else if (next.type == TOK_POW) {
            ts_advance();
            /* [N**] – todo desde N en adelante, incluyendo N */
            mode = 4;
            start = val;
            end = -1;
        } else {
            error(line, "Token inesperado '%s' en slice", next.lexeme);
        }
    } else {
        error(line, "Se esperaba '*', '**' o un número en el slice");
    }

    ts_skip_newlines();
    if (!ts_match(TOK_RBRACKET)) {
        error(line, "Se esperaba ']' al final del slice");
    }

    ASTNode *node = node_create(NODE_SLICE, line);
    node->data.slice.mode = mode;
    node->data.slice.start = start;
    node->data.slice.end = end;
    node->data.slice.list = NULL;
    DEBUG_INFO("parse_slice_content: creado NODE_SLICE modo %d, start=%d, end=%d", mode, start,
               end);
    return node;
}

/* --- Detección de comillas dobles sin escapar ---
 *
 * Si el token actual sigue pegado (sin espacio) a un string literal
 * anterior, la causa más probable es que el usuario haya olvidado
 * escapar una comilla doble dentro del string. En ese caso el lexer
 * cierra el string antes de tiempo y el parser ve un identificador
 * pegado al cierre, lo que produce un error genérico poco útil.
 *
 * Este helper detecta el patrón y emite un mensaje específico. */
void check_unescaped_quote(int prev_pos, const char *context) {
    if (prev_pos < 0 || prev_pos >= ts.count)
        return;
    if (ts.pos >= ts.count)
        return;
    Token prev = ts.tokens[prev_pos];
    Token cur = ts.tokens[ts.pos];
    if (prev.type != TOK_STRING_LITERAL)
        return;
    if (prev.line != cur.line)
        return;
    if (cur.start_col != prev.end_col)
        return; /* hay espacio: no aplica */
    if (cur.type != TOK_IDENT && cur.type != TOK_STRING_LITERAL && cur.type != TOK_NUMBER)
        return;

    error_at(cur.line, cur.start_col > 0 ? cur.start_col : 1,
             "El token '%s' aparece pegado al string anterior%s.\n"
             "    Probablemente olvidaste escapar una comilla doble dentro del string.\n"
             "    Para incluir \" dentro de un string, escríbelo como \\\" (barra invertida + "
             "comilla):\n"
             "        \"Hola, dijo \\\"adiós\\\" y se fue\"\n"
             "O también puedes usar ' que a veces es más cómodo:\n"
             "        'Hola, dijo \"miau\".'\n"
             "\n"
             "    Para concatenar strings usa el operador +:\n"
             "        \"Hola, \" + $nombre + \"!\"",
             cur.lexeme, context ? context : "");
}

/* --- parse_map_literal (interna) --- */
static ASTNode *parse_map_literal(int line) {
    ASTNode *node = node_create(NODE_MAP, line);
    node->data.map.pairs = NULL;
    node->data.map.pair_count = 0;

    ts_skip_newlines();
    if (ts_peek().type == TOK_RBRACKET) {
        ts_advance();
        return node;
    }

    while (1) {
        ts_skip_newlines();
        if (ts_peek().type == TOK_RBRACKET) {
            ts_advance();
            break;
        }

        Token key = ts_peek();
        if (key.type == TOK_EOF) {
            error_at(line, 1,
                     "El list o map empieza aquí, pero nunca se cerró; falta ']' antes del final "
                     "del archivo");
        }

        int value_type = 0;
        if (key.type == TOK_INT || key.type == TOK_UINT || key.type == TOK_FLOAT ||
            key.type == TOK_BOOL || key.type == TOK_STRING || key.type == TOK_LIST ||
            key.type == TOK_MAP) {
            value_type = ts_advance().type;
            key = ts_peek();
        }

        if (key.type != TOK_IDENT && key.type != TOK_STRING_LITERAL) {
            error_at(key.line, key.start_col > 0 ? key.start_col : 1,
                     "Se esperaba una clave de mapa (identificador o string), pero apareció '%s'",
                     key.lexeme);
        }
        if (key.lexeme[0] == '$' || key.lexeme[0] == '?') {
            error(line, "Los mapas no permiten punteros ni comandos en las claves");
        }
        ts_advance();

        Token eq = ts_peek();
        if (eq.type != TOK_EQ) {
            error_at(eq.line, eq.start_col > 0 ? eq.start_col : 1,
                     "Se esperaba '=' después de la clave del mapa");
        }
        if (eq.line != key.line || eq.start_col <= key.end_col) {
            error(line,
                  "Error de sintaxis en mapa: debe haber al menos un espacio entre la clave y '='");
        }
        ts_advance();

        char *key_name = infernal_strdup(key.lexeme);
        if (!key_name)
            error(line, "Memoria insuficiente para clave de mapa");

        ASTNode *value = parse_expression(0);

        void *new_pairs =
            infernal_realloc(node->data.map.pairs, (size_t)(node->data.map.pair_count + 1) *
                                                       sizeof(*node->data.map.pairs));
        if (!new_pairs) {
            free(key_name);
            error(line, "Memoria insuficiente para entradas de mapa");
        }
        node->data.map.pairs = new_pairs;
        node->data.map.pairs[node->data.map.pair_count].key = key_name;
        node->data.map.pairs[node->data.map.pair_count].value = value;
        node->data.map.pairs[node->data.map.pair_count].value_type = value_type;
        node->data.map.pair_count++;

        /* --- Separador: salto de línea, coma, ambos, o directamente ']' ---
         *
         *   a = 1
         *   b = 2          →  salto de línea
         *
         *   a = 1, b = 2   →  coma
         *
         *   a = 1,
         *   b = 2          →  coma + salto de línea
         *
         *   a = 1,         →  coma final (permitida)
         *   ]
         */
        bool saw_sep = false;
        while (ts_peek().type == TOK_NEWLINE) {
            ts_advance();
            saw_sep = true;
        }
        if (ts_match(TOK_COMMA)) {
            saw_sep = true;
            while (ts_peek().type == TOK_NEWLINE)
                ts_advance();
        }

        if (ts_peek().type == TOK_RBRACKET) {
            ts_advance();
            break;
        }

        if (!saw_sep) {
            Token bad = ts_peek();
            check_unescaped_quote(ts.pos - 1, " dentro de un mapa");
            error_at(
                bad.line, bad.start_col > 0 ? bad.start_col : 1,
                "Se esperaba ',', ']' o un salto de línea después del valor del par '%s' del mapa",
                key_name);
        }
    }
    return node;
}

/* --- Cerrar un índice '[...]' con mensajes específicos ---
 *
 * El caso habitual es olvidar que los corchetes de Infernal solo admiten
 * UN índice o UN slice. Una coma dentro de `[...]` no es válida, y en vez
 * de un escueto "Se esperaba ']'" damos una explicación accionable. */
static void expect_index_close_bracket(int line) {
    ts_skip_newlines();
    if (ts_match(TOK_RBRACKET))
        return;

    Token at = ts_peek();

    if (at.type == TOK_COMMA) {
        error_at(at.line, at.start_col > 0 ? at.start_col : 1,
                 "El índice de una lista o mapa no puede contener una coma.\n"
                 "    Los corchetes '[...]' solo admiten un índice o un slice:\n"
                 "        · un índice:   lista[3]\n"
                 "        · un rango:    lista[3:32]   (del 3 al 32, ambos incluidos)\n"
                 "        · desde/hasta: lista[3*] o lista[*32] (no incluye 3 o 32)\n"
                 "    Si querías acceder a varios elementos por separado,\n"
                 "    usa una expresión para cada uno: lista[3] + lista[32].\n"
                 "    Recuerda que los índices de list en Infernal empiezan en 1.");
    }

    if (at.type == TOK_EOF) {
        error_at(line, 1, "El acceso '[' nunca se cerró: falta ']' antes del final del archivo.");
    }

    if (at.type == TOK_NEWLINE) {
        error_at(at.line, 1, "El acceso '[' nunca se cerró en esta línea: falta ']'.");
    }

    error_at(at.line, at.start_col > 0 ? at.start_col : 1,
             "Se esperaba ']' para cerrar el índice, pero apareció '%s'.", at.lexeme);
}

/* --- Procesar el contenido de un '[...]' sobre una base ---
 *
 * Decide si lo que sigue al '[' ya consumido es un slice o un índice
 * normal y construye el nodo correspondiente:
 *
 *   - Slice:   contenido empieza por '*', por '**', o por un número
 *              seguido de ':', '*' o '**'.
 *   - Índice:  cualquier otra cosa. Se parsea como una expresión
 *              completa, así que se admiten binops (i + 1),
 *              post-incrementos ($i++, i++), llamadas a función,
 *              indexaciones anidadas, paréntesis, etc.
 *
 * El runtime (eval_index / eval_slice) es quien valida después que el
 * tipo del índice sea compatible con el contenedor. */
static ASTNode *parse_bracket_on(ASTNode *base, int line) {
    ts_skip_newlines();
    bool is_slice = false;
    if (ts.pos < ts.count) {
        TokenType first = ts.tokens[ts.pos].type;
        if (first == TOK_STAR || first == TOK_POW) {
            is_slice = true;
        } else if (first == TOK_NUMBER && ts.pos + 1 < ts.count) {
            TokenType after = ts.tokens[ts.pos + 1].type;
            if (after == TOK_COLON || after == TOK_STAR || after == TOK_POW) {
                is_slice = true;
            }
        }
    }

    if (is_slice) {
        ASTNode *slice = parse_slice_content(line);
        slice->data.slice.list = base;
        return slice;
    }

    /* Índice normal: número, variable, expresión aritmética, post-inc,
     * llamada, indexación anidada... El runtime valida el tipo real. */
    ASTNode *idx = parse_expression(0);
    expect_index_close_bracket(line);
    ASTNode *ni = node_create(NODE_INDEX, line);
    ni->data.idx.list = base;
    ni->data.idx.index = idx;
    return ni;
}

/* --- parse_primary (declarada en .h) --- */
ASTNode *parse_primary() {
    Token t = ts_peek();
    DEBUG_INFO("parse_primary: token '%s' (tipo %d)", t.lexeme, t.type);

    if (t.type == TOK_NUMBER) {
        ts_advance();
        ASTNode *n = node_create(NODE_LITERAL, t.line);
        /* Los literales con prefijo (0x/0X, 0b/0B, 0o/0O) se clasifican
         * como enteros. Se comprueba ANTES del chequeo de 'e'/'E' para
         * no confundir 0xEF (239) con un float por culpa del 'E' del
         * dígito hex. */
        int lit_radix = detect_radix(t.lexeme);
        bool is_radix_lit = (lit_radix != 0);
        if (!is_radix_lit &&
            (strchr(t.lexeme, '.') || strchr(t.lexeme, 'e') || strchr(t.lexeme, 'E'))) {
            n->data.lit.type = TOK_FLOAT;
            char *end = NULL;
            errno = 0;
            double fv = strtod(t.lexeme, &end);
            if (errno == ERANGE || end == t.lexeme || *end != '\0' || !isfinite(fv)) {
                error(t.line, "Número flotante fuera de rango o no finito: %s", t.lexeme);
            }
            n->data.lit.fval = fv;
        } else {
            InfernalBigInt integer;
            int effective_radix = is_radix_lit ? lit_radix : 10;
            bool parsed = bigint_parse_radix(t.lexeme, effective_radix, &integer);
            if (!parsed) {
                const char *kind = "entero";
                if (lit_radix == 16)
                    kind = "hexadecimal";
                else if (lit_radix == 2)
                    kind = "binario";
                else if (lit_radix == 8)
                    kind = "octal";
                error(t.line, "Número %s fuera del rango máximo de 64 bytes", kind);
            }
            if (bigint_fits_width(integer, 4, true)) {
                n->data.lit.type = TOK_INT;
                int64_t small = 0;
                (void)bigint_to_i64(integer, &small);
                n->data.lit.ival = (int)small;
            } else if (bigint_min_width(integer, false)) {
                n->data.lit.type = TOK_UINT;
                n->data.lit.integer_wide = bigint_min_width(integer, false) > 4;
                if (!n->data.lit.integer_wide) {
                    uint64_t small = 0;
                    (void)bigint_to_u64(integer, &small);
                    n->data.lit.uval = (uint32_t)small;
                } else {
                    n->data.lit.payload.integer_cache = malloc(sizeof(integer));
                    if (!n->data.lit.payload.integer_cache)
                        error(t.line, "Memoria insuficiente al guardar el literal entero");
                    *n->data.lit.payload.integer_cache = integer;
                }
            } else
                error(t.line, "Número entero fuera del rango máximo de 64 bytes");
        }
        /* Permitir indexación/slice sobre un literal numérico:
         *   3[i]      → NODE_INDEX(list=3, index=i)
         *   3[*]      → NODE_SLICE (modo *)
         *   3[2:5]    → NODE_SLICE (modo rango)
         *   3[2*]     → NODE_SLICE (desde 2 hasta el final)
         *   3[*2]     → NODE_SLICE (desde el principio hasta 2)
         *
         * El runtime (eval_binop.c) interpreta `lista + N[i]` como
         * inserción de N en la posición i, por lo que expresiones del
         * tipo `var += 3[3]` insertan el valor 3 en la posición 3 de
         * la lista `var`. */
        while (ts_peek().type == TOK_LBRACKET) {
            Token lb = ts_advance();
            n = parse_bracket_on(n, lb.line);
        }
        return n;
    }
    if (t.type == TOK_STRING_LITERAL) {
        ts_advance();
        ASTNode *n = node_create(NODE_LITERAL, t.line);
        n->data.lit.type = TOK_STRING;
        n->data.lit.payload.sval = infernal_strdup(t.lexeme);
        while (ts_peek().type == TOK_LBRACKET) {
            Token lb = ts_advance();
            n = parse_bracket_on(n, lb.line);
        }
        return n;
    }
    if (t.type == TOK_TRUE || t.type == TOK_FALSE) {
        ts_advance();
        ASTNode *n = node_create(NODE_LITERAL, t.line);
        n->data.lit.type = TOK_BOOL;
        n->data.lit.bval = (t.type == TOK_TRUE) ? 1 : 0;
        return n;
    }
    if (t.type == TOK_IDENT) {
        bool is_call = (ts.pos + 1 < ts.count && ts.tokens[ts.pos + 1].type == TOK_LPAREN);
        if (is_call) {
            ts_advance();
            char *func_name = infernal_strdup(t.lexeme);

            ASTNode *n = node_create(NODE_CALL, t.line);
            n->data.call.name = func_name;
            n->data.call.argc = 0;
            n->data.call.args = NULL;
            n->data.call.resolved = NULL;
            n->data.call.module_prefix =
                current_import_prefix ? infernal_strdup(current_import_prefix) : NULL;
            ts_advance();       // consume '('
            ts_skip_newlines(); /* llamada multilínea: '\n' tras '(' */

            // Si no hay paréntesis de cierre inmediato, parseamos argumentos
            if (!ts_match(TOK_RPAREN)) {
                while (1) {
                    Token arg_start = ts_peek();
                    if (!token_starts_expression(arg_start.type))
                        expression_expected_value(arg_start, "un argumento");

                    ASTNode *arg_node = parse_expression(0);
                    n->data.call.args = infernal_realloc(
                        n->data.call.args, (n->data.call.argc + 1) * sizeof(ASTNode *));
                    n->data.call.args[n->data.call.argc++] = arg_node;

                    ts_skip_newlines(); /* '\n' antes de ',' o ')' */
                    Token next = ts_peek();
                    if (next.type == TOK_RPAREN)
                        break;
                    if (next.type != TOK_COMMA) {
                        /* Si el siguiente token es algo que podría iniciar
                         * otra expresión, el usuario olvidó la coma (o una
                         * comilla de escape). Cualquier otro token que no
                         * sea ',' ni ')' también es error aquí: antes se
                         * colaba hasta el ts_match(TOK_RPAREN) final. */
                        if (next.type == TOK_STRING_LITERAL || next.type == TOK_NUMBER ||
                            next.type == TOK_IDENT || next.type == TOK_TRUE ||
                            next.type == TOK_FALSE || next.type == TOK_LBRACKET ||
                            next.type == TOK_LPAREN || next.type == TOK_LBRACE) {
                            check_unescaped_quote(ts.pos - 1, " en la llamada a función");
                            error(t.line,
                                  "Falta una coma entre argumentos en la llamada a función '%s'",
                                  func_name);
                        }
                        error_at(
                            next.line, next.start_col,
                            "Se esperaba ',' o ')' después del argumento %d de la llamada a '%s'",
                            n->data.call.argc, func_name);
                    }
                    ts_advance(); /* consumir ',' */
                    ts_skip_newlines();
                    if (ts_peek().type == TOK_RPAREN) {
                        error_at(ts_peek().line, ts_peek().start_col,
                                 "No puede haber una coma al final de los argumentos de '%s'",
                                 func_name);
                    }
                }
                if (!ts_match(TOK_RPAREN))
                    error_at(ts_peek().line, ts_peek().start_col,
                             "Se esperaba ')' para cerrar la llamada a '%s'", func_name);
            }

            /* --- Indexación / slice sobre el resultado de la llamada ---
             *
             * Permite escribir:
             *
             *     fromfile("datos.txt")[1]        → primer elemento de la lista
             *     fromfile("config.txt")["clave"] → valor de la clave del mapa
             *     keys(mi_mapa)[1]                → primera clave
             *     obtener_lista()[1:3]            → slice de lista
             *     construir_matriz()[2][3]        → acceso encadenado
             *
             * El parser no distingue aquí entre lista, mapa o string: el
             * runtime (eval_index.c) decide según el tipo REAL que devuelva
             * la función. Por eso el mismo código sirve para list, map y
             * string sin cambios adicionales. */
            while (ts_peek().type == TOK_LBRACKET) {
                Token lb = ts_advance();
                n = parse_bracket_on(n, lb.line);
            }

            return n;
        } else {
            ts_advance();
            ASTNode *n = node_create(NODE_VAR, t.line);
            /* $ marca una copia temporal (la información sintáctica se conserva
             * para que $x++ pueda comportarse distinto de x++). */
            n->data.var.clone = (t.lexeme[0] == '$');
            char *cleaned = clean_var_name(t.lexeme);
            n->data.var.name = cleaned;

            // --- Comparar si el siguiente token es '{' ---
            if (ts_peek().type == TOK_LBRACE) {
                error(t.line, "Para acceder a elementos de una lista o mapa, usa corchetes `[]`, "
                              "no llaves `{}`.");
            }

            while (ts_peek().type == TOK_LBRACKET) {
                Token lb = ts_advance();
                n = parse_bracket_on(n, lb.line);
            }
            return n;
        }
    }
    if (t.type == TOK_LBRACKET) {
        /* Antes de tratar '[...]' como lista o mapa, comprobar si es un
         * slice standalone: [*], [2:4], [2*], [*2].
         *
         * Un slice aislado no es un valor por sí solo; solo tiene sentido
         * como operando derecho de 'lista - [slice]' o 'lista + [slice]'.
         * Devolver el NODE_SLICE aquí permite que 'x -= [2:4]' funcione
         * igual que 'x = $x - [2:4]': el parser construye un NODE_BINOP
         * con TOK_MINUS y el slice como operando derecho, y eval_binop
         * lo trata como eliminación de rango. */
        {
            int look = ts.pos + 1;
            if (look < ts.count) {
                TokenType inner = ts.tokens[look].type;
                bool is_slice = false;
                if (inner == TOK_STAR || inner == TOK_POW) {
                    is_slice = true;
                } else if (inner == TOK_NUMBER && look + 1 < ts.count) {
                    TokenType after = ts.tokens[look + 1].type;
                    if (after == TOK_COLON || after == TOK_STAR || after == TOK_POW) {
                        is_slice = true;
                    }
                }
                if (is_slice) {
                    ts_advance(); /* consumir '[' */
                    return parse_slice_content(t.line);
                }
            }
        }

        ts_advance();
        ts_skip_newlines();

        int saved_pos = ts.pos;
        int is_map = 0;

        Token first = ts_peek();
        if (first.type == TOK_RBRACKET) {
            ts_advance();
            /* Emitimos un nodo especial. El parser no sabe si la variable destino
             * existe ni de qué tipo, así que la decisión se aplaza al runtime
             * (ver NODE_ASSIGN en eval_stmt.c). */
            return node_create(NODE_EMPTY_AMBIGUOUS, t.line);
        }
        if (first.type == TOK_IDENT || first.type == TOK_STRING_LITERAL ||
            first.type == TOK_NUMBER) {
            ts_advance();
            if (ts_peek().type == TOK_EQ) {
                is_map = 1;
            }
        } else if (first.type == TOK_INT || first.type == TOK_UINT || first.type == TOK_FLOAT ||
                   first.type == TOK_BOOL || first.type == TOK_STRING || first.type == TOK_LIST ||
                   first.type == TOK_MAP) {
            /* Una entrada con tipo explícito empieza por el token de tipo:
             * [int numero = 7]. */
            ts_advance();
            if (ts_peek().type == TOK_IDENT) {
                ts_advance();
                if (ts_peek().type == TOK_EQ) {
                    is_map = 1;
                }
            }
        }
        ts.pos = saved_pos;

        if (is_map) {
            return parse_map_literal(t.line);
        } else {
            ASTNode *n = node_create(NODE_LIST, t.line);
            n->data.list_lit.items = NULL;
            n->data.list_lit.count = 0;
            if (!ts_match(TOK_RBRACKET)) {
                do {
                    ts_skip_newlines();
                    Token item_start = ts_peek();
                    if (item_start.type == TOK_EOF) {
                        error_at(t.line, t.start_col,
                                 "El list o map empieza aquí, pero nunca se cerró; falta ']' antes "
                                 "del final del archivo");
                    }
                    if (item_start.type == TOK_NEWLINE) {
                        error_at(item_start.line,
                                 item_start.start_col > 0 ? item_start.start_col : 1,
                                 "Falta un elemento de la lista antes del final de la línea");
                    }
                    if (!token_starts_expression(item_start.type))
                        expression_expected_value(item_start, "un elemento de la lista");
                    ASTNode *item_node = parse_expression(0);
                    n->data.list_lit.items = infernal_realloc(
                        n->data.list_lit.items, (n->data.list_lit.count + 1) * sizeof(ASTNode *));
                    n->data.list_lit.items[n->data.list_lit.count++] = item_node;
                    ts_skip_newlines();
                    if (ts_peek().type != TOK_COMMA && ts_peek().type != TOK_RBRACKET) {
                        Token bad = ts_peek();
                        if (token_starts_expression(bad.type)) {
                            check_unescaped_quote(ts.pos - 1, " dentro de una lista");
                            error_at(bad.line, bad.start_col,
                                     "Falta ',' entre elementos de la lista");
                        }
                    }
                } while (ts_match(TOK_COMMA) && ts_peek().type != TOK_RBRACKET);
                if (ts_peek().type == TOK_RBRACKET && ts.pos > 0 &&
                    ts.tokens[ts.pos - 1].type == TOK_COMMA) {
                    error_at(ts_peek().line, ts_peek().start_col,
                             "No puede haber una coma al final de la lista");
                }
                ts_skip_newlines();
                if (!ts_match(TOK_RBRACKET)) {
                    Token at = ts_peek();
                    if (at.type == TOK_EOF) {
                        error_at(t.line, t.start_col,
                                 "El list o map empieza aquí, pero nunca se cerró; falta ']' antes "
                                 "del final del archivo");
                    }
                    error_at(at.line, at.start_col > 0 ? at.start_col : 1,
                             "Se esperaba ']' para cerrar el list");
                }
            }
            return n;
        }
    }
    if (t.type == TOK_LBRACE) {
        /* Bloque embebido '{ ... }'.
         *
         * Se parsea como un bloque de sentencias terminado por '}'. En
         * tiempo de evaluación actúa como una función anónima sin
         * parámetros: crea su propio scope, ejecuta el cuerpo y su valor
         * es el del 'return' que se haya alcanzado.
         *
         * Las variables ya existentes en scopes externos se modifican
         * (porque scope_find recorre la cadena hacia arriba), y las
         * nuevas quedan como locales al bloque. Igual que en las
         * funciones de usuario.
         *
         * Si el bloque termina sin haber ejecutado ningún 'return', es un
         * error en tiempo de evaluación: la expresión no tiene ni tipo ni
         * valor. Ese error lo emite eval_expr(NODE_EMBEDDED). */
        ts_advance();
        NodeList body = parse_block("}");
        if (!ts_match(TOK_RBRACE)) {
            error_at(t.line, t.start_col > 0 ? t.start_col : 1,
                     "Se esperaba '}' para cerrar el bloque embebido '{'");
        }
        ASTNode *n = node_create(NODE_EMBEDDED, t.line);
        n->data.embedded.body = body;
        return n;
    }
    if (t.type == TOK_LPAREN) {
        ts_advance();
        ts_skip_newlines(); /* agrupación multilínea: '\n' tras '(' */
        ASTNode *n = parse_expression(0);
        ts_skip_newlines(); /* '\n' antes de ')' */
        if (!ts_match(TOK_RPAREN))
            error_at(ts_peek().line, ts_peek().start_col,
                     "Falta ')' para cerrar la expresión que empezó aquí");
        return n;
    }
    if (t.type == TOK_EOF)
        error_at(t.line, 1, "Se esperaba una expresión, pero el archivo terminó aquí");
    if (t.type == TOK_NEWLINE)
        error_at(t.line, 1, "Se esperaba una expresión antes del final de la línea");
    if (t.type == TOK_RPAREN || t.type == TOK_RBRACKET || t.type == TOK_RBRACE)
        expression_expected_value(t, "una expresión");
    if (t.type == TOK_COMMA)
        error_at(t.line, t.start_col, "Hay una coma donde falta una expresión");
    if (t.type == TOK_THEN || t.type == TOK_FI || t.type == TOK_ELSE || t.type == TOK_ELSEIF ||
        t.type == TOK_CASE || t.type == TOK_DEFAULT || t.type == TOK_CATCH)
        error_at(t.line, t.start_col,
                 "'%s' no puede aparecer aquí; falta una expresión antes de este bloque", t.lexeme);
    expression_expected_value(t, "una expresión");
    return NULL;
}

/* --- parse_postfix (interna) --- */
static ASTNode *parse_postfix(void) {
    ASTNode *expr = parse_primary();
    while (1) {
        if (ts_peek().type == TOK_INC || ts_peek().type == TOK_DEC) {
            Token op = ts_advance();
            if (expr->kind != NODE_VAR && expr->kind != NODE_INDEX) {
                error(expr->line, "Solo se puede incrementar/decrementar una variable "
                                  "o un elemento de lista/mapa");
            }
            /* Se permite cualquier nombre de variable, incluyendo $ y ?
             * NODE_INDEX cubre x[k]++, x[k]--, lst[i]++, etc. */
            ASTNode *node =
                node_create((op.type == TOK_INC) ? NODE_POST_INC : NODE_POST_DEC, expr->line);
            node->data.post_op.var = expr;
            node->data.post_op.statement_context = false;
            expr = node;
        } else {
            break;
        }
    }
    return expr;
}

/* --- parse_power (interna) --- */
static ASTNode *parse_power(void) {
    ASTNode *left = parse_postfix();
    if (ts_match(TOK_POW)) {
        ts_skip_newlines();             /* permitir '\n' tras '**' */
        ASTNode *right = parse_unary(); // asociatividad derecha
        ASTNode *node = node_create(NODE_BINOP, left->line);
        node->data.binop.op = TOK_POW;
        node->data.binop.left = left;
        node->data.binop.right = right;
        left = node;
    }
    return left;
}

/* --- parse_unary (interna) ---
 *
 * Acepta los signos unarios '+' y '-' con la misma precedencia.
 *
 *   +X  ≡  X                (identidad pura, no se crea nodo)
 *   -X  ≡  0 - X            (implementado como NODE_BINOP con literal 0)
 *
 * Ambos son recursivos, así que expresiones como `5 - -5`, `5 - +5`,
 * `+-5`, `-+5`, `+ +5` o `not not x` se resuelven solas sin código
 * adicional y sin prohibir combinaciones de signos.
 *
 * El signo '+' NO envuelve el operando en un nodo: devolver el operando
 * tal cual hace que `+X` sea indistinguible de `X` para el resto del
 * intérprete, que es exactamente lo que se quiere. Además evita tener
 * que añadir un nuevo caso a eval_unary() o al compilador.
 */
static ASTNode *parse_unary() {
    /* Unario +X ≡ X. Envolverlo en un nodo sería absurdo: devolvemos
     * el operando tal cual. Esto permite +5, +x, 5 - +5, +-5, -+5,
     * + +5, etc. sin código adicional, porque la función ya es
     * recursiva para el menos unario. */
    if (ts_match(TOK_PLUS)) {
        return parse_unary();
    }

    if (ts_match(TOK_MINUS)) {
        /* El signo forma parte del literal para poder admitir hasta 64 bytes. */
        Token next = ts_peek();
        int next_radix = (next.type == TOK_NUMBER) ? detect_radix(next.lexeme) : 0;
        bool next_is_radix = (next_radix != 0);
        bool next_is_int_lit =
            (next.type == TOK_NUMBER &&
             (next_is_radix ||
              (!strchr(next.lexeme, '.') && !strchr(next.lexeme, 'e') &&
               !strchr(next.lexeme, 'E'))));
        if (next_is_int_lit) {
            InfernalBigInt integer;
            int effective = next_is_radix ? next_radix : 10;
            bool parsed = bigint_parse_radix(next.lexeme, effective, &integer);
            if (!parsed)
                error(next.line, "Número fuera del rango máximo de 64 bytes");
            integer.negative = !bigint_is_zero(integer);
            if (!bigint_min_width(integer, true))
                error(next.line, "Literal negativo fuera del rango de int (máximo: 64 bytes)");
            int64_t small = 0;
            bool is_int_min = bigint_to_i64(integer, &small) && small == INT_MIN;
            if (bigint_min_width(integer, true) > 4 || is_int_min) {
                ts_advance();
                ASTNode *node = node_create(NODE_LITERAL, next.line);
                node->data.lit.type = TOK_INT;
                node->data.lit.integer_wide = bigint_min_width(integer, true) > 4;
                if (!node->data.lit.integer_wide)
                    node->data.lit.ival = (int)small;
                else {
                    node->data.lit.payload.integer_cache = malloc(sizeof(integer));
                    if (!node->data.lit.payload.integer_cache)
                        error(next.line, "Memoria insuficiente al guardar el literal entero");
                    *node->data.lit.payload.integer_cache = integer;
                }
                return node;
            }
        }

        ASTNode *operand = parse_unary();
        ASTNode *node = node_create(NODE_BINOP, operand->line);
        node->data.binop.op = TOK_MINUS;
        node->data.binop.left = node_create(NODE_LITERAL, operand->line);
        node->data.binop.left->data.lit.type = TOK_INT;
        node->data.binop.left->data.lit.ival = 0;
        node->data.binop.right = operand;
        return node;
    }
    return parse_power();
}

/* --- parse_term (interna) --- */
static ASTNode *parse_term() {
    ASTNode *left = parse_unary();
    while (ts_peek().type == TOK_STAR || ts_peek().type == TOK_SLASH ||
           ts_peek().type == TOK_PERCENT) {
        Token op = ts_advance();
        ts_skip_newlines();
        ASTNode *right = parse_unary();
        ASTNode *n = node_create(NODE_BINOP, op.line);
        n->data.binop.op = op.type;
        n->data.binop.left = left;
        n->data.binop.right = right;
        left = n;
    }
    return left;
}

/* --- parse_expr (interna) --- */
static ASTNode *parse_expr() {
    ASTNode *left = parse_term();
    while (ts_peek().type == TOK_PLUS || ts_peek().type == TOK_MINUS) {
        Token op = ts_advance();
        ts_skip_newlines(); /* permitir continuar la expresión en otra línea */
        DEBUG_INFO("parse_expr: operador '%s', siguiente token: '%s' (tipo %d)", op.lexeme,
                   ts_peek().lexeme, ts_peek().type);

        if (op.type == TOK_MINUS && ts_peek().type == TOK_LBRACKET) {
            /* Distinguir entre un slice real (`$lista - [*]`, `$lista - [2:5]`,
             * `$lista - [2*]`, `$lista - [*2]`, `$lista - [3]`) y una lista
             * literal usada como índice de eliminación (`$lista - [i]`,
             * `$lista - [$n]`).
             *
             * Un slice siempre empieza por '*' o por un literal numérico
             * dentro de los corchetes. Si el contenido empieza por un
             * identificador, debe interpretarse como lista literal para
             * que el runtime (`eval_binop.c`) pueda extraer el índice a
             * eliminar. Sin esta comprobación, `[i]` se intentaba parsear
             * como slice y fallaba con "Se esperaba '*' o un número". */
            int look = ts.pos + 1;
            bool is_slice = false;
            if (look < ts.count) {
                TokenType inner = ts.tokens[look].type;
                if (inner == TOK_STAR || inner == TOK_POW) {
                    /* [*] , [*5] , [**] , [**5] , [5*] ya se manejan aparte,
                     * pero aquí solo estamos detectando el prefijo. */
                    is_slice = true;
                } else if (inner == TOK_NUMBER && look + 1 < ts.count) {
                    TokenType after = ts.tokens[look + 1].type;
                    if (after == TOK_COLON || after == TOK_STAR || after == TOK_POW) {
                        is_slice = true;
                    }
                }
            }

            if (is_slice) {
                DEBUG_INFO("parse_expr: detectado '- [' -> slice");
                ts_advance();
                ASTNode *slice = parse_slice_content(op.line);
                slice->data.slice.list = left;
                ASTNode *n = node_create(NODE_BINOP, op.line);
                n->data.binop.op = TOK_MINUS;
                n->data.binop.left = left;
                n->data.binop.right = slice;
                left = n;
                DEBUG_INFO("parse_expr: creado NODE_BINOP con NODE_SLICE");
                /* Con 'continue' volvemos a evaluar la condición del
                 * while, de modo que expresiones como `$lista - [2:4] + x`
                 * encadenan correctamente. */
                continue;
            }
            /* No es un slice: caemos al parseo normal y parse_term() se
             * encargará de construir un NODE_LIST con `[...]`. */
        }

        ASTNode *right = parse_term();
        ASTNode *n = node_create(NODE_BINOP, op.line);
        n->data.binop.op = op.type;
        n->data.binop.left = left;
        n->data.binop.right = right;
        left = n;
        DEBUG_INFO("parse_expr: creado NODE_BINOP normal con operador %d", op.type);
    }
    return left;
}

/* --- parse_comparison (interna) --- */
static ASTNode *parse_comparison() {
    ASTNode *left = parse_expr();
    TokenType op = ts_peek().type;
    if (op == TOK_EEQ || op == TOK_NEQ || op == TOK_LT_OP || op == TOK_GT_OP || op == TOK_LE ||
        op == TOK_GE) {
        Token t = ts_advance();
        ts_skip_newlines();
        ASTNode *right = parse_expr();
        ASTNode *n = node_create(NODE_BINOP, t.line);
        n->data.binop.op = t.type;
        n->data.binop.left = left;
        n->data.binop.right = right;
        return n;
    }
    return left;
}

/* --- parse_not (interna) ---
 *
 * NOT con precedencia baja, como en Python:
 *     not a == b     →  not (a == b)
 *     not a != b     →  not (a != b)
 *     not a < b      →  not (a < b)
 *     not a and b    →  (not a) and b
 *     not a or b     →  (not a) or b
 *     not not a      →  not (not a)
 *
 * Al colocarlo entre parse_comparison() y parse_logic_and(), el 'not'
 * envuelve a toda la comparación que tiene a su derecha, en vez de
 * comerse solo el primer operando. */
static ASTNode *parse_not(void) {
    if (ts_peek().type == TOK_NOT) {
        Token op = ts_advance();
        ASTNode *operand = parse_not(); /* permite cadenas 'not not x' */
        ASTNode *node = node_create(NODE_UNARY, op.line);
        node->data.unary.op = TOK_NOT;
        node->data.unary.operand = operand;
        return node;
    }
    return parse_comparison();
}

/* --- parse_logic_and (interna) --- */
static ASTNode *parse_logic_and() {
    ASTNode *left = parse_not();
    while (ts_peek().type == TOK_AND) {
        Token op = ts_advance();
        ts_skip_newlines();
        ASTNode *right = parse_not();
        ASTNode *n = node_create(NODE_BINOP, op.line);
        n->data.binop.op = TOK_AND;
        n->data.binop.left = left;
        n->data.binop.right = right;
        left = n;
    }
    return left;
}

/* --- parse_logic_or (interna) --- */
static ASTNode *parse_logic_or() {
    ASTNode *left = parse_logic_and();
    while (ts_peek().type == TOK_OR) {
        Token op = ts_advance();
        ts_skip_newlines();
        ASTNode *right = parse_logic_and();
        ASTNode *n = node_create(NODE_BINOP, op.line);
        n->data.binop.op = TOK_OR;
        n->data.binop.left = left;
        n->data.binop.right = right;
        left = n;
    }
    return left;
}

/* --- parse_expression (punto de entrada, declarada en .h) --- */
ASTNode *parse_expression(int dummy) {
    (void)dummy;
    return parse_logic_or();
}
