#include "builtins.h"
#include "jobs.h"
#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <errno.h>

extern int   is_interactive;
extern int   shell_last_status;
extern pid_t shell_process_pid;

static int warned_stopped = 0;

Builtin builtins[] = {
    {"cd",     builtin_cd},
    {"pwd",    builtin_pwd},
    {"exit",   builtin_exit},
    {"exec",   builtin_exec},
    {"echo",   builtin_echo},
    {"help",   builtin_help},
    {"jobs",   builtin_jobs},
    {"fg",     builtin_fg},
    {"bg",     builtin_bg},
    {"kill",   builtin_kill},
    {"wait",   builtin_wait},
    {"umask",  builtin_umask},
    {"disown", builtin_disown},
    {"clear",  builtin_clear},
    {NULL, NULL}
};

/* Единственный источник истины о builtins — этот массив. */
int is_builtin(const char *name) {
    if (!name) return 0;
    for (int i = 0; builtins[i].name; ++i)
        if (strcmp(name, builtins[i].name) == 0) return 1;
    return 0;
}

int run_builtin(char **argv) {
    if (!argv || !argv[0]) return 0;
    for (int i = 0; builtins[i].name; ++i)
        if (strcmp(argv[0], builtins[i].name) == 0)
            return builtins[i].fn(argv);
    return -1;
}

int builtin_cd(char **argv) {
    const char *path = argv[1];
    if (!path) {
        path = getenv("HOME");
        if (!path) { fprintf(stderr, "cd: HOME not set\n"); return 1; }
    }
    if (chdir(path) != 0) { perror("cd"); return 1; }
    return 0;
}

static int any_stopped_jobs(void) {
    for (Job *j = job_table.first; j; j = j->next)
        if (j->state == JOB_STOPPED) return 1;
    return 0;
}

int builtin_exit(char **argv) {
    int status = shell_last_status;

    if (argv[1] && argv[2]) {
        fprintf(stderr, "exit: too many arguments\n");
        return 1;
    }
    if (argv[1]) {
        int v; char extra;
        if (sscanf(argv[1], "%d%c", &v, &extra) != 1 || v < 0 || v > 255) {
            fprintf(stderr, "exit: numeric argument required (0-255)\n");
            return 2;
        }
        status = v & 0xFF;
    }

    if (getpid() == shell_process_pid && is_interactive) {
        if (any_stopped_jobs() && !warned_stopped) {
            fprintf(stderr, "There are stopped jobs.\n");
            warned_stopped = 1;
            return 1;
        }
        for (Job *j = job_table.first; j; j = j->next)
            if (j->state != JOB_DONE) kill(-j->pgid, SIGHUP);
        for (Job *j = job_table.first; j; j = j->next)
            if (j->state == JOB_STOPPED) kill(-j->pgid, SIGCONT);
    }
    exit(status);
}

int builtin_exec(char **argv) {
    if (!argv[1]) return 0;
    execvp(argv[1], &argv[1]);
    int st = (errno == ENOENT) ? 127 : 126;
    fprintf(stderr, "ash: exec: %s: %s\n", argv[1], strerror(errno));
    return st;
}

int builtin_pwd(char **argv) {
    (void)argv;
    char *cwd = getcwd(NULL, 0);
    if (!cwd) { perror("pwd"); return 1; }
    printf("%s\n", cwd);
    free(cwd);
    return 0;
}

int builtin_echo(char **argv) {
    int i = 1, no_nl = 0;
    if (argv[1] && strcmp(argv[1], "-n") == 0) { ++i; no_nl = 1; }
    while (argv[i]) {
        fputs(argv[i], stdout);
        if (argv[i + 1]) putchar(' ');
        ++i;
    }
    if (!no_nl) putchar('\n');
    return 0;
}

int builtin_umask(char **argv) {
    if (!argv[1]) {
        mode_t m = umask(0);
        umask(m);
        printf("%04o\n", (unsigned)m);
        return 0;
    }
    if (argv[2] || argv[1][0] == '\0' || argv[1][0] == '-') {
        fprintf(stderr, "umask: invalid: %s\n", argv[1]);
        return 1;
    }
    int mask = 0;
    for (const char *d = argv[1]; *d; ++d) {
        if (*d < '0' || *d > '7') {
            fprintf(stderr, "umask: invalid: %s\n", argv[1]);
            return 1;
        }
        mask = mask * 8 + (*d - '0');
        if (mask > 0777) {
            fprintf(stderr, "umask: invalid: %s\n", argv[1]);
            return 1;
        }
    }
    umask((mode_t)mask);
    return 0;
}

