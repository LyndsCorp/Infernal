/*
 * Infernal: el intérprete de Aro Infernal.
 * Copyright (C) 2026, David Baña Szymaniak
 * Este software se distribuye bajo la licencia Apache 2.0
 * Código fuente de Infernal: runtime/lava.c
 *
 * Runtime de librerías Lava.
 *
 * Soporta tres formas de carga de módulos Lava:
 *
 *   1. Módulos EMBEBIDOS en el binario: se cargan directamente desde
 *      memoria con memfd_create() + dlopen("/proc/self/fd/N") en Linux,
 *      sin escribir nunca a disco. En otros sistemas se usa un tempfile
 *      efímero como fallback. Tienen PRIORIDAD sobre los módulos de
 *      usuario/sistema.
 *
 *   2. Módulos del USUARIO:  ~/.infernal/lava/<name>.lava
 *
 *   3. Módulos del SISTEMA:  /usr/share/infernal/lava/<name>.lava
 *
 * El orden de búsqueda es: embebido → usuario → sistema.
 */

#include "runtime/lava.h"

#include "core/types.h"
#include "core/value.h"
#include "embedded/embedded.h"
#include "runtime/constants.h"
#include "runtime/error.h"
#include "runtime/globals.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <ffi.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/syscall.h>
#endif

#if defined(__linux__) && defined(SYS_memfd_create)
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#endif

typedef Value lava_list;
typedef Value lava_map;

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define LAVA_MAX_SLOTS 256
#define LAVA_ARG_SLOT                                                                              \
    512 /* bytes por argumento en el storage de libffi.                                            \
         * 128 se quedaba corto para strings formateados                                           \
         * desde enteros de 64 bytes (hasta ~155 dígitos)                                         \
         * y truncaba silenciosamente el valor. */

/* ==================================================================
 * Estado global
 * ================================================================== */

typedef struct LavaEntry {
    char *name;
    char *module_path;
    char *qualified_name;
    void (*target_fn)(void);
    char *signature;
    int nargs;
    ffi_type **arg_types;
    ffi_cif cif;
} LavaEntry;

static LavaEntry *g_slots[LAVA_MAX_SLOTS];
static int g_slot_count = 0;

typedef struct LavaHandle {
    char *path;
    char *prefix;
    void *handle;
    int backing_fd; /* descriptor memfd: mantiene única la ruta /proc/self/fd/N */
    bool loaded;
    struct LavaHandle *next;
} LavaHandle;

static LavaHandle *g_handles = NULL;

/* Estado durante la carga de un módulo (para lava_register_fn). */
static const char *g_loading_module_path = NULL;
static const char *g_loading_prefix = NULL;

static char *lava_canonical_path(const char *path) {
    char *canonical = realpath(path, NULL);
    return canonical ? canonical : strdup(path ? path : "");
}

static int lava_module_loaded(const char *path, const char *prefix) {
    char *canonical = lava_canonical_path(path);
    if (!canonical)
        return 0;
    const char *effective_prefix = prefix ? prefix : "";
    int found = 0;
    for (LavaHandle *entry = g_handles; entry; entry = entry->next) {
        if (strcmp(entry->path, canonical) == 0 &&
            strcmp(entry->prefix ? entry->prefix : "", effective_prefix) == 0 && entry->loaded) {
            found = 1;
            break;
        }
    }
    free(canonical);
    return found;
}

/* Contexto activo durante la llamada a una función Lava. */
typedef struct {
    bool type_set;
    int type; /* TOK_INT, TOK_UINT, TOK_FLOAT, TOK_STRING, TOK_BOOL, TOK_LIST, TOK_MAP */
    bool value_set;
    Value value;
    int argc;
    Value *args;
    char **temp_strings;
    size_t temp_string_count;
    size_t temp_string_cap;
} LavaCtx;

static LavaCtx *g_ctx = NULL;

/* ==================================================================
 * Constantes mutables desde Lava
 * ================================================================== */

Value *make_infernal_const(const char *name) { return constants_make_mutable(name); }

Value *get_infernal_const(const char *name) { return constants_get_ptr(name); }

/* ==================================================================
 * Conversión Value -> C
 * ================================================================== */

/*
 * Conversión estricta de un Value a int. Si el Value es un string que
 * no representa un entero, disparamos error() en vez de convertir
 * silenciosamente a 0. Esto evita el bug clásico de `seed("foo")`
 * comportándose como `seed(0)`.
 */
static int value_to_c_int(Value v) {
    switch (v.type) {
    case VAL_INT:
    case VAL_UINT: {
        int64_t result;
        if (!value_integer_to_i64(v, &result) || result < INT_MIN || result > INT_MAX)
            error(0, "Lava: el entero no cabe en un int de C");
        return (int)result;
    }
    case VAL_FLOAT:
        if (!isfinite(v.data.fval) || v.data.fval < (double)INT_MIN ||
            v.data.fval > (double)INT_MAX)
            error(0, "Lava: el float no cabe en un int");
        return (int)v.data.fval;
    case VAL_BOOL:
        return v.data.bval ? 1 : 0;
    case VAL_STRING: {
        const char *s = v.data.sval ? v.data.sval : "";
        char *end = NULL;
        long n = strtol(s, &end, 10);
        if (end == s || *end != '\0') {
            error(0, "Lava: se esperaba un int, se recibió el string \"%s\"", s);
        }
        if (n < INT_MIN || n > INT_MAX) {
            error(0, "Lava: el valor \"%s\" no cabe en un int", s);
        }
        return (int)n;
    }
    default:
        error(0, "Lava: no se puede convertir un valor de tipo '%s' a int",
              value_type_name(v.type));
    }
    return 0;
}

/*
 * Conversión estricta de un Value a double. Igual que la de int: un
 * string no numérico dispara error() en vez de devolver 0.0.
 */
static double value_to_c_double(Value v) {
    switch (v.type) {
    case VAL_INT:
    case VAL_UINT:
        return value_integer_to_double(v);
    case VAL_FLOAT:
        return v.data.fval;
    case VAL_BOOL:
        return v.data.bval ? 1.0 : 0.0;
    case VAL_STRING: {
        const char *s = v.data.sval ? v.data.sval : "";
        char *normalized = strdup(s);
        if (!normalized) {
            error(0, "Lava: memoria insuficiente al convertir a float");
        }
        for (char *p = normalized; *p; p++)
            if (*p == ',')
                *p = '.';
        char *end = NULL;
        double f = strtod(normalized, &end);
        bool ok = (end != normalized && *end == '\0');
        free(normalized);
        if (!ok) {
            error(0, "Lava: se esperaba un float, se recibió el string \"%s\"", s);
        }
        return f;
    }
    default:
        error(0, "Lava: no se puede convertir un valor de tipo '%s' a float",
              value_type_name(v.type));
    }
    return 0.0;
}

/*
 * Conversión a bool. A diferencia de int/float, un string no vacío es
 * truthy. Un string vacío es falsey. Esto imita la semántica de
 * val_is_truthy() en Infernal.
 */
static int value_to_c_bool(Value v) {
    switch (v.type) {
    case VAL_BOOL:
        return v.data.bval ? 1 : 0;
    case VAL_INT:
    case VAL_UINT:
        return !value_integer_is_zero(v);
    case VAL_FLOAT:
        return v.data.fval != 0.0;
    case VAL_STRING:
        return v.data.sval && v.data.sval[0];
    default:
        return 0;
    }
}

