#include "jobs.h"
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <errno.h>
#include <sys/wait.h>

Jobs job_table = {NULL, NULL, 0};
int  next_job_id = 1;
Job *current_job = NULL;
Job *previous_job = NULL;
DetachedProc *detached_procs = NULL;

/* Состояние задания: если хоть один остановлен — STOPPED;
   если все завершены — DONE; иначе RUNNING. */
JobState job_state_of(Job *j) {
    if (!j || !j->procs) return JOB_DONE;
    int all_done = 1;
    for (ProcNode *p = j->procs; p; p = p->next) {
        if (p->state == PROC_STOPPED) return JOB_STOPPED;
        if (p->state == PROC_RUNNING) all_done = 0;
    }
    return all_done ? JOB_DONE : JOB_RUNNING;
}

ProcNode *proc_new(pid_t pid) {
    ProcNode *n = malloc(sizeof(*n));
    if (!n) { perror("malloc"); exit(1); }
    n->pid = pid;
    n->state = PROC_RUNNING;
    n->next = NULL;
    return n;
}

ProcNode *proc_list_new(pid_t pids[], int len) {
    ProcNode *head = NULL, *tail = NULL;
    for (int i = 0; i < len; ++i) {
        ProcNode *n = proc_new(pids[i]);
        if (!head) head = n;
        else tail->next = n;
        tail = n;
    }
    return head;
}

void proc_list_free(ProcNode *head) {
    while (head) {
        ProcNode *next = head->next;
        free(head);
        head = next;
    }
}

ProcNode *proc_find(ProcNode *head, pid_t pid) {
    for (ProcNode *p = head; p; p = p->next)
        if (p->pid == pid) return p;
    return NULL;
}

Job *job_new(int id, pid_t pgid, pid_t pids[], int len, const char *cmd) {
    Job *j = malloc(sizeof(*j));
    if (!j) { perror("malloc"); exit(1); }
    j->id    = id;
    j->pgid  = pgid;
    j->procs = proc_list_new(pids, len);
    j->count = len;
    j->cmd   = cmd ? strdup(cmd) : NULL;
    j->next  = NULL;
    j->state = job_state_of(j);
    return j;
}

void job_free(Job *j) {
    if (!j) return;
    proc_list_free(j->procs);
    free(j->cmd);
    free(j);
}

void jobs_init(void) {
    DetachedProc *d = detached_procs;
    while (d) { DetachedProc *n = d->next; free(d); d = n; }
    detached_procs = NULL;
    job_table.first = job_table.last = NULL;
    job_table.count = 0;
    next_job_id = 1;
    current_job = previous_job = NULL;
}

/* Открепить процессы задания: записать PID в detached_procs */
int jobs_detach_procs(Job *j) {
    if (!j) return -1;
    DetachedProc *new_list = NULL;
    for (ProcNode *p = j->procs; p; p = p->next) {
        if (p->state == PROC_DONE) continue;
        DetachedProc *d = malloc(sizeof(*d));
        if (!d) {
            while (new_list) { DetachedProc *n = new_list->next; free(new_list); new_list = n; }
            return -1;
        }
        d->pid = p->pid;
        d->next = new_list;
        new_list = d;
    }
    if (new_list) {
        if (!detached_procs) detached_procs = new_list;
        else {
            DetachedProc *t = detached_procs;
            while (t->next) t = t->next;
            t->next = new_list;
        }
    }
    return 0;
}

static void reap_detached(void) {
    DetachedProc *prev = NULL, *cur = detached_procs;
    while (cur) {
        int st;
        pid_t p;
        do { p = waitpid(cur->pid, &st, WNOHANG);
       	}while (p < 0 && errno == EINTR);
        if ((p > 0 && (WIFEXITED(st) || WIFSIGNALED(st))) ||
            (p < 0 && errno == ECHILD)) {
            DetachedProc *next = cur->next;
            if (!prev) detached_procs = next;
            else prev->next = next;
            free(cur);
            cur = next;
        } else {
            prev = cur;
            cur = cur->next;
        }
    }
}

int jobs_add(pid_t pgid, const char *cmd, pid_t pids[], int len) {
    int id = next_job_id++;
    Job *j = job_new(id, pgid, pids, len, cmd);
    if (!job_table.first) job_table.first = job_table.last = j;
    else { job_table.last->next = j; job_table.last = j; }
    job_table.count++;
    jobs_refresh_marks();
    return j->id;
}

