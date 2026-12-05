#ifndef NUVIO_JSON_H
#define NUVIO_JSON_H

#include <stddef.h>

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;

typedef struct JNode {
    JType type;
    char *key;            /* set when member of an object */
    char *str;            /* J_STR */
    double num;           /* J_NUM */
    int b;                /* J_BOOL */
    int len;              /* number of children for J_ARR / J_OBJ */
    struct JNode *child;  /* first child */
    struct JNode *next;   /* next sibling */
} JNode;

JNode *json_parse(const char *text, size_t len);   /* NULL on error */
void json_free(JNode *n);

JNode *json_get(const JNode *obj, const char *key);  /* NULL if missing / not obj */
const char *json_str(const JNode *obj, const char *key); /* NULL if missing or not string */
double json_num(const JNode *obj, const char *key, double def);
int json_bool(const JNode *obj, const char *key, int def);
JNode *json_arr(const JNode *obj, const char *key);   /* NULL if missing or not array */

/* Escape a string for writing JSON (adds surrounding quotes). Caller frees. */
char *json_escape(const char *s);

/* ---- building and editing trees (for blobs that are written back whole) ---- */
JNode *json_new(JType t);
JNode *json_new_str(const char *s);
char *json_dump(const JNode *n);                       /* compact JSON text; caller frees */
void json_set_str(JNode *obj, const char *key, const char *val);  /* add or replace */
void json_set_bool(JNode *obj, const char *key, int val);
JNode *json_set_node(JNode *obj, const char *key, JNode *val);  /* takes ownership, returns val */
void json_append(JNode *arr, JNode *val);              /* takes ownership */
JNode *json_at(const JNode *arr, int i);
void json_remove_at(JNode *arr, int i);                /* frees the element */
void json_move(JNode *arr, int from, int to);

#endif