static void lava_ctx_free_temp_strings(LavaCtx *ctx) {
    if (!ctx)
        return;
    for (size_t i = 0; i < ctx->temp_string_count; i++)
        free(ctx->temp_strings[i]);
    free(ctx->temp_strings);
    ctx->temp_strings = NULL;
    ctx->temp_string_count = 0;
    ctx->temp_string_cap = 0;
}

static const char *lava_ctx_store_string(char *s) {
    if (!g_ctx) {
        free(s);
        return NULL;
    }
    if (g_ctx->temp_string_count == g_ctx->temp_string_cap) {
        size_t new_cap = g_ctx->temp_string_cap ? g_ctx->temp_string_cap * 2U : 8U;
        if (new_cap < g_ctx->temp_string_cap || new_cap > SIZE_MAX / sizeof(*g_ctx->temp_strings)) {
            free(s);
            error(0, "Lava: demasiadas conversiones temporales de string");
        }
        char **tmp = realloc(g_ctx->temp_strings, new_cap * sizeof(*g_ctx->temp_strings));
        if (!tmp) {
            free(s);
            error(0, "Lava: memoria insuficiente para strings temporales");
        }
        g_ctx->temp_strings = tmp;
        g_ctx->temp_string_cap = new_cap;
    }
    g_ctx->temp_strings[g_ctx->temp_string_count++] = s;
    return s;
}

static const char *lava_value_temp_string(Value v) {
    if (v.type == VAL_STRING)
        return v.data.sval ? v.data.sval : "";

    char buf[160];
    switch (v.type) {
    case VAL_INT:
    case VAL_UINT: {
        char *number = bigint_to_string(value_as_bigint(v));
        snprintf(buf, sizeof(buf), "%s", number ? number : "0");
        free(number);
        break;
    }
    case VAL_FLOAT:
        snprintf(buf, sizeof(buf), "%g", v.data.fval);
        break;
    case VAL_BOOL:
        snprintf(buf, sizeof(buf), "%s", v.data.bval ? "true" : "false");
        break;
    default:
        buf[0] = '\0';
        break;
    }

    char *copy = strdup(buf);
    if (!copy)
        error(0, "Lava: memoria insuficiente para convertir a string");
    return lava_ctx_store_string(copy);
}

/* ==================================================================
 * API pública (llamada por el .lava)
 * ================================================================== */

void infernal_return_type(const char *type) {
    if (!g_ctx) {
        fprintf(stderr, "Error Lava: infernal_return_type() fuera de una función Lava\n");
        abort();
    }
    if (g_ctx->type_set) {
        fprintf(stderr, "Error Lava: tipo de retorno ya fijado\n");
        abort();
    }
    if (!type || !*type) {
        fprintf(stderr, "Error Lava: infernal_return_type() con tipo vacío\n");
        abort();
    }
    int t = 0;
    if (strcmp(type, "int") == 0)
        t = TOK_INT;
    else if (strcmp(type, "uint") == 0)
        t = TOK_UINT;
    else if (strcmp(type, "float") == 0)
        t = TOK_FLOAT;
    else if (strcmp(type, "string") == 0)
        t = TOK_STRING;
    else if (strcmp(type, "bool") == 0)
        t = TOK_BOOL;
    else if (strcmp(type, "list") == 0)
        t = TOK_LIST;
    else if (strcmp(type, "map") == 0)
        t = TOK_MAP;
    else {
        fprintf(stderr,
                "Error Lava: tipo inválido '%s'. "
                "Usa \"int\", \"uint\", \"float\", \"string\", \"bool\", \"list\" o \"map\".\n",
                type);
        abort();
    }
    g_ctx->type = t;
    g_ctx->type_set = true;
}

void infernal_return_value(const char *fmt, ...) {
    (void)fmt;
    if (!g_ctx) {
        fprintf(stderr, "Error Lava: infernal_return_value() fuera de una función Lava\n");
        abort();
    }
    if (!g_ctx->type_set) {
        fprintf(stderr, "Error Lava: infernal_return_value() antes que "
                        "infernal_return_type()\n");
        abort();
    }
    if (g_ctx->value_set) {
        fprintf(stderr, "Error Lava: valor de retorno ya fijado\n");
        abort();
    }

    va_list ap;
    va_start(ap, fmt);
    switch (g_ctx->type) {
    case TOK_INT:
        g_ctx->value = val_int(va_arg(ap, int));
        break;
    case TOK_UINT: {
        unsigned int n = va_arg(ap, unsigned int);
        g_ctx->value = val_uint((uint32_t)n);
        break;
    }
    case TOK_FLOAT:
        g_ctx->value = val_float(va_arg(ap, double));
        break;
    case TOK_BOOL:
        g_ctx->value = val_bool(va_arg(ap, int) != 0);
        break;
    case TOK_STRING: {
        const char *s = va_arg(ap, const char *);
        g_ctx->value = val_string(s ? s : "");
        break;
    }
    case TOK_LIST:
        va_end(ap);
        error(0, "Lava: infernal_return_value() no puede devolver una lista; "
                 "usa infernal_return_list()");
        return;
    case TOK_MAP:
        va_end(ap);
        error(0, "Lava: infernal_return_value() no puede devolver un mapa; "
                 "usa infernal_return_map()");
        return;
    default:
        g_ctx->value = val_make_null();
        break;
    }
    va_end(ap);
    g_ctx->value_set = true;
}

int lava_argc(void) { return g_ctx ? g_ctx->argc : 0; }

static Value lava_arg_at(int index) {
    if (!g_ctx || index < 0 || index >= g_ctx->argc) {
        fprintf(stderr, "Error Lava: índice %d fuera de rango\n", index);
        abort();
    }
    return g_ctx->args[index];
}

int lava_arg_int(int i) { return value_to_c_int(lava_arg_at(i)); }
double lava_arg_float(int i) { return value_to_c_double(lava_arg_at(i)); }
int lava_arg_bool(int i) { return value_to_c_bool(lava_arg_at(i)); }

const char *lava_arg_string(int i) { return lava_value_temp_string(lava_arg_at(i)); }

/* ==================================================================
 * API de listas
 * ================================================================== */

lava_list *lava_arg_list(int index) {
    if (!g_ctx || index < 0 || index >= g_ctx->argc)
        return NULL;
    Value *v = &g_ctx->args[index];
    if (v->type != VAL_LIST)
        return NULL;
    return (lava_list *)v;
}

int lava_list_len(lava_list *l) {
    if (!l)
        return 0;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return 0;
    return v->data.list.count;
}

const char *lava_list_element_type(lava_list *l, int index) {
    if (!l)
        return NULL;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return NULL;
    if (index < 1 || index > v->data.list.count)
        return NULL;
    switch (v->data.list.items[index - 1].type) {
    case VAL_NULL:
        return "null";
    case VAL_INT:
        return "int";
    case VAL_UINT:
        return "uint";
    case VAL_FLOAT:
        return "float";
    case VAL_BOOL:
        return "bool";
    case VAL_STRING:
        return "string";
    case VAL_LIST:
        return "list";
    case VAL_MAP:
        return "map";
    default:
        return NULL;
    }
}