void jobs_remove(int id) {
    Job *prev = NULL, *cur = job_table.first;
    while (cur && cur->id != id) { prev = cur; cur = cur->next; }
    if (!cur) return;

    if (prev) {
        prev->next = cur->next;
        if (cur == job_table.last) job_table.last = prev;
    } else {
        job_table.first = cur->next;
        if (!cur->next) job_table.last = NULL;
    }
    job_free(cur);
    job_table.count--;
    jobs_refresh_marks();
}

/* %+ и %-: два последних не-DONE задания. */
void jobs_refresh_marks(void) {
    Job *cur = NULL, *prev = NULL;
    for (Job *j = job_table.first; j; j = j->next) {
        if (j->state != JOB_DONE) { prev = cur; cur = j; }
    }
    current_job  = cur;
    previous_job = prev;
}

Job *jobs_find_id(int id) {
    for (Job *j = job_table.first; j; j = j->next)
        if (j->id == id) return j;
    return NULL;
}

Job *jobs_find_spec(char *spec) {
    if (!spec) return jobs_current();
    if (spec[0] == '%') spec++;
    if (*spec == '+' || *spec == '\0') return jobs_current();
    if (*spec == '-') return jobs_previous();
    return jobs_find_id(atoi(spec));
}

Job *jobs_current(void) {
    if (!current_job || current_job->state == JOB_DONE)
        jobs_refresh_marks();
    return current_job;
}

Job *jobs_previous(void) {
    if (!previous_job || previous_job->state == JOB_DONE)
        jobs_refresh_marks();
    return previous_job;
}

/* Опрос процессов одного задания. Идём по группе через -pgid. */
static void job_poll_procs(Job *j) {
    int st;
    for (;;) {
        pid_t p = waitpid(-j->pgid, &st, WNOHANG | WUNTRACED | WCONTINUED);
        if (p <= 0) {
            if (p < 0 && errno == ECHILD) {
                /* все процессы группы уже завершены — помечаем оставшиеся */
                for (ProcNode *n = j->procs; n; n = n->next)
                    if (n->state != PROC_DONE) n->state = PROC_DONE;
            }
            break;
        }
        ProcNode *n = proc_find(j->procs, p);
        if (!n) continue;
        if (WIFSTOPPED(st))         n->state = PROC_STOPPED;
        else if (WIFCONTINUED(st))  n->state = PROC_RUNNING;
        else if (WIFEXITED(st) || WIFSIGNALED(st)) n->state = PROC_DONE;
    }
    j->state = job_state_of(j);
}

/* Пройти по таблице: обновить состояния, удалить завершённые. */
void jobs_reap(void) {
    Job *cur = job_table.first;
    while (cur) {
        Job *next = cur->next;
        if (cur->state != JOB_DONE) job_poll_procs(cur);
        if (cur->state == JOB_DONE) jobs_remove(cur->id);
        cur = next;
    }
    reap_detached();
    jobs_refresh_marks();
}

int jobs_any_active(void) {
    for (Job *j = job_table.first; j; j = j->next)
        if (j->state != JOB_DONE) return 1;
    return 0;
}

void jobs_record_stopped(pid_t pgid, const char *cmd_line,
                         pid_t *pids, int n, ProcState *states) {
    int id = jobs_add(pgid, cmd_line, pids, n);
    Job *j = jobs_find_id(id);
    if (j) {
        if (states && n > 0) {
            ProcNode *p = j->procs;
            for (int i = 0; p && i < n; ++i, p = p->next)
                p->state = states[i];
        }
        j->state = JOB_STOPPED;
        jobs_refresh_marks();
        printf("\n[%d]+  Stopped\t\t%s\n", j->id, j->cmd ? j->cmd : "");
    }
}

void job_mark_running(Job *j) {
    if (!j) return;
    for (ProcNode *p = j->procs; p; p = p->next)
        if (p->state == PROC_STOPPED) p->state = PROC_RUNNING;
    j->state = job_state_of(j);
}

void proc_set_state(pid_t pid, ProcState st) {
    for (Job *j = job_table.first; j; j = j->next) {
        ProcNode *p = proc_find(j->procs, pid);
        if (p) { p->state = st; j->state = job_state_of(j); return; }
    }
}
