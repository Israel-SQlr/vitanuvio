#include "jobs.h"

#include <pthread.h>
#include <stdlib.h>

typedef struct Job {
    JobFn work, done;
    void *ud;
    struct Job *next;
} Job;

#define MAX_WORKERS 12
#define URGENT_WORKERS 4

static pthread_t g_threads[MAX_WORKERS];
static int g_nthreads = 0;
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static Job *g_todo_head = NULL, *g_todo_tail = NULL;
static Job *g_urgent_head = NULL, *g_urgent_tail = NULL;
static Job *g_done_head = NULL, *g_done_tail = NULL;
static int g_quit = 0;
static int g_pending = 0;

static void push(Job **head, Job **tail, Job *j) {
    j->next = NULL;
    if (*tail) (*tail)->next = j; else *head = j;
    *tail = j;
}

static Job *pop(Job **head, Job **tail) {
    Job *j = *head;
    if (j) {
        *head = j->next;
        if (!*head) *tail = NULL;
    }
    return j;
}

static void *worker(void *arg) {
    int urgent_only = arg != NULL;
    for (;;) {
        pthread_mutex_lock(&g_mtx);
        while (!g_quit && !g_urgent_head && (urgent_only || !g_todo_head)) pthread_cond_wait(&g_cond, &g_mtx);
        if (g_quit) { pthread_mutex_unlock(&g_mtx); break; }
        Job *j = g_urgent_head ? pop(&g_urgent_head, &g_urgent_tail) : pop(&g_todo_head, &g_todo_tail);
        pthread_mutex_unlock(&g_mtx);
        if (j->work) j->work(j->ud);
        pthread_mutex_lock(&g_mtx);
        push(&g_done_head, &g_done_tail, j);
        pthread_mutex_unlock(&g_mtx);
    }
    return NULL;
}

int jobs_init(int nworkers) {
    if (nworkers > MAX_WORKERS) nworkers = MAX_WORKERS;
    g_quit = 0;
    for (int i = 0; i < nworkers + URGENT_WORKERS && g_nthreads < MAX_WORKERS; i++) {
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 256 * 1024);
        /* the last URGENT_WORKERS threads only take urgent jobs */
        if (pthread_create(&g_threads[g_nthreads], &attr, worker, i >= nworkers ? (void *)1 : NULL) == 0) g_nthreads++;
        pthread_attr_destroy(&attr);
    }
    return g_nthreads > 0 ? 0 : -1;
}

void jobs_shutdown(void) {
    pthread_mutex_lock(&g_mtx);
    g_quit = 1;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_mtx);
    for (int i = 0; i < g_nthreads; i++) pthread_join(g_threads[i], NULL);
    g_nthreads = 0;
}

void jobs_submit(JobFn work, JobFn done, void *ud) {
    Job *j = malloc(sizeof(Job));
    if (!j) {
        if (done) done(ud); /* let caller clean up; data shows as failed */
        return;
    }
    j->work = work;
    j->done = done;
    j->ud = ud;
    pthread_mutex_lock(&g_mtx);
    push(&g_todo_head, &g_todo_tail, j);
    g_pending++;
    pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_mtx);
}

void jobs_submit_urgent(JobFn work, JobFn done, void *ud) {
    Job *j = malloc(sizeof(Job));
    if (!j) {
        if (done) done(ud);
        return;
    }
    j->work = work;
    j->done = done;
    j->ud = ud;
    pthread_mutex_lock(&g_mtx);
    push(&g_urgent_head, &g_urgent_tail, j);
    g_pending++;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_mtx);
}

void jobs_poll(int max_done) {
    for (int i = 0; i < max_done; i++) {
        pthread_mutex_lock(&g_mtx);
        Job *j = pop(&g_done_head, &g_done_tail);
        if (j) g_pending--;
        pthread_mutex_unlock(&g_mtx);
        if (!j) break;
        if (j->done) j->done(j->ud);
        free(j);
    }
}

int jobs_pending(void) {
    pthread_mutex_lock(&g_mtx);
    int n = g_pending;
    pthread_mutex_unlock(&g_mtx);
    return n;
}
