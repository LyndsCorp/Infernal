/*
 * Infernal: el intérprete de Aro Infernal.
 * Copyright (C) 2026, David Baña Szymaniak
 * Este software se distribuye bajo la licencia Apache 2.0
 * Código fuente de Infernal: runtime/globals.h
// */

#ifndef RUNTIME_GLOBALS_H
#define RUNTIME_GLOBALS_H

#include "core/types.h"
#include "runtime/scope.h"

/* --- Control flow constants ------------------------------ */
#define CF_NONE        0
#define CF_RETURN      1
#define CF_BREAK       2
#define CF_CONTINUE    3
#define CF_REPEAT_LINE 4

/* --- Global scopes ---------------------------------------- */
extern Scope *global_scope;
extern Scope *super_global_scope;
extern Scope *current_scope;

/* --- Function table -------------------------------------- */
typedef struct FuncEntry {
    char *name;
    FuncObject *obj;
    /* NULL para funciones del script principal y builtins. Los Fire usan
     * el alias del import como module; exported distingue global function. */
    char *module;
    bool exported;
    struct FuncEntry *next;
    struct FuncEntry *hash_next;
} FuncEntry;

extern FuncEntry *func_table;
extern FuncEntry *super_func_table;

void func_register(const char *name, ASTNode *def);
void func_register_builtin(const char *name, BuiltinFunc fn);
void func_unregister_builtin(const char *name);
void func_register_global(const char *name, ASTNode *def);
FuncObject *func_lookup(const char *name);
FuncObject *func_lookup_call(const char *name, const char *caller_module);

/* --- Import prefix y límite de iteraciones --------------- */
extern char *current_import_prefix;
extern int max_loop_iterations;
extern bool command_fail_error;
extern int max_string_len;

/* --- Error y control de flujo ----------------------------- */
extern jmp_buf exception_env;
extern int exception_raised;
extern char exception_msg[4096];
extern char **source_lines;
extern int source_line_count;
extern int control_flow;
extern Value return_value;

/* --- Argumentos del script -------------------------------- */
extern int script_argc;
extern char **script_argv;

/* --- Repeat line target ----------------------------------- */
extern int repeat_line_target;

/* --- Directorio del script y archivo actual --------------- */
extern char *script_dir;
extern char *current_source_file;

/* --- Shell configurado para ejecutar comandos del sistema -- */
extern char *infernal_shell;
void load_infernal_config(void);
void show_shell_info(void);

extern int current_eval_line;
extern int flags_arg_index;

/* --- Registro de modos de flags definidos ------------------ */
#define MAX_FLAGS_MODES 256
extern int defined_flags_modes[MAX_FLAGS_MODES];  /* 1 si el modo ya fue definido */

#endif
