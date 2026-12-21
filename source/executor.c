#include "executor.h"
#include "builtins.h"
#include "jobs.h"
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <signal.h>
#include <errno.h>


extern int is_interactive;
extern int shell_last_status;

/* Сбросить обработчики сигналов на дефолтные — вызывается в ребёнке
   после fork, чтобы Ctrl+C убивал команду, а не игнорировался. */
void signals_reset(void) {
    signal(SIGINT,  SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    signal(SIGTSTP, SIG_DFL);
    signal(SIGTTIN, SIG_DFL);
    signal(SIGTTOU, SIG_DFL);
}

/* Взять терминал под управление группы pgid. На время вызова
   игнорируем SIGTTOU, иначе ядро шлёт сигнал при смене foreground-группы. */
static int tty_grab(pid_t pgid) {
    if (!isatty(STDIN_FILENO)) return 0;

    struct sigaction old, ign = {0};
    ign.sa_handler = SIG_IGN;
    sigemptyset(&ign.sa_mask);
    if (sigaction(SIGTTOU, &ign, &old) < 0) return 0;

    int ok = (tcsetpgrp(STDIN_FILENO, pgid) == 0);
    sigaction(SIGTTOU, &old, NULL);
    return ok;
}

static void tty_grab_child(pid_t pgid, int has_tty) {
    if (!has_tty) return;
    if (signal(SIGTTOU, SIG_IGN) != SIG_ERR) {
        tcsetpgrp(STDIN_FILENO, pgid);
        signal(SIGTTOU, SIG_DFL);
    }
}

static void tty_restore(int had) {
    if (!had) return;
    struct sigaction old, ign = {0};
    ign.sa_handler = SIG_IGN;
    sigemptyset(&ign.sa_mask);
    if (sigaction(SIGTTOU, &ign, &old) == 0) {
        tcsetpgrp(STDIN_FILENO, getpgrp());
        sigaction(SIGTTOU, &old, NULL);
    }
}

/* Применить список перенаправлений слева направо. */
static int redirects_apply(CmdNode *list) {
    for (CmdNode *cur = list; cur && cur->kind == CMD_REDIRECT; cur = cur->redirect.next) {
        int target, flags;
        RedirectKind k = cur->redirect.rkind;

        if (k == RD_IN)          { target = STDIN_FILENO;  flags = O_RDONLY; }
        else if (k == RD_OUT)    { target = STDOUT_FILENO; flags = O_WRONLY | O_CREAT | O_TRUNC; }
        else if (k == RD_APPEND) { target = STDOUT_FILENO; flags = O_WRONLY | O_CREAT | O_APPEND; }
        else if (k == RD_RW)     { target = STDIN_FILENO;  flags = O_RDWR | O_CREAT; }
        else if (k == RD_BOTH_OUT)    { target = STDERR_FILENO; flags = O_WRONLY | O_CREAT | O_TRUNC; }
        else                          { target = STDERR_FILENO; flags = O_WRONLY | O_CREAT | O_APPEND; }

        int fd = open(cur->redirect.path, flags, 0666);
        if (fd < 0) {
            fprintf(stderr, "ash: %s: %s\n", cur->redirect.path, strerror(errno));
            return 1;
        }

        if (k == RD_BOTH_OUT || k == RD_BOTH_APPEND) {
            if (dup2(fd, STDOUT_FILENO) < 0 || dup2(fd, STDERR_FILENO) < 0) {
                perror("dup2"); close(fd); return -1;
            }
        } else if (k == RD_RW) {
            if (dup2(fd, STDIN_FILENO) < 0 || dup2(fd, STDOUT_FILENO) < 0) {
                perror("dup2"); close(fd); return -1;
            }
        } else {
            if (dup2(fd, target) < 0) { perror("dup2"); close(fd); return -1; }
        }
        close(fd);
    }
    return 0;
}

/* Диспетчер: switch по типу узла. */
int run_node(CmdNode *node, int bg, char *cmd_line) {
    if (!node) return 0;
    switch (node->kind) {
        case CMD_SEQ:  return run_seq(node, bg, cmd_line);
        case CMD_LOGIC:return run_logic(node, bg, cmd_line);
        case CMD_PIPE: return run_pipe(node, bg, cmd_line);
        case CMD_ATOM: return run_atom(node, bg, cmd_line);
        case CMD_GROUP:return run_group(node, bg, cmd_line);
        default:
            fprintf(stderr, "executor: unknown node\n");
            return 1;
    }
}

int run_seq(CmdNode *node, int bg, char *cmd_line) {
    if (!node) return 0;
    int bg2 = (node->logic.op == SEP_BG);
    int st = run_node(node->logic.lhs, bg2 || bg, cmd_line);
    shell_last_status = st;
    if (node->logic.rhs)
        st = run_node(node->logic.rhs, bg, cmd_line);
    return st;
}

int run_logic(CmdNode *node, int bg, char *cmd_line) {
    if (!node || !node->logic.lhs || !node->logic.rhs) return 0;
    int st = run_node(node->logic.lhs, bg, cmd_line);
    shell_last_status = st;

    if (node->logic.op == SEP_AND) {
        if (st == 0) st = run_node(node->logic.rhs, bg, cmd_line);
        return st;
    }
    if (st != 0) st = run_node(node->logic.rhs, bg, cmd_line);
    return st;
}

/* --- Конвейер --- */

static int pipe_push(CmdNode ***cmds, int **stderr_flags,
                     int *count, int *cap, CmdNode *c) {
    if (*count == *cap) {
        int ncap = (*cap == 0) ? 8 : *cap * 2;
        CmdNode **nc = realloc(*cmds, sizeof(**cmds) * ncap);
        if (!nc) return -1;
        int *nf = realloc(*stderr_flags, sizeof(**stderr_flags) * ncap);
        if (!nf) return -1;
        *cmds = nc;
        *stderr_flags = nf;
        for (int i = *cap; i < ncap; ++i) (*stderr_flags)[i] = 0;
        *cap = ncap;
    }
    (*cmds)[(*count)++] = c;
    return 0;
}

/* Итеративный сбор команд пайплайна.
   Раньше была рекурсия по левому краю; теперь явный стек.
   Для дерева ((a | b) | c): сначала спускаемся до a, потом
   разворачиваем стек: push(b), ставим флаг для a|b; push(c), флаг для b|c. */
static int pipe_collect(CmdNode *root, CmdNode ***cmds, int **stderr_flags,
                        int *count, int *cap) {
    CmdNode *stack[256];
    int sp = 0;
    CmdNode *cur = root;

    while (cur && cur->kind == CMD_PIPE) {
        if (sp >= 256) return -1;
        stack[sp++] = cur;
        cur = cur->logic.lhs;
    }
    if (pipe_push(cmds, stderr_flags, count, cap, cur) != 0) return -1;

    while (sp > 0) {
        CmdNode *p = stack[--sp];
        if (pipe_push(cmds, stderr_flags, count, cap, p->logic.rhs) != 0) return -1;
        /* флаг |& относится к команде, которая стоит ПЕРЕД оператором,
           т.е. к предыдущему элементу cmds */
        if (*count >= 2)
            (*stderr_flags)[*count - 2] = (p->logic.op == SEP_PIPE_BOTH);
    }
    return 0;
}

static void pipe_abort(pid_t *pids, int n) {
    for (int i = 0; i < n; ++i) kill(pids[i], SIGTERM);
    for (int i = 0; i < n; ++i)
        while (waitpid(pids[i], NULL, 0) < 0 && errno == EINTR) {}
}

int run_pipe(CmdNode *node, int bg, char *cmd_line) {
    if (!node) return 0;

    CmdNode **cmds = NULL;
    int *stderr_flags = NULL;
    int count = 0, cap = 0;

    if (pipe_collect(node, &cmds, &stderr_flags, &count, &cap) != 0) {
        fprintf(stderr, "ash: pipeline alloc failed\n");
        free(cmds); free(stderr_flags);
        return 1;
    }
    if (count == 0) { free(cmds); free(stderr_flags); return 0; }
    if (count == 1) {
        int st = run_node(cmds[0], bg, cmd_line);
        free(cmds); free(stderr_flags);
        return st;
    }

    pid_t *pids = malloc(sizeof(*pids) * count);
    ProcState *states = malloc(sizeof(*states) * count);
    if (!pids || !states) {
        free(pids); free(states); free(cmds); free(stderr_flags);
        return 1;
    }

    int has_tty = is_interactive && isatty(STDIN_FILENO) &&
                  tcgetpgrp(STDIN_FILENO) == getpgrp();
    int prev_read = -1, started = 0;
    pid_t pgid = 0;

    for (int i = 0; i < count; ++i) {
        int cur_pipe[2] = {-1, -1};
        if (i + 1 < count && pipe(cur_pipe) < 0) {
            perror("pipe");
            if (prev_read >= 0) close(prev_read);
            pipe_abort(pids, started);
            free(pids); free(states); free(cmds); free(stderr_flags);
            return 1;
        }

        fflush(NULL);
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            if (prev_read >= 0) close(prev_read);
            if (cur_pipe[0] >= 0) close(cur_pipe[0]);
            if (cur_pipe[1] >= 0) close(cur_pipe[1]);
            pipe_abort(pids, started);
            free(pids); free(states); free(cmds); free(stderr_flags);
            return 1;
        } else if (pid == 0) {
            if (is_interactive) {
                if (i == 0) pgid = getpid();
                setpgid(0, pgid);
            } else {
                pgid = getpgrp();
            }
            signals_reset();
            if (!bg) tty_grab_child(pgid, has_tty);

            if (prev_read >= 0 && dup2(prev_read, STDIN_FILENO) < 0) { perror("dup2"); exit(1); }
            if (cur_pipe[1] >= 0 && dup2(cur_pipe[1], STDOUT_FILENO) < 0) { perror("dup2"); exit(1); }

            if (prev_read >= 0) close(prev_read);
            if (cur_pipe[0] >= 0) close(cur_pipe[0]);
            if (cur_pipe[1] >= 0) close(cur_pipe[1]);

            CmdNode *cmd = cmds[i];
            if (!cmd) exit(0);

            CmdNode *redirects = (cmd->kind == CMD_ATOM)
                                 ? cmd->atom.redirects
                                 : cmd->group.redirects;
            if (redirects_apply(redirects) != 0) exit(1);

            if (i + 1 < count && stderr_flags[i] &&
                dup2(STDOUT_FILENO, STDERR_FILENO) < 0) { perror("dup2"); exit(1); }

            if (cmd->kind == CMD_ATOM) {
                char **argv = cmd->atom.argv;
                int bst = run_builtin(argv);
                if (bst != -1) exit(bst);
                execvp(argv[0], argv);
                int est = (errno == ENOENT) ? 127 : 126;
                fprintf(stderr, "ash: %s: %s\n", argv[0], strerror(errno));
                exit(est);
            }
            if (cmd->kind == CMD_GROUP) {
                int st = run_node(cmd->group.body, 0, cmd_line);
                exit(st);
            }
            fprintf(stderr, "ash: unexpected node in pipeline\n");
            exit(1);
        }

        if (i == 0) pgid = is_interactive ? pid : getpgrp();
        if (is_interactive) setpgid(pid, pgid);
        pids[started++] = pid;

        if (prev_read >= 0) close(prev_read);
        if (cur_pipe[1] >= 0) close(cur_pipe[1]);
        prev_read = cur_pipe[0];
    }

    if (prev_read >= 0) close(prev_read);

    if (bg) {
        int id = jobs_add(pgid, cmd_line, pids, count);
        printf("[%d] %d\n", id, (int)pids[count - 1]);
        free(pids); free(states); free(cmds); free(stderr_flags);
        return 0;
    }

    if (has_tty) tty_grab(pgid);

    int last = 0, stopped = 0, stop_st = 128 + SIGTSTP;
    for (int i = 0; i < count; ++i) {
        int st; pid_t w;
        do { w = waitpid(pids[i], &st, WUNTRACED); } while (w < 0 && errno == EINTR);
        if (w < 0) {
            if (errno != ECHILD) perror("waitpid");
            states[i] = PROC_DONE;
            continue;
        }
        if (WIFSTOPPED(st)) {
            states[i] = PROC_STOPPED;
            stopped = 1;
            stop_st = 128 + WSTOPSIG(st);
        } else {
            states[i] = PROC_DONE;
            if (i == count - 1) {
                if (WIFEXITED(st))        last = WEXITSTATUS(st);
                else if (WIFSIGNALED(st)) last = 128 + WTERMSIG(st);
                else                      last = 1;
            }
        }
    }

    tty_restore(has_tty);
    if (stopped) {
        jobs_record_stopped(pgid, cmd_line, pids, count, states);
        last = stop_st;
    }

    free(pids); free(states); free(cmds); free(stderr_flags);
    return last;
}