int lava_list_int(lava_list *l, int index) {
    if (!l)
        return 0;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return 0;
    if (index < 1 || index > v->data.list.count)
        return 0;
    Value item = v->data.list.items[index - 1];
    switch (item.type) {
    case VAL_INT:
    case VAL_UINT: {
        int64_t number;
        return value_integer_to_i64(item, &number) && number >= INT_MIN && number <= INT_MAX
                   ? (int)number
                   : 0;
    }
    case VAL_FLOAT:
        if (!isfinite(item.data.fval) || item.data.fval < (double)INT_MIN ||
            item.data.fval > (double)INT_MAX)
            return 0;
        return (int)item.data.fval;
    case VAL_BOOL:
        return item.data.bval ? 1 : 0;
    case VAL_STRING:
        return (int)strtol(item.data.sval ? item.data.sval : "0", NULL, 10);
    default:
        return 0;
    }
}

double lava_list_float(lava_list *l, int index) {
    if (!l)
        return 0.0;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return 0.0;
    if (index < 1 || index > v->data.list.count)
        return 0.0;
    Value item = v->data.list.items[index - 1];
    switch (item.type) {
    case VAL_INT:
    case VAL_UINT:
        return value_integer_to_double(item);
    case VAL_FLOAT:
        return item.data.fval;
    case VAL_BOOL:
        return item.data.bval ? 1.0 : 0.0;
    case VAL_STRING:
        return item.data.sval ? atof(item.data.sval) : 0.0;
    default:
        return 0.0;
    }
}

const char *lava_list_string(lava_list *l, int index) {
    if (!l)
        return NULL;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return NULL;
    if (index < 1 || index > v->data.list.count)
        return NULL;
    return lava_value_temp_string(v->data.list.items[index - 1]);
}

int lava_list_bool(lava_list *l, int index) {
    if (!l)
        return 0;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return 0;
    if (index < 1 || index > v->data.list.count)
        return 0;
    Value item = v->data.list.items[index - 1];
    switch (item.type) {
    case VAL_BOOL:
        return item.data.bval ? 1 : 0;
    case VAL_INT:
    case VAL_UINT:
        return !value_integer_is_zero(item);
    case VAL_FLOAT:
        return item.data.fval != 0.0;
    case VAL_STRING:
        return item.data.sval && item.data.sval[0];
    default:
        return 0;
    }
}

lava_list *lava_list_list(lava_list *l, int index) {
    if (!l)
        return NULL;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return NULL;
    if (index < 1 || index > v->data.list.count)
        return NULL;
    Value *item = &v->data.list.items[index - 1];
    if (item->type != VAL_LIST)
        return NULL;
    return (lava_list *)item; /* prestada, vive dentro del padre */
}

lava_list *lava_list_create(void) {
    Value *v = malloc(sizeof(Value));
    if (!v)
        return NULL;
    *v = val_list_empty();
    return (lava_list *)v;
}

void lava_list_add_int(lava_list *l, int x) {
    if (!l)
        return;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return;
    val_list_append(v, val_int(x));
}

void lava_list_add_float(lava_list *l, double x) {
    if (!l)
        return;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return;
    val_list_append(v, val_float(x));
}

void lava_list_add_string(lava_list *l, const char *s) {
    if (!l)
        return;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return;
    val_list_append(v, val_string(s ? s : ""));
}

void lava_list_add_bool(lava_list *l, int x) {
    if (!l)
        return;
    Value *v = (Value *)l;
    if (v->type != VAL_LIST)
        return;
    val_list_append(v, val_bool(x != 0));
}

void lava_list_add_list(lava_list *l, lava_list *sub) {
    if (!l || !sub)
        return;
    Value *v = (Value *)l;
    Value *s = (Value *)sub;
    if (v->type != VAL_LIST || s->type != VAL_LIST)
        return;
    val_list_append(v, copy_value_secure(*s)); /* copia profunda */
}

void lava_list_free(lava_list *l) {
    if (!l)
        return;
    Value *v = (Value *)l;
    value_free(v);
    free(v);
}

void infernal_return_list(lava_list *l) {
    if (!g_ctx) {
        fprintf(stderr, "Error Lava: infernal_return_list() fuera de una función Lava\n");
        abort();
    }
    if (g_ctx->type_set) {
        fprintf(stderr, "Error Lava: tipo de retorno ya fijado antes de "
                        "infernal_return_list()\n");
        abort();
    }
    if (g_ctx->value_set) {
        fprintf(stderr, "Error Lava: valor de retorno ya fijado\n");
        abort();
    }
    g_ctx->type = TOK_LIST;
    g_ctx->type_set = true;

    if (!l) {
        g_ctx->value = val_list_empty();
    } else {
        Value *v = (Value *)l;
        g_ctx->value = *v; /* transferimos el contenido */
        free(v);           /* liberamos solo el wrapper */
    }
    g_ctx->value_set = true;
}

/* ==================================================================
 * API de mapas
 * ================================================================== */

lava_map *lava_arg_map(int index) {
    if (!g_ctx || index < 0 || index >= g_ctx->argc)
        return NULL;
    Value *v = &g_ctx->args[index];
    if (v->type != VAL_MAP)
        return NULL;
    return (lava_map *)v;
}

/* Lookup interno: devuelve el MapPair o NULL. No copia. */
static MapPair *lava_map_lookup(lava_map *m, const char *key) {
    if (!m || !key)
        return NULL;
    Value *v = (Value *)m;
    if (v->type != VAL_MAP || !v->data.map)
        return NULL;
    MapData *md = v->data.map;
    for (int i = 0; i < md->count; i++) {
        if (strcmp(md->pairs[i].key, key) == 0)
            return &md->pairs[i];
    }
    return NULL;
}

int lava_map_len(lava_map *m) {
    if (!m)
        return 0;
    Value *v = (Value *)m;
    if (v->type != VAL_MAP || !v->data.map)
        return 0;
    return v->data.map->count;
}

const char *lava_map_key_at(lava_map *m, int index) {
    if (!m)
        return NULL;
    Value *v = (Value *)m;
    if (v->type != VAL_MAP || !v->data.map)
        return NULL;
    if (index < 1 || index > v->data.map->count)
        return NULL;
    return v->data.map->pairs[index - 1].key;
}

int lava_map_has(lava_map *m, const char *key) { return lava_map_lookup(m, key) != NULL; }

const char *lava_map_element_type(lava_map *m, const char *key) {
    MapPair *p = lava_map_lookup(m, key);
    if (!p)
        return NULL;
    switch (p->value.type) {
    case VAL_NULL:
        return "null";
    case VAL_INT:
        return "int";
    case VAL_UINT:
        return "uint";
    case VAL_FLOAT:
        return "float";
    case VAL_BOOL:
        return "bool";
    case VAL_STRING:
        return "string";
    case VAL_LIST:
        return "list";
    case VAL_MAP:
        return "map";
    default:
        return NULL;
    }
}

int lava_map_get_int(lava_map *m, const char *key) {
    MapPair *p = lava_map_lookup(m, key);
    if (!p)
        return 0;
    switch (p->value.type) {
    case VAL_INT:
    case VAL_UINT: {
        int64_t number;
        return value_integer_to_i64(p->value, &number) && number >= INT_MIN && number <= INT_MAX
                   ? (int)number
                   : 0;
    }
    case VAL_FLOAT:
        if (!isfinite(p->value.data.fval) || p->value.data.fval < (double)INT_MIN ||
            p->value.data.fval > (double)INT_MAX)
            return 0;
        return (int)p->value.data.fval;
    case VAL_BOOL:
        return p->value.data.bval ? 1 : 0;
    case VAL_STRING:
        return (int)strtol(p->value.data.sval ? p->value.data.sval : "0", NULL, 10);
    default:
        return 0;
    }
}

