#ifndef NUVIO_ACCOUNT_H
#define NUVIO_ACCOUNT_H

#include <stdint.h>

/* Nuvio account: sign-in state and background sync of add-ons, watch
 * progress, library and watched history. Main thread only. */

typedef enum { SYNC_IDLE, SYNC_RUNNING, SYNC_OK, SYNC_ERROR } SyncState;

void account_init(void);
void account_tick(void);                 /* call once per frame */
int account_signed_in(void);
const char *account_email(void);
int account_profile(void);
const char *account_profile_name(void);
int account_profile_count(void);
const char *account_profile_name_at(int i, int *index_out);
void account_set_profile(int index);     /* switches profile and resyncs */

typedef void (*AccountCallback)(int ok, const char *message, void *ud);
void account_sign_in(const char *email, const char *password, int create, AccountCallback cb, void *ud);
void account_sign_out(void);

void account_sync_now(void);
void account_changed(void);              /* local data changed: push soon */
void account_addons_changed(void);       /* add-on list changed locally */
SyncState account_sync_state(void);
const char *account_sync_message(void);
uint64_t account_last_sync(void);        /* now_ms() of last success, 0 = never */

/* Bumped whenever progress/library/watched data changes (screens refresh). */
extern int g_local_version;

#endif
