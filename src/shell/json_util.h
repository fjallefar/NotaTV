/* Shared cJSON helpers for the apps (audit 11/11 B9). Header-only (static inline): an app using them needs no new
 * symbol from tvshell. Only the variants that were the same in every app are here; apps with other rules keep their
 * own (Plex jstr also turns numbers into text, Peezy/App Store borrow the string instead of copying it). */
#ifndef NOTA_JSON_UTIL_H
#define NOTA_JSON_UTIL_H
#include "tv.h"
#include "vendor/cJSON.h"

/* o[k] as a number, 0 if missing or not a number (o may be NULL) */
static inline double json_num(const cJSON *o, const char *k) {
    const cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}
/* o[k] copied (free it), NULL if missing, not a string or empty (o may be NULL) */
static inline char *json_dup(const cJSON *o, const char *k) {
    const cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsString(v) && v->valuestring && v->valuestring[0] ? str_dup(v->valuestring) : NULL;
}
/* o[k] as a whole number, def if missing or not a number (o may be NULL) */
static inline int json_int(const cJSON *o, const char *k, int def) {
    const cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsNumber(v) ? v->valueint : def;
}
/* o[k] as it lies in o (not a copy), "" if missing or not a string (o may be NULL) */
static inline const char *json_str(const cJSON *o, const char *k) {
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(o, k));
    return s ? s : "";
}
/* the same, but NULL if missing or empty */
static inline const char *json_opt(const cJSON *o, const char *k) {
    const char *s = json_str(o, k);
    return *s ? s : NULL;
}
/* GET url: the answer when it is 200 and JSON (cJSON_Delete it), otherwise NULL. hdr may be NULL. Blocks: from a job */
static inline cJSON *json_get(const char *url, const char *const *hdr, int timeout_s) {
    static const char *const accept[] = {"Accept: application/json", NULL};
    HttpBuf b;
    cJSON *j = NULL;
    if (http_request("GET", url, hdr ? hdr : accept, NULL, &b, timeout_s) && b.status == 200 && b.data) j = cJSON_Parse(b.data);
    http_free(&b);
    return j;
}
#endif