double lava_map_get_float(lava_map *m, const char *key) {
    MapPair *p = lava_map_lookup(m, key);
    if (!p)
        return 0.0;
    switch (p->value.type) {
    case VAL_INT:
    case VAL_UINT:
        return value_integer_to_double(p->value);
    case VAL_FLOAT:
        return p->value.data.fval;
    case VAL_BOOL:
        return p->value.data.bval ? 1.0 : 0.0;
    case VAL_STRING:
        return p->value.data.sval ? atof(p->value.data.sval) : 0.0;
    default:
        return 0.0;
    }
}

const char *lava_map_get_string(lava_map *m, const char *key) {
    MapPair *p = lava_map_lookup(m, key);
    if (!p)
        return NULL;
    return lava_value_temp_string(p->value);
}

int lava_map_get_bool(lava_map *m, const char *key) {
    MapPair *p = lava_map_lookup(m, key);
    if (!p)
        return 0;
    switch (p->value.type) {
    case VAL_BOOL:
        return p->value.data.bval ? 1 : 0;
    case VAL_INT:
    case VAL_UINT:
        return !value_integer_is_zero(p->value);
    case VAL_FLOAT:
        return p->value.data.fval != 0.0;
    case VAL_STRING:
        return p->value.data.sval && p->value.data.sval[0];
    default:
        return 0;
    }
}

lava_list *lava_map_get_list(lava_map *m, const char *key) {
    MapPair *p = lava_map_lookup(m, key);
    if (!p || p->value.type != VAL_LIST)
        return NULL;
    return (lava_list *)&p->value; /* prestada, vive dentro del mapa */
}

lava_map *lava_map_get_map(lava_map *m, const char *key) {
    MapPair *p = lava_map_lookup(m, key);
    if (!p || p->value.type != VAL_MAP)
        return NULL;
    return (lava_map *)&p->value; /* prestada, vive dentro del mapa */
}

lava_map *lava_map_create(void) {
    Value *v = malloc(sizeof(Value));
    if (!v)
        return NULL;
    *v = val_map_empty();
    return (lava_map *)v;
}

void lava_map_set_int(lava_map *m, const char *key, int x) {
    if (!m || !key)
        return;
    Value *v = (Value *)m;
    if (v->type != VAL_MAP)
        return;
    val_map_set(v, key, val_int(x));
}

void lava_map_set_float(lava_map *m, const char *key, double x) {
    if (!m || !key)
        return;
    Value *v = (Value *)m;
    if (v->type != VAL_MAP)
        return;
    val_map_set(v, key, val_float(x));
}

void lava_map_set_string(lava_map *m, const char *key, const char *s) {
    if (!m || !key)
        return;
    Value *v = (Value *)m;
    if (v->type != VAL_MAP)
        return;
    val_map_set(v, key, val_string(s ? s : ""));
}

void lava_map_set_bool(lava_map *m, const char *key, int x) {
    if (!m || !key)
        return;
    Value *v = (Value *)m;
    if (v->type != VAL_MAP)
        return;
    val_map_set(v, key, val_bool(x != 0));
}

void lava_map_set_list(lava_map *m, const char *key, lava_list *sub) {
    if (!m || !key || !sub)
        return;
    Value *v = (Value *)m;
    Value *s = (Value *)sub;
    if (v->type != VAL_MAP || s->type != VAL_LIST)
        return;
    val_map_set(v, key, copy_value_secure(*s)); /* copia profunda */
}

void lava_map_set_map(lava_map *m, const char *key, lava_map *sub) {
    if (!m || !key || !sub)
        return;
    Value *v = (Value *)m;
    Value *s = (Value *)sub;
    if (v->type != VAL_MAP || s->type != VAL_MAP)
        return;
    val_map_set(v, key, copy_value_secure(*s)); /* copia profunda */
}

void lava_map_delete(lava_map *m, const char *key) {
    if (!m || !key)
        return;
    Value *v = (Value *)m;
    if (v->type != VAL_MAP)
        return;
    val_map_delete(v, key);
}

void lava_map_free(lava_map *m) {
    if (!m)
        return;
    Value *v = (Value *)m;
    value_free(v);
    free(v);
}

void infernal_return_map(lava_map *m) {
    if (!g_ctx) {
        fprintf(stderr, "Error Lava: infernal_return_map() fuera de una función Lava\n");
        abort();
    }
    if (g_ctx->type_set) {
        fprintf(stderr, "Error Lava: tipo de retorno ya fijado antes de "
                        "infernal_return_map()\n");
        abort();
    }
    if (g_ctx->value_set) {
        fprintf(stderr, "Error Lava: valor de retorno ya fijado\n");
        abort();
    }
    g_ctx->type = TOK_MAP;
    g_ctx->type_set = true;

    if (!m) {
        g_ctx->value = val_map_empty();
    } else {
        Value *v = (Value *)m;
        g_ctx->value = *v; /* transferimos el contenido */
        free(v);           /* liberamos solo el wrapper */
    }
    g_ctx->value_set = true;
}

/* ==================================================================
 * API "any" — devolver un Value de cualquier tipo
 * ================================================================== */

void infernal_return_value_raw(Value v) {
    if (!g_ctx) {
        fprintf(stderr, "Error Lava: infernal_return_value_raw() fuera de una función "
                        "Lava\n");
        abort();
    }
    if (g_ctx->type_set || g_ctx->value_set) {
        fprintf(stderr, "Error Lava: valor de retorno ya fijado antes de "
                        "infernal_return_value_raw()\n");
        abort();
    }
    g_ctx->value = copy_value_secure(v);
    g_ctx->type = valtype_to_tokentype(v.type);
    g_ctx->type_set = true;
    g_ctx->value_set = true;
}

/* ==================================================================
 * Helpers UTF-8 para strings
 * ================================================================== */

static size_t utf8_seq_len(unsigned char c) {
    if (c < 0x80)
        return 1;
    if ((c & 0xE0) == 0xC0)
        return 2;
    if ((c & 0xF0) == 0xE0)
        return 3;
    if ((c & 0xF8) == 0xF0)
        return 4;
    return 1;
}

int lava_string_length(const char *s) {
    if (!s)
        return 0;
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if ((*p & 0xC0) != 0x80)
            n++;
        p++;
    }
    return n;
}

const char *lava_string_char(const char *s, int index) {
    if (!g_ctx || !s || index < 1)
        return NULL;

    const unsigned char *p = (const unsigned char *)s;
    int n = 1;
    while (*p && n < index) {
        p += utf8_seq_len(*p);
        n++;
    }
    if (!*p)
        return "";

    size_t len = utf8_seq_len(*p);
    if (len > 4)
        len = 1;
    char *buf = malloc(len + 1);
    if (!buf)
        error(0, "Lava: memoria insuficiente en lava_string_char");
    memcpy(buf, p, len);
    buf[len] = '\0';
    return lava_ctx_store_string(buf);
}

char *lava_string_concat(const char *a, const char *b) {
    if (!a)
        a = "";
    if (!b)
        b = "";
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la > SIZE_MAX - lb - 1)
        return NULL;
    char *buf = malloc(la + lb + 1);
    if (!buf)
        return NULL;
    memcpy(buf, a, la);
    memcpy(buf + la, b, lb + 1);
    return buf;
}

