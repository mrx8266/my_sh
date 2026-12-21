#pragma once
#include <stdlib.h>

typedef int (*builtin_fn)(char **argv);

typedef struct {
    char      *name;
    builtin_fn fn;
} Builtin;

int builtin_cd(char **argv);
int builtin_exit(char **argv);
int builtin_exec(char **argv);
int builtin_pwd(char **argv);
int builtin_echo(char **argv);
int builtin_help(char **argv);
int builtin_jobs(char **argv);
int builtin_fg(char **argv);
int builtin_bg(char **argv);
int builtin_kill(char **argv);
int builtin_wait(char **argv);
int builtin_umask(char **argv);
int builtin_disown(char **argv);
int builtin_clear(char **argv);   /* новый */

extern Builtin builtins[];
int run_builtin(char **argv);
int is_builtin(const char *name);
