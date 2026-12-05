#ifndef NUVIO_COLLECTIONS_H
#define NUVIO_COLLECTIONS_H

/* Nuvio collections: named groups of folders, each folder a mix of add-on catalogs.
 * Kept as the JSON tree Nuvio syncs (DATA_DIR/collections.json), so fields VitaNuvio
 * doesn't edit survive the full-replace push. Main thread only. */
#include "json.h"

extern int g_coll_version;            /* bumps on any change */

void coll_load(void);
void coll_save(void);                 /* marks dirty (needs a push) */
int coll_count(void);
JNode *coll_at(int i);
const char *coll_title(const JNode *c);
int coll_pinned(const JNode *c);

JNode *coll_add(const char *title);   /* returns the new collection */
void coll_remove(int i);
void coll_move(int i, int delta);

int coll_folder_count(const JNode *c);
JNode *coll_folder(const JNode *c, int i);
JNode *coll_add_folder(JNode *c, const char *title);
void coll_remove_folder(JNode *c, int i);

int folder_source_count(const JNode *f);
/* source i of a folder: addonId, type, catalogId (NULL if missing) */
int folder_source(const JNode *f, int i, const char **addon_id, const char **type, const char **catalog_id);
int folder_has_source(const JNode *f, const char *addon_id, const char *type, const char *catalog_id);
void folder_toggle_source(JNode *f, const char *addon_id, const char *type, const char *catalog_id);

/* sync */
int coll_dirty(void);
char *coll_dump(void);                /* the array as JSON */
void coll_mark_pushed(const char *pushed_json);   /* clears dirty if nothing changed since */
void coll_replace(const char *json_array, int force);  /* server copy wins (unless dirty and not forced) */

#endif