int builtin_disown(char **argv) {
    if (argv[1] && argv[2]) {
        fprintf(stderr, "disown: too many args\n");
        return 1;
    }
    jobs_reap();
    Job *j = argv[1] ? jobs_find_spec(argv[1]) : jobs_current();
    if (!j) { fprintf(stderr, "disown: no such job\n"); return 1; }
    int id = j->id;
    if (jobs_detach_procs(j) != 0) {
        fprintf(stderr, "disown: unable to detach\n");
        return 1;
    }
    jobs_remove(id);
    return 0;
}

int builtin_help(char **argv) {
    (void)argv;
    puts("Built-in commands:");
    puts("  cd [dir]        change directory");
    puts("  pwd             print working directory");
    puts("  echo [-n] args  print arguments");
    puts("  help            this list");
    puts("  exit [code]     leave the shell");
    puts("  exec cmd        replace shell with cmd");
    puts("  jobs            list jobs");
    puts("  fg [%n]         bring job to foreground");
    puts("  bg [%n]         continue job in background");
    puts("  disown [%n]     detach job from table");
    puts("  umask [mask]    show/set file mode mask");
    puts("  kill ...        send signal");
    puts("  wait [pid|%n]   wait for job");
    puts("  clear           clear screen");
    return 0;
}

int builtin_jobs(char **argv) {
    (void)argv;
    jobs_reap();
    for (Job *j = job_table.first; j; j = j->next) {
        if (j->state == JOB_DONE) continue;
        char mark = ' ';
        if (j == jobs_current())  mark = '+';
        else if (j == jobs_previous()) mark = '-';
        const char *st = (j->state == JOB_RUNNING) ? "Running" : "Stopped";
        printf("[%d]%c  %s\t\t%s\n", j->id, mark, st, j->cmd ? j->cmd : "");
    }
    return 0;
}

int builtin_fg(char **argv) {
    if (!is_interactive) {
        fprintf(stderr, "fg: job control disabled\n");
        return 1;
    }
    Job *j = jobs_find_spec(argv[1]);
    if (!j) { fprintf(stderr, "fg: no such job\n"); return 1; }

    int id = j->id;
    pid_t pgid = j->pgid;
    pid_t shell_pgid = getpgrp();
    int has_tty = isatty(STDIN_FILENO) && tcgetpgrp(STDIN_FILENO) == shell_pgid;

    if (j->state == JOB_STOPPED) {
        if (kill(-pgid, SIGCONT) < 0) {
            perror("fg: kill");
            if (has_tty) tcsetpgrp(STDIN_FILENO, shell_pgid);
            return 1;
        }
        job_mark_running(j);
    }
    j->state = JOB_RUNNING;
    jobs_refresh_marks();
	
    printf("%s\n", j->cmd ? j->cmd : "");
    if (has_tty && tcsetpgrp(STDIN_FILENO, pgid) < 0) {
        perror("fg: tcsetpgrp");
        return 1;
    }

    int stopped = 0;
    for (;;) {
        int st; pid_t w;
        do { w = waitpid(-pgid, &st, WUNTRACED); } while (w < 0 && errno == EINTR);
        if (w < 0) {
            if (errno == ECHILD) break;
            perror("fg: waitpid");
            break;
        }
        if (WIFSTOPPED(st)) { proc_set_state(w, PROC_STOPPED); stopped = 1; break; }
        if (WIFEXITED(st) || WIFSIGNALED(st)) proc_set_state(w, PROC_DONE);

        Job *cur = jobs_find_id(id);
        if (!cur || job_state_of(cur) == JOB_DONE) break;
    }

    if (has_tty && tcsetpgrp(STDIN_FILENO, shell_pgid) < 0)
        fprintf(stderr, "fg: failed to regain tty\n");

    Job *cur = jobs_find_id(id);
    if (cur && stopped)
        printf("\n[%d]+  Stopped\t\t%s\n", cur->id, cur->cmd ? cur->cmd : "");
    jobs_reap();
    return 0;
}

int builtin_bg(char **argv) {
    if (!is_interactive) {
        fprintf(stderr, "bg: job control disabled\n");
        return 1;
    }
    Job *j = jobs_find_spec(argv[1]);
    if (!j) { fprintf(stderr, "bg: no such job\n"); return 1; }
    if (j->state == JOB_RUNNING) {
        fprintf(stderr, "bg: already running\n");
        return 1;
    }
    if (kill(-j->pgid, SIGCONT) < 0) { perror("bg: kill"); return 1; }
    job_mark_running(j);
    printf("[%d]  %s\n", j->id, j->cmd ? j->cmd : "");
    jobs_refresh_marks();
    return 0;
}

/* Таблица сигналов: длинная цепочка if заменена на поиск. */
static const struct { const char *name; int sig; } SIG_TABLE[] = {
    {"TERM", SIGTERM}, {"KILL", SIGKILL}, {"INT", SIGINT},
    {"STOP", SIGSTOP}, {"CONT", SIGCONT}, {"HUP", SIGHUP},
    {"QUIT", SIGQUIT}, {"USR1", SIGUSR1}, {"USR2", SIGUSR2},
    {"ALRM", SIGALRM}, {"PIPE", SIGPIPE},
    {NULL, 0}
};