char *lava_string_replace(const char *s, const char *from, const char *to) {
    if (!s)
        s = "";
    if (!from)
        from = "";
    if (!to)
        to = "";
    size_t from_len = strlen(from);
    if (from_len == 0)
        return strdup(s);

    size_t count = 0;
    const char *p = s;
    while ((p = strstr(p, from)) != NULL) {
        count++;
        p += from_len;
    }

    size_t s_len = strlen(s);
    size_t to_len = strlen(to);
    size_t out_len;
    if (to_len >= from_len) {
        size_t diff = to_len - from_len;
        if (count > 0 && diff > (SIZE_MAX - s_len) / count)
            return NULL;
        out_len = s_len + count * diff;
    } else {
        size_t diff = from_len - to_len;
        if (count > 0 && diff * count > s_len)
            return NULL;
        out_len = s_len - count * diff;
    }

    char *result = malloc(out_len + 1);
    if (!result)
        return NULL;

    char *dst = result;
    p = s;
    const char *next;
    while ((next = strstr(p, from)) != NULL) {
        size_t chunk = (size_t)(next - p);
        memcpy(dst, p, chunk);
        dst += chunk;
        memcpy(dst, to, to_len);
        dst += to_len;
        p = next + from_len;
    }
    strcpy(dst, p);
    return result;
}

lava_list *lava_string_split(const char *s, const char *sep) {
    if (!s || !sep || !*sep)
        return NULL;

    size_t sep_len = strlen(sep);
    Value *result = malloc(sizeof(Value));
    if (!result)
        return NULL;
    *result = val_list_empty();

    const char *p = s;
    const char *next;
    while ((next = strstr(p, sep)) != NULL) {
        size_t piece_len = (size_t)(next - p);
        char *piece = malloc(piece_len + 1);
        if (piece) {
            memcpy(piece, p, piece_len);
            piece[piece_len] = '\0';
            val_list_append(result, val_string(piece));
            free(piece);
        }
        p = next + sep_len;
    }
    val_list_append(result, val_string(p));

    return (lava_list *)result;
}

/* ==================================================================
 * Registro (llamado por el .lava)
 * ================================================================== */

int lava_register_fn(const char *name, void (*fn)(void), const char *sig) {
    if (!g_loading_module_path) {
        error(0, "Lava: lava_register_fn() solo puede llamarse durante la carga de un módulo");
    }
    if (!name || !*name || !fn) {
        error(0, "Lava: lava_register_fn() recibió un nombre o función inválidos");
    }

    /*
     * Un módulo Lava SIEMPRE debe cargarse a través de `import` con un
     * nombre de módulo o un alias. Sus funciones se registran solo como
     * "prefijo.funcion", nunca como "funcion" desnuda.
     *
     * Esto evita que dos módulos distintos colisionen al exportar el
     * mismo nombre (p. ej. varios módulos con una función `init()`), y
     * hace explícito en el código Infernal de qué módulo viene cada
     * función: `random.randint(...)` en lugar de `randint(...)`.
     */
    if (!g_loading_prefix || !*g_loading_prefix) {
        error(0,
              "Lava: el módulo '%s' intentó registrar '%s' sin prefijo. "
              "Debe importarse con nombre o alias y exponerse como '%s.%s'.",
              g_loading_module_path ? g_loading_module_path : "<desconocido>", name,
              g_loading_prefix ? g_loading_prefix : "<prefijo>", name);
    }

    if (!sig)
        sig = "";

    if (g_slot_count >= LAVA_MAX_SLOTS) {
        error(0, "Lava: se alcanzó el límite de %d funciones; no se puede registrar '%s'",
              LAVA_MAX_SLOTS, name);
    }

    int nargs = (int)strlen(sig);
    ffi_type **types = NULL;
    if (nargs > 0) {
        types = malloc(sizeof(ffi_type *) * (size_t)nargs);
        if (!types)
            error(0, "Lava: memoria insuficiente para la firma de '%s'", name);
        for (int i = 0; i < nargs; i++) {
            switch (sig[i]) {
            case 'i':
                types[i] = &ffi_type_sint;
                break;
            case 'f':
                types[i] = &ffi_type_double;
                break;
            case 's':
                types[i] = &ffi_type_pointer;
                break;
            case 'b':
                types[i] = &ffi_type_sint;
                break;
            case 'l':
                types[i] = &ffi_type_pointer;
                break;
            case 'm':
                types[i] = &ffi_type_pointer;
                break;
            case 'a':
                types[i] = &ffi_type_pointer;
                break;
            default:
                free(types);
                error(0, "Lava: firma '%s' inválida para '%s'. Solo i, f, s, b, l, m, a.", sig,
                      name);
            }
        }
    }

    LavaEntry *e = calloc(1, sizeof(LavaEntry));
    if (!e) {
        free(types);
        error(0, "Lava: memoria insuficiente al registrar '%s'", name);
    }

    e->name = strdup(name);
    e->module_path = strdup(g_loading_module_path ? g_loading_module_path : "<unknown>");
    e->signature = strdup(sig);
    e->target_fn = fn;
    e->nargs = nargs;
    e->arg_types = types;

    if (!e->name || !e->module_path || !e->signature) {
        free(e->name);
        free(e->module_path);
        free(e->signature);
        free(e->arg_types);
        free(e);
        error(0, "Lava: memoria insuficiente al registrar '%s'", name);
    }

    if (ffi_prep_cif(&e->cif, FFI_DEFAULT_ABI, (unsigned)nargs, &ffi_type_void, types) != FFI_OK) {
        free(e->arg_types);
        free(e->name);
        free(e->qualified_name);
        free(e->signature);
        free(e->module_path);
        free(e);
        error(0, "Lava: ffi_prep_cif falló para '%s'", name);
    }

    /* Construir el nombre prefijado ANTES de tocar g_slots, para que un
     * fallo de malloc no deje un slot huérfano en la tabla. */
    size_t plen = strlen(g_loading_prefix) + 1 + strlen(name) + 1;
    char *prefixed = malloc(plen);
    if (!prefixed) {
        free(e->arg_types);
        free(e->name);
        free(e->qualified_name);
        free(e->signature);
        free(e->module_path);
        free(e);
        error(0, "Lava: memoria insuficiente para registrar '%s'", name);
    }
    snprintf(prefixed, plen, "%s.%s", g_loading_prefix, name);
    e->qualified_name = prefixed;

    int slot = g_slot_count++;
    g_slots[slot] = e;

    extern Value (*lava_thunk_table[LAVA_MAX_SLOTS])(int, Value *);
    Value (*thunk)(int, Value *) = lava_thunk_table[slot];

    /* Solo se registra el nombre con prefijo; el nombre desnudo no se expone. */
    func_register_builtin(e->qualified_name, thunk);
    return 0;
}

/* ==================================================================
 * Thunks
 * ================================================================== */

static Value lava_dispatch(int slot, int argc, Value *args);