/* --- Простая команда --- */

typedef struct { int in, out, err; } SavedFds;

static int saved_fds_take(SavedFds *s) {
    s->in  = dup(STDIN_FILENO);
    s->out = dup(STDOUT_FILENO);
    s->err = dup(STDERR_FILENO);
    if (s->in < 0 || s->out < 0 || s->err < 0) {
        if (s->in  >= 0) close(s->in);
        if (s->out >= 0) close(s->out);
        if (s->err >= 0) close(s->err);
        return -1;
    }
    return 0;
}

static void saved_fds_put(const SavedFds *s) {
    if (s->in  >= 0) { dup2(s->in,  STDIN_FILENO);  close(s->in);  }
    if (s->out >= 0) { dup2(s->out, STDOUT_FILENO); close(s->out); }
    if (s->err >= 0) { dup2(s->err, STDERR_FILENO); close(s->err); }
}

int run_atom(CmdNode *node, int bg, char *cmd_line) {
    if (!node || !node->atom.argv || !node->atom.argv[0]) return 0;
    char **argv = node->atom.argv;

    /* exec — особый: заменяет процесс, редиректы не восстанавливаем. */
    if (bg == 0 && strcmp(argv[0], "exec") == 0) {
        if (redirects_apply(node->atom.redirects) != 0) return 1;
        if (!argv[1]) return builtin_exec(argv);
        int st = builtin_exec(argv);
        if (is_interactive) return st;
        exit(st);
    }

    /* Builtin в foreground — в процессе шелла (cd, umask, exit меняют состояние). */
    if (bg == 0 && is_builtin(argv[0])) {
        SavedFds s;
        if (saved_fds_take(&s) < 0) { perror("dup"); return 1; }
        if (redirects_apply(node->atom.redirects) != 0) {
            saved_fds_put(&s);
            return 1;
        }
        int st = run_builtin(argv);
        fflush(stdout);
        fflush(stderr);
        saved_fds_put(&s);
        return st;
    }

    int has_tty = is_interactive && isatty(STDIN_FILENO) &&
                  tcgetpgrp(STDIN_FILENO) == getpgrp();

    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) { perror("fork"); exit(1); }

    if (pid == 0) {
        if (is_interactive) setpgid(0, 0);
        signals_reset();
        if (!bg) tty_grab_child(getpgrp(), has_tty);
        if (redirects_apply(node->atom.redirects) != 0) exit(1);
        if (bg) {
            int bst = run_builtin(argv);
            if (bst != -1) exit(bst);
        }
        execvp(argv[0], argv);
        int est = (errno == ENOENT) ? 127 : 126;
        fprintf(stderr, "ash: %s: %s\n", argv[0], strerror(errno));
        exit(est);
    }

    if (is_interactive) setpgid(pid, pid);

    if (bg) {
        pid_t pgid = is_interactive ? pid : getpgrp();
        int id = jobs_add(pgid, cmd_line, &pid, 1);
        printf("[%d] %d\n", id, (int)pid);
        return 0;
    }

    if (has_tty) tty_grab(pid);

    int st; pid_t w;
    do { w = waitpid(pid, &st, WUNTRACED); } while (w < 0 && errno == EINTR);

    tty_restore(has_tty);

    if (w < 0) { perror("waitpid"); return 1; }
    if (WIFSTOPPED(st)) {
        ProcState ps = PROC_STOPPED;
        jobs_record_stopped(pid, cmd_line, &pid, 1, &ps);
        return 128 + WSTOPSIG(st);
    }
    if (WIFEXITED(st))   return WEXITSTATUS(st);
    if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
    return 1;
}

