#ifndef NUVIO_JOBS_H
#define NUVIO_JOBS_H

/* Background work queue. `work` runs on a worker thread; `done` runs later on
 * the main (UI) thread from jobs_poll(). Both receive the same user pointer.
 * `done` is responsible for freeing it. */
typedef void (*JobFn)(void *ud);

int jobs_init(int nworkers);
void jobs_shutdown(void);
void jobs_submit(JobFn work, JobFn done, void *ud);
/* For work the user is waiting on (streams, details): served first, and by extra workers that
 * take only urgent jobs, so it never waits behind background loading. */
void jobs_submit_urgent(JobFn work, JobFn done, void *ud);
void jobs_poll(int max_done);   /* call each frame on the main thread */
int jobs_pending(void);

#endif