#define LAVA_THUNK_LIST(X)                                                                                         \
    X(0)                                                                                                           \
    X(1)                                                                                                           \
    X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9) X(10) X(11) X(12) X(13) X(14) X(15) X(16) X(17) X(18)                  \
        X(19) X(20) X(21) X(22) X(23) X(24) X(25) X(26) X(27) X(28) X(29) X(30) X(31) X(32) X(33)                  \
            X(34) X(35) X(36) X(37) X(38) X(39) X(40) X(41) X(42) X(43) X(44) X(45) X(46) X(47)                    \
                X(48) X(49) X(50) X(51) X(52) X(53) X(54) X(55) X(56) X(57) X(58) X(59) X(60)                      \
                    X(61) X(62) X(63) X(64) X(65) X(66) X(67) X(68) X(69) X(70) X(71) X(72) X(73)                  \
                        X(74) X(75) X(76) X(77) X(78) X(79) X(80) X(81) X(82) X(83) X(84) X(85)                    \
                            X(86) X(87) X(88) X(89) X(90) X(91) X(92) X(93) X(94) X(95) X(96) X(                   \
                                97) X(98) X(99) X(100) X(101) X(102) X(103) X(104) X(105) X(106)                   \
                                X(107) X(108) X(109) X(110) X(111) X(112) X(113) X(114) X(115) X(                  \
                                    116) X(117) X(118) X(119) X(120) X(121) X(122) X(123) X(124)                   \
                                    X(125) X(126) X(127) X(128) X(129) X(130) X(131) X(132) X(133)                 \
                                        X(134) X(135) X(136) X(137) X(138) X(139) X(140) X(141) X(                 \
                                            142) X(143) X(144) X(145) X(146) X(147) X(148) X(149) X(150) X(151)    \
                                            X(152) X(153) X(154) X(                                                \
                                                155) X(156) X(157) X(158) X(159)                                   \
                                                X(160) X(161) X(162) X(                                            \
                                                    163) X(164) X(165) X(166) X(167)                               \
                                                    X(168) X(169) X(170) X(                                        \
                                                        171) X(172) X(173) X(174) X(175)                           \
                                                        X(176) X(177) X(178) X(                                    \
                                                            179) X(180) X(181) X(182) X(183)                       \
                                                            X(184) X(185) X(186) X(                                \
                                                                187) X(188) X(189) X(190) X(191)                   \
                                                                X(192) X(193) X(194) X(                            \
                                                                    195) X(196) X(197) X(198) X(199)               \
                                                                    X(200) X(201) X(202) X(                        \
                                                                        203) X(204) X(205) X(206) X(207)           \
                                                                        X(208) X(209) X(210) X(                    \
                                                                            211) X(212) X(213) X(214) X(215)       \
                                                                            X(216) X(217) X(218) X(                \
                                                                                219) X(220) X(221) X(222) X(223)   \
                                                                                X(224) X(225) X(226) X(            \
                                                                                    227) X(228) X(229) X(230)      \
                                                                                    X(231) X(232) X(233) X(        \
                                                                                        234) X(235) X(236) X(237)  \
                                                                                        X(238) X(239) X(240) X(    \
                                                                                            241) X(242) X(243)     \
                                                                                            X(244) X(245) X(       \
                                                                                                246) X(247) X(248) \
                                                                                                X(249) X(250) X(   \
                                                                                                    251) X(252)    \
                                                                                                    X(253) X(      \
                                                                                                        254)       \
                                                                                                        X(255)

#define LAVA_DEFINE_THUNK(N)                                                                       \
    static Value lava_thunk_##N(int argc, Value *args) { return lava_dispatch(N, argc, args); }
LAVA_THUNK_LIST(LAVA_DEFINE_THUNK)
#undef LAVA_DEFINE_THUNK

#define LAVA_THUNK_PTR(N) lava_thunk_##N,
Value (*lava_thunk_table[LAVA_MAX_SLOTS])(int, Value *) = {LAVA_THUNK_LIST(LAVA_THUNK_PTR)};
#undef LAVA_THUNK_PTR

/* ==================================================================
 * Dispatch real
 * ================================================================== */

static Value lava_dispatch(int slot, int argc, Value *args) {
    if (slot < 0 || slot >= LAVA_MAX_SLOTS || !g_slots[slot]) {
        error(0, "Error interno Lava: slot %d no registrado", slot);
    }
    LavaEntry *e = g_slots[slot];

    if (argc != e->nargs) {
        error(0, "Lava: '%s' espera %d argumento(s), recibió %d", e->name, e->nargs, argc);
    }

    jmp_buf saved_env;
    memcpy(&saved_env, &exception_env, sizeof(jmp_buf));
    int saved_raised = exception_raised;

    void *volatile storage = NULL;
    void **volatile values = NULL;
    /* ctx en el heap: un local en la pila modificado entre setjmp y
     * longjmp queda con valor indeterminado al volver de setjmp. El
     * heap no se ve afectado por longjmp, así que ahí está seguro. */
    LavaCtx *ctx = malloc(sizeof(*ctx));
    if (!ctx)
        error(0, "Lava: memoria insuficiente al preparar la llamada");
    memset(ctx, 0, sizeof(*ctx));
    LavaCtx *saved_ctx = g_ctx;
    const char *err_msg = NULL;
    char err_buf[512];

    if (setjmp(exception_env) != 0) {
        lava_ctx_free_temp_strings(ctx);
        free((void *)values);
        free((void *)storage);
        free(ctx);
        g_ctx = saved_ctx;
        memcpy(&exception_env, &saved_env, sizeof(jmp_buf));
        exception_raised = saved_raised;
        longjmp(exception_env, 1);
    }

    if (e->nargs > 0) {
        values = malloc(sizeof(void *) * (size_t)e->nargs);
        storage = calloc((size_t)e->nargs, LAVA_ARG_SLOT);
        if (!values || !storage)
            err_msg = "Lava: memoria insuficiente";
    }

    if (!err_msg) {
        for (int i = 0; i < e->nargs; i++) {
            values[i] = (char *)storage + (size_t)i * LAVA_ARG_SLOT;
            switch (e->signature[i]) {
            case 'i':
                *(int *)values[i] = value_to_c_int(args[i]);
                break;
            case 'f':
                *(double *)values[i] = value_to_c_double(args[i]);
                break;
            case 'b':
                *(int *)values[i] = value_to_c_bool(args[i]);
                break;

            case 'l':
                /* Pasamos la dirección del Value en args[]. Vive
                 * durante toda la llamada, así que es seguro desde
                 * dentro de la función Lava. */
                *(Value **)values[i] = (args[i].type == VAL_LIST) ? &args[i] : NULL;
                break;

            case 'm':
                /* Igual que 'l' pero para mapas. */
                *(Value **)values[i] = (args[i].type == VAL_MAP) ? &args[i] : NULL;
                break;

            case 'a':
                /* "any": pasamos &args[i] sin comprobar el tipo.
                 * La función Lava se encarga de inspeccionarlo. */
                *(Value **)values[i] = &args[i];
                break;

            case 's': {
                if (args[i].type == VAL_STRING) {
                    *(const char **)values[i] = args[i].data.sval ? args[i].data.sval : "";
                } else {
                    /* Buffer inline tras el puntero. */
                    char *s = (char *)values[i] + sizeof(void *);
                    switch (args[i].type) {
                    case VAL_INT:
                    case VAL_UINT: {
                        char *number = bigint_to_string(value_as_bigint(args[i]));
                        snprintf(s, LAVA_ARG_SLOT - sizeof(void *), "%s", number ? number : "0");
                        free(number);
                        break;
                    }
                    case VAL_FLOAT:
                        snprintf(s, LAVA_ARG_SLOT - sizeof(void *), "%g", args[i].data.fval);
                        break;
                    case VAL_BOOL:
                        snprintf(s, LAVA_ARG_SLOT - sizeof(void *), "%s",
                                 args[i].data.bval ? "true" : "false");
                        break;
                    default:
                        s[0] = '\0';
                        break;
                    }
                    *(const char **)values[i] = s;
                }
                break;
            }
            default:
                *(int *)values[i] = 0;
                break;
            }
        }
    }

    Value result = val_make_null();
    if (!err_msg) {
        ctx->argc = argc;
        ctx->args = args;
        g_ctx = ctx;

        ffi_call(&e->cif, (void (*)(void))e->target_fn, NULL, values);

        g_ctx = saved_ctx;

        if (!ctx->type_set) {
            snprintf(err_buf, sizeof(err_buf),
                     "Lava: '%s' no llamó a infernal_return_type(), "
                     "infernal_return_list(), infernal_return_map() "
                     "ni infernal_return_value_raw()",
                     e->name);
            err_msg = err_buf;
        } else if (ctx->value_set) {
            result = ctx->value;
        } else {
            switch (ctx->type) {
            case TOK_INT:
                result = val_int(0);
                break;
            case TOK_UINT:
                result = val_uint(0);
                break;
            case TOK_FLOAT:
                result = val_float(0.0);
                break;
            case TOK_BOOL:
                result = val_bool(false);
                break;
            case TOK_STRING:
                result = val_string("");
                break;
            case TOK_LIST:
                result = val_list_empty();
                break;
            case TOK_MAP:
                result = val_map_empty();
                break;
            default:
                result = val_make_null();
                break;
            }
        }
    }

    lava_ctx_free_temp_strings(ctx);
    free((void *)values);
    free((void *)storage);
    free(ctx);

    memcpy(&exception_env, &saved_env, sizeof(jmp_buf));
    exception_raised = saved_raised;

    if (err_msg)
        error(0, "%s", err_msg);
    return result;
}