/* --- Сабшелл --- */

int run_group(CmdNode *node, int bg, char *cmd_line) {
    if (!node || !node->group.body) return 0;

    int has_tty = is_interactive && isatty(STDIN_FILENO) &&
                  tcgetpgrp(STDIN_FILENO) == getpgrp();

    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) { perror("fork"); exit(1); }

    if (pid == 0) {
        if (is_interactive) setpgid(0, 0);
        signals_reset();
        if (!bg) tty_grab_child(getpgrp(), has_tty);
        if (redirects_apply(node->group.redirects) != 0) exit(1);
        int st = run_node(node->group.body, 0, cmd_line);
        exit(st);
    }

    if (is_interactive) setpgid(pid, pid);

    if (bg) {
        pid_t pgid = is_interactive ? pid : getpgrp();
        int id = jobs_add(pgid, cmd_line, &pid, 1);
        printf("[%d] %d\n", id, (int)pid);
        return 0;
    }

    if (has_tty) tty_grab(pid);

    int st; pid_t w;
    do { w = waitpid(pid, &st, WUNTRACED); } while (w < 0 && errno == EINTR);

    tty_restore(has_tty);

    if (w < 0) { perror("waitpid"); return 1; }
    if (WIFSTOPPED(st)) {
        ProcState ps = PROC_STOPPED;
        jobs_record_stopped(pid, cmd_line, &pid, 1, &ps);
        return 128 + WSTOPSIG(st);
    }
    if (WIFEXITED(st))   return WEXITSTATUS(st);
    if (WIFSIGNALED(st)) return 128 + WTERMSIG(st);
    return 1;
}
