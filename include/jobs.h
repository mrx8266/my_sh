#pragma once

#include <unistd.h>
#include <stdlib.h>

#define MAX_JOBS 64

typedef enum { PROC_RUNNING, PROC_STOPPED, PROC_DONE } ProcState;
typedef enum { JOB_RUNNING, JOB_STOPPED, JOB_DONE }    JobState;

typedef struct ProcNode {
    ProcState state;
    pid_t     pid;
    struct ProcNode *next;
} ProcNode;

typedef struct Job {
    int       id;
    pid_t     pgid;
    ProcNode *procs;
    int       count;
    JobState  state;
    char     *cmd;
    struct Job *next;
} Job;

typedef struct {
    Job *first;
    Job *last;
    int  count;
} Jobs;

typedef struct DetachedProc {
    pid_t pid;
    struct DetachedProc *next;
} DetachedProc;

extern Jobs job_table;
extern int  next_job_id;
extern Job *current_job;
extern Job *previous_job;
extern DetachedProc *detached_procs;

/* Состояние */
JobState  job_state_of(Job *j);
ProcNode *proc_new(pid_t pid);
ProcNode *proc_list_new(pid_t pids[], int len);
void      proc_list_free(ProcNode *head);
ProcNode *proc_find(ProcNode *head, pid_t pid);
Job      *job_new(int id, pid_t pgid, pid_t pids[], int len, const char *cmd);
void      job_free(Job *j);

/* Таблица заданий */
void jobs_init(void);
int  jobs_add(pid_t pgid, const char *cmd, pid_t pids[], int len);
void jobs_remove(int id);
Job *jobs_find_id(int id);
Job *jobs_find_spec(char *spec);
Job *jobs_current(void);
Job *jobs_previous(void);
void jobs_reap(void);
int  jobs_any_active(void);
void jobs_refresh_marks(void);
int  jobs_detach_procs(Job *j);

/* Состояния */
void jobs_record_stopped(pid_t pgid, const char *cmd_line,
                         pid_t *pids, int n, ProcState *states);
void proc_set_state(pid_t pid, ProcState st);
void job_mark_running(Job *j);