/* ==================================================================
 * Carga de módulos
 * ================================================================== */

/*
 * Inicializa un handle ya abierto: registra el handle en g_handles,
 * llama a infernal_lava_register() con el prefijo activo, y maneja los
 * errores con longjmp.
 *
 * `display_path` se usa solo para mensajes de error y para el campo
 * informativo `module_path` de cada LavaEntry. Para módulos embebidos
 * será algo como "<embedded:make>".
 *
 * Si algo falla, hace dlclose(h) y devuelve 0. Si reg() lanza un error
 * via longjmp, se restaura el estado de carga y se re-propaga.
 */
static int lava_init_handle(void *h, const char *display_path, const char *prefix,
                            int backing_fd) {
    if (lava_module_loaded(display_path, prefix)) {
        dlclose(h);
        if (backing_fd >= 0)
            close(backing_fd);
        return 1;
    }

    void (*reg)(void) = (void (*)(void))dlsym(h, "infernal_lava_register");
    if (!reg) {
        fprintf(stderr,
                "Lava: '%s' no exporta infernal_lava_register() "
                "(¿olvidaste LAVA_MODULE?)\n",
                display_path);
        dlclose(h);
        if (backing_fd >= 0)
            close(backing_fd);
        return 0;
    }

    LavaHandle *entry = calloc(1, sizeof(LavaHandle));
    if (!entry) {
        dlclose(h);
        if (backing_fd >= 0)
            close(backing_fd);
        error(0, "Lava: memoria insuficiente al registrar el módulo '%s'", display_path);
    }
    entry->path = lava_canonical_path(display_path);
    entry->prefix = strdup(prefix ? prefix : "");
    if (!entry->path || !entry->prefix) {
        free(entry->path);
        free(entry->prefix);
        free(entry);
        dlclose(h);
        if (backing_fd >= 0)
            close(backing_fd);
        error(0, "Lava: memoria insuficiente al registrar el módulo '%s'", display_path);
    }
    entry->handle = h;
    entry->backing_fd = backing_fd;
    entry->next = g_handles;
    g_handles = entry;

    const char *saved_path = g_loading_module_path;
    const char *saved_prefix = g_loading_prefix;
    g_loading_module_path = display_path;
    g_loading_prefix = prefix;

    /* Si la inicialización del módulo lanza un error vía longjmp,
     * restauramos el estado de carga antes de re-propagar el error.
     * Sin esto, un módulo que falle dejaría g_loading_module_path
     * apuntando a un buffer muerto y el siguiente módulo lo heredaría. */
    jmp_buf saved_env;
    memcpy(&saved_env, &exception_env, sizeof(jmp_buf));
    int saved_raised = exception_raised;

    int slot_start = g_slot_count;
    if (setjmp(exception_env) != 0) {
        int slot_end = g_slot_count;

        /* Deshacer únicamente las funciones que registró este módulo. */
        for (int i = slot_start; i < slot_end; i++) {
            LavaEntry *loaded_entry = g_slots[i];
            if (!loaded_entry)
                continue;
            func_unregister_builtin(loaded_entry->qualified_name);
            free(loaded_entry->name);
            free(loaded_entry->module_path);
            free(loaded_entry->qualified_name);
            free(loaded_entry->signature);
            free(loaded_entry->arg_types);
            free(loaded_entry);
            g_slots[i] = NULL;
        }
        g_slot_count = slot_start;

        LavaHandle **link = &g_handles;
        while (*link && *link != entry)
            link = &(*link)->next;
        if (*link == entry)
            *link = entry->next;

        g_loading_module_path = saved_path;
        g_loading_prefix = saved_prefix;
        dlclose(h);
        if (backing_fd >= 0)
            close(backing_fd);
        free(entry->path);
        free(entry->prefix);
        free(entry);

        memcpy(&exception_env, &saved_env, sizeof(jmp_buf));
        exception_raised = saved_raised;
        longjmp(exception_env, 1);
    }

    reg();

    g_loading_module_path = saved_path;
    g_loading_prefix = saved_prefix;

    memcpy(&exception_env, &saved_env, sizeof(jmp_buf));
    exception_raised = saved_raised;
    entry->loaded = true;
    return 1;
}

/* Carga un módulo Lava desde una ruta en disco. */
static int lava_load_from_path(const char *path, const char *prefix) {
    if (lava_module_loaded(path, prefix))
        return 1;

    /* dlopen() interpreta los nombres sin '/' como nombres de biblioteca
     * (busca en LD_LIBRARY_PATH, /usr/lib, etc.), no como rutas relativas
     * al directorio actual. Un "sqlite.lava" del cwd falla con
     * "cannot open shared object file: No such file or directory" aunque
     * el archivo exista y sea un .so válido. Prependemos "./" cuando el
     * path no contiene ninguna barra. */
    char dl_buf[PATH_MAX];
    const char *dl_path = path;
    if (!strchr(path, '/')) {
        snprintf(dl_buf, sizeof(dl_buf), "./%s", path);
        dl_path = dl_buf;
    }

    void *h = dlopen(dl_path, RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        fprintf(stderr, "Lava: dlopen('%s') falló: %s\n", dl_path, dlerror());
        return 0;
    }
    return lava_init_handle(h, path, prefix, -1);
}

/*
 * Carga un módulo Lava desde memoria.
 *
 * En Linux usamos memfd_create() + /proc/self/fd/N para evitar escribir
 * NUNCA a disco: el kernel respalda el contenido en memoria anónima y
 * expone un "archivo" virtual que dlopen() puede mapear. Mantenemos el fd
 * abierto hasta descargar el módulo para que cada /proc/self/fd/N sea una
 * ruta única y glibc no reutilice accidentalmente el módulo anterior.
 *
 * En otros sistemas (macOS, BSD) caemos a un tempfile efímero en /tmp
 * que se desenlaza inmediatamente después de dlopen() para que el
 * sistema lo recoja al cerrar el proceso.
 */