static int parse_signame(char *s) {
    if (s[0] >= '0' && s[0] <= '9') return atoi(s);
    if (strncmp(s, "SIG", 3) == 0) s += 3;
    for (int i = 0; SIG_TABLE[i].name; ++i)
        if (strcmp(s, SIG_TABLE[i].name) == 0) return SIG_TABLE[i].sig;
    return -1;
}

int builtin_kill(char **argv) {
    if (!argv[1]) {
        fprintf(stderr, "kill: usage: kill [-s sig | -sig] pid | %%job ...\n");
        return 1;
    }
    int sig = SIGTERM, argi = 1;

    if (argv[1][0] == '-') {
        if (strcmp(argv[1], "-s") == 0) {
            if (!argv[2]) { fprintf(stderr, "kill: -s needs arg\n"); return 1; }
            sig = parse_signame(argv[2]);
            argi = 3;
        } else {
            sig = parse_signame(argv[1] + 1);
            argi = 2;
        }
        if (sig < 0) { fprintf(stderr, "kill: bad signal\n"); return 1; }
    }
    if (!argv[argi]) {
        fprintf(stderr, "kill: no target\n");
        return 1;
    }

    int status = 0;
    for (int i = argi; argv[i]; ++i) {
        char *target = argv[i];
        if (target[0] == '%') {
            Job *j = jobs_find_spec(target);
            if (!j) { fprintf(stderr, "kill: no such job\n"); status = 1; continue; }
            if (is_interactive) {
                if (kill(-j->pgid, sig) < 0) { perror("kill"); status = 1; }
            } else {
                for (ProcNode *p = j->procs; p; p = p->next)
                    if (p->state != PROC_DONE && kill(p->pid, sig) < 0 && errno != ESRCH) {
                        perror("kill"); status = 1;
                    }
            }
        } else {
            pid_t pid = (pid_t)atoi(target);
            if (pid == 0 && target[0] != '0') {
                fprintf(stderr, "kill: not a pid or job\n");
                status = 1;
                continue;
            }
            if (kill(pid, sig) < 0) { perror("kill"); status = 1; }
        }
    }
    return status;
}

int builtin_wait(char **argv) {
    int last = 0;

    if (!argv[1]) {
        while (jobs_any_active()) {
            int st; pid_t p;
            do { p = waitpid(-1, &st, WUNTRACED); } while (p < 0 && errno == EINTR);
            if (p < 0) break;
            if (WIFSTOPPED(st)) proc_set_state(p, PROC_STOPPED);
            else if (WIFEXITED(st) || WIFSIGNALED(st)) proc_set_state(p, PROC_DONE);
        }
        jobs_reap();
        return 0;
    }

    char *target = argv[1];
    Job *j = jobs_find_spec(target);

    if (target[0] == '%' || j) {
        if (!j) { fprintf(stderr, "wait: no such job\n"); return 1; }
        int id = j->id;
        pid_t pgid = j->pgid;
        for (;;) {
            Job *cur = jobs_find_id(id);
            if (!cur || cur->state == JOB_DONE) break;
            int st; pid_t p;
            do { p = waitpid(-pgid, &st, WUNTRACED); } while (p < 0 && errno == EINTR);
            if (p < 0) break;
            if (WIFSTOPPED(st)) proc_set_state(p, PROC_STOPPED);
            else if (WIFEXITED(st)) { proc_set_state(p, PROC_DONE); last = WEXITSTATUS(st); }
            else if (WIFSIGNALED(st)) { proc_set_state(p, PROC_DONE); last = 128 + WTERMSIG(st); }
            jobs_reap();
        }
    } else {
        pid_t pid = (pid_t)atoi(target);
        if (pid <= 0) { fprintf(stderr, "wait: bad pid\n"); return 127; }
        int st; pid_t w;
        do { w = waitpid(pid, &st, WUNTRACED); } while (w < 0 && errno == EINTR);
        if (w < 0) { perror("wait"); return 127; }
        if (WIFSTOPPED(st)) proc_set_state(w, PROC_STOPPED);
        else if (WIFEXITED(st)) { proc_set_state(w, PROC_DONE); last = WEXITSTATUS(st); }
        else if (WIFSIGNALED(st)) { proc_set_state(w, PROC_DONE); last = 128 + WTERMSIG(st); }
        jobs_reap();
    }
    return last;
}

int builtin_clear(char **argv) {
    (void)argv;
    if (!isatty(STDOUT_FILENO)) return 0;
    const char seq[] = "\033[2J\033[H";
    return write(STDOUT_FILENO, seq, sizeof(seq) - 1) < 0 ? 1 : 0;
}
