#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <errno.h>
#include <ctype.h>

#include "lexer.h"
#include "parser.h"
#include "executor.h"
#include "jobs.h"
#include "ast.h"
#include "builtins.h"
#include "repl.h"

enum { LINE_CAP = 8192 };

int   is_interactive = 0;
int   shell_last_status = 0;
pid_t shell_process_pid = 0;
static void on_sigint(int sig) {
    (void)sig;
}

static void shell_setup(void) {
    is_interactive = isatty(STDIN_FILENO);
    if (is_interactive) {
        pid_t pg = getpid();
        fprintf(stderr, "DEBUG: pid=%d pgrp=%d\n", pg, getpgrp());
        if (setpgid(pg, pg) < 0) perror("Ash: setpgid");
        fprintf(stderr, "DEBUG: after setpgid pgrp=%d\n", getpgrp());
        if (tcsetpgrp(STDIN_FILENO, pg) < 0) perror("Ash: tcsetpgrp");
        fprintf(stderr, "DEBUG: tty pgrp=%d\n", tcgetpgrp(STDIN_FILENO));

        signal(SIGQUIT, SIG_IGN);
        signal(SIGTSTP, SIG_IGN);
        signal(SIGTTIN, SIG_IGN);
        signal(SIGTTOU, SIG_IGN);
	struct sigaction sa = {0};
	sa.sa_handler = on_sigint;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, NULL);		
    }
}
/* Выполнить одну строку: лексер → парсер → executor.
   Возвращает: 0 ok, 2 syntax error, иначе код возврата. */
static int eval_line(char *line, int dump_tok, int dump_ast) {
    char *copy = strdup(line);
    int len = (int)strlen(copy);
    if (len > 0 && copy[len - 1] == '\n') copy[len - 1] = '\0';

    jobs_reap();
    
        /* Пропускаем ведущие пробелы/табы: строка из одних пробелов
       или "   # чтото" — пустая команда, ничего не делаем. */
    const char *scan = copy;
    while (*scan == ' ' || *scan == '\t') scan++;
    if (*scan == '\0' || *scan == '#') { free(copy); return 0; }
    Lexer lx = lexer_new(line);
    TokVec tv = lex_scan(&lx);
    if (lx.failed || !tv.items) { free(copy); return 2; }

    if (dump_tok) {
        tokens_dump(&tv);
        tokvec_free(&tv);
        free(copy);
        return 0;
    }

    Parser p = parser_new(&tv);
    CmdNode *ast = parser_run(&p);
    if (p.failed || !ast) {
        tokvec_free(&tv);
        free(copy);
        return 2;
    }

    if (dump_ast) ast_dump(ast, 0);

    if (dump_tok || dump_ast) {
        ast_free(ast);
        tokvec_free(&tv);
        free(copy);
        return 0;
    }

    int st = run_node(ast, 0, copy);
    tokvec_free(&tv);
    ast_free(ast);
    free(copy);
    return st;
}

/* Выполнить текст из -c: разбить по \n, склеить продолжения. */
static int eval_text(const char *text) {
    char buf[LINE_CAP] = "";
    size_t used = 0;
    const char *cur = text;

    while (*cur) {
        const char *nl = strchr(cur, '\n');
        size_t part = nl ? (size_t)(nl - cur) + 1 : strlen(cur);
        if (used + part >= sizeof(buf)) {
            fprintf(stderr, "ash: line too long\n");
            return 2;
        }
        memcpy(buf + used, cur, part);
        used += part;
        buf[used] = '\0';
        cur += part;

        while (line_needs_more(buf)) {
            if (line_unfold(buf)) used = strlen(buf);
            if (*cur == '\0') {
                eval_line(buf, 0, 0);
                return 2;
            }
            nl = strchr(cur, '\n');
            part = nl ? (size_t)(nl - cur) + 1 : strlen(cur);
            if (used + part >= sizeof(buf)) return 2;
            memcpy(buf + used, cur, part);
            used += part;
            buf[used] = '\0';
            cur += part;
        }

        int st = eval_line(buf, 0, 0);
        if (st == 2) return 2;
        shell_last_status = st;
        buf[0] = '\0';
        used = 0;
    }

    if (used != 0) {
        if (line_needs_more(buf)) { eval_line(buf, 0, 0); return 2; }
        int st = eval_line(buf, 0, 0);
        if (st == 2) return 2;
        shell_last_status = st;
    }
    return shell_last_status;
}

int main(int argc, char *argv[]) {
    int dump_tok = 0, dump_ast = 0;
    char *cmd = NULL;

    /* Флаги: -T/--tokens/--dump-tokens, -A/--tree/--dump-ast, -c. */
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "-T") == 0 ||
            strcmp(argv[i], "--tokens") == 0 ||
            strcmp(argv[i], "--dump-tokens") == 0) {
            dump_tok = 1;
        } else if (strcmp(argv[i], "-A") == 0 ||
                   strcmp(argv[i], "--tree") == 0 ||
                   strcmp(argv[i], "--dump-ast") == 0) {
            dump_ast = 1;
        } else if (strcmp(argv[i], "-c") == 0) {
            if (i + 1 < argc) { cmd = argv[++i]; }
            else { fprintf(stderr, "Ash: -c needs arg\n"); return 1; }
        }
    }
    shell_process_pid = getpid();
    if (cmd || dump_tok || dump_ast) is_interactive = 0;
    else shell_setup();

    if (cmd) {
        if (dump_tok || dump_ast) return eval_line(cmd, dump_tok, dump_ast);
        return eval_text(cmd);
    }

    if (dump_tok || dump_ast) {
        char full[LINE_CAP] = "";
        char buf[2048];
        while (fgets(buf, sizeof(buf), stdin)) strcat(full, buf);
        return eval_line(full, dump_tok, dump_ast);
    }

    char full[LINE_CAP];
    while (1) {
        int r = line_read(full, sizeof(full), 0);
        if (r == 0) {
            if (is_interactive) {
                char *ea[] = {"exit", NULL};
                if (builtin_exit(ea) != 0) continue;
            }
            return shell_last_status;
        }
        if (r < 0) return 1;

        while (line_needs_more(full)) {
            line_unfold(full);
            char next[2048];
            r = line_read(next, sizeof(next), 1);
            if (r <= 0) {
                if (!is_interactive) { eval_line(full, 0, 0); return 2; }
                fprintf(stderr, "ash: incomplete command\n");
                full[0] = '\0';
                break;
            }
            size_t used = strlen(full), nl = strlen(next);
            if (used + nl >= sizeof(full)) {
                fprintf(stderr, "ash: line too long\n");
                full[0] = '\0';
                break;
            }
            memcpy(full + used, next, nl + 1);
        }

        if (full[0] != '\0') {
            int st = eval_line(full, 0, 0);
            if (st == 2 && !is_interactive) return 2;
            shell_last_status = st;
        }
    }
}