static int lava_load_from_memory(const unsigned char *data, size_t len, const char *name,
                                 const char *prefix) {
    char display[160];
    snprintf(display, sizeof(display), "<embedded:%s>", name ? name : "?");
    if (lava_module_loaded(display, prefix))
        return 1;
#if defined(__linux__) && defined(SYS_memfd_create)
    int fd = (int)syscall(SYS_memfd_create, "infernal_lava", MFD_CLOEXEC);
    if (fd >= 0) {
        /* Escribir todos los bytes. */
        size_t off = 0;
        int write_err = 0;
        while (off < len) {
            ssize_t w = write(fd, data + off, len - off);
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                write_err = 1;
                break;
            }
            off += (size_t)w;
        }

        if (!write_err) {
            char path[64];
            snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
            void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
            if (h) {
                /* Mantener abierto el fd hace que el siguiente memfd reciba
                 * otro número. Si se cerrase aquí, glibc podría reutilizar
                 * /proc/self/fd/3 y dlopen devolvería el módulo anterior. */
                return lava_init_handle(h, display, prefix, fd);
            }

            fprintf(stderr, "Lava: dlopen('%s') desde memoria falló: %s\n", path, dlerror());
            close(fd);
            return 0;
        }

        close(fd);
        /* Si falló la escritura, intentamos el fallback portable. */
    }
#endif

    /* Fallback portable: tempfile efímero desenlazado tras dlopen(). */
    char tmpl[] = "/tmp/infernal_lava_XXXXXX";
    int fallback_fd = mkstemp(tmpl);
    if (fallback_fd < 0)
        return 0;

    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fallback_fd, data + off, len - off);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            close(fallback_fd);
            unlink(tmpl);
            return 0;
        }
        off += (size_t)w;
    }
    close(fallback_fd);

    void *h = dlopen(tmpl, RTLD_NOW | RTLD_LOCAL);
    int ok = h ? lava_init_handle(h, display, prefix, -1) : 0;
    if (!h)
        fprintf(stderr, "Lava: dlopen('%s') desde memoria falló: %s\n", display, dlerror());
    /* El .so ya está mapeado en memoria; el archivo puede borrarse. */
    unlink(tmpl);
    return ok;
}

static void append_tried(char *tried, size_t tried_size, size_t *used, const char *path) {
    if (!tried || tried_size == 0)
        return;
    if (*used >= tried_size - 1)
        return;
    int n = snprintf(tried + *used, tried_size - *used, "        %s\n", path);
    if (n > 0)
        *used += (size_t)n;
}

static int try_load_at(const char *path, const char *prefix, char *tried, size_t tried_size,
                       size_t *used) {
    append_tried(tried, tried_size, used, path);

    if (lava_module_loaded(path, prefix))
        return 1;

    if (access(path, R_OK) != 0)
        return 0;

    /* No intentar dlopen() sobre archivos que no sean ELF. Un .fire u
     * otro archivo de texto acabaría en "invalid ELF header" impreso a
     * stderr, aunque el import se resuelva por la vía del parser .fire. */
    FILE *probe = fopen(path, "rb");
    if (!probe)
        return 0;
    unsigned char magic[4];
    size_t n = fread(magic, 1, sizeof(magic), probe);
    fclose(probe);
    if (n != sizeof(magic) || memcmp(magic,
                                     "\x7f"
                                     "ELF",
                                     4) != 0)
        return 0;

    return lava_load_from_path(path, prefix);
}

/*
 * Busca `name` como librería Lava. Orden de prioridad:
 *
 *   1. Módulo EMBEBIDO en el binario (carga desde memoria, sin I/O).
 *   2. ~/.infernal/lava/<name>.lava  (módulo del usuario).
 *   3. /usr/share/infernal/lava/<name>.lava  (módulo del sistema).
 *
 * `name` puede contener subdirectorios (p. ej. "build/lava/ejemplo.lava");
 * simplemente se usa tal cual dentro del directorio base, y se le
 * añade siempre la extensión ".lava".
 */
int lava_try_import(const char *name, const char *prefix, char *tried, size_t tried_size) {
    if (tried && tried_size > 0)
        tried[0] = '\0';
    if (!name || !*name)
        return 0;

    char path[PATH_MAX];
    size_t used = 0;
    const char *home = getenv("HOME");
    const char *use_prefix = prefix ? prefix : name;

    /* 1. Módulo embebido: máxima prioridad, cero I/O a disco. */
    {
        const unsigned char *emb_data = NULL;
        size_t emb_size = 0;
        if (embedded_lava_find(name, &emb_data, &emb_size)) {
            if (tried && tried_size > 0) {
                append_tried(tried, tried_size, &used, "<embedded>");
            }
            if (lava_load_from_memory(emb_data, emb_size, name, use_prefix))
                return 1;
        }
    }

    /* 2. Módulo del usuario. */
    if (home && *home) {
        snprintf(path, sizeof(path), "%s/.infernal/lava/%s.lava", home, name);
        if (try_load_at(path, use_prefix, tried, tried_size, &used))
            return 1;
    }

    /* 3. Módulo del sistema. */
    snprintf(path, sizeof(path), "/usr/share/infernal/lava/%s.lava", name);
    if (try_load_at(path, use_prefix, tried, tried_size, &used))
        return 1;

    return 0;
}

/*
 * Carga desde una RUTA concreta (para imports entre comillas).
 * Prueba la ruta tal cual y, si no termina en ".lava", también con la
 * extensión añadida.
 *
 * Nota: a diferencia de lava_try_import, aquí NO consultamos la tabla
 * embebida, porque el usuario ha especificado una ruta explícita y debe
 * respetarse tal cual.
 */
int lava_try_import_path(const char *path, const char *prefix, char *tried, size_t tried_size) {
    if (tried && tried_size > 0)
        tried[0] = '\0';
    if (!path || !*path)
        return 0;

    size_t used = 0;
    char buf[PATH_MAX];
    const char *use_prefix = prefix ? prefix : path;

    size_t plen = strlen(path);
    int has_ext = (plen >= 5 && strcmp(path + plen - 5, ".lava") == 0);

    if (has_ext) {
        snprintf(buf, sizeof(buf), "%s", path);
        return try_load_at(buf, use_prefix, tried, tried_size, &used);
    }

    snprintf(buf, sizeof(buf), "%s", path);
    if (try_load_at(buf, use_prefix, tried, tried_size, &used))
        return 1;

    snprintf(buf, sizeof(buf), "%s.lava", path);
    if (try_load_at(buf, use_prefix, tried, tried_size, &used))
        return 1;

    return 0;
}

void lava_cleanup(void) {
    g_ctx = NULL;
    g_loading_module_path = NULL;
    g_loading_prefix = NULL;
    while (g_handles) {
        LavaHandle *h = g_handles;
        g_handles = h->next;
        if (h->handle)
            dlclose(h->handle);
        if (h->backing_fd >= 0)
            close(h->backing_fd);
        free(h->path);
        free(h->prefix);
        free(h);
    }
    for (int i = 0; i < g_slot_count; i++) {
        LavaEntry *e = g_slots[i];
        if (!e)
            continue;
        free(e->name);
        free(e->qualified_name);
        free(e->signature);
        free(e->module_path);
        free(e->arg_types);
        free(e);
        g_slots[i] = NULL;
    }
    g_slot_count = 0;
}

int lava_current_line(void) { return current_eval_line; }
