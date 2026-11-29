/* The audio language a title is wanted in: see audiolang.h. The original languages are kept in the store
   ("origLangs": { "<id>": ["kor", <day>] }), at most 400 of them, each good for 30 days. */
#include "core/audiolang.h"
#include "core/anime_map.h"
#include "core/app.h"
#include "core/store.h"
#include "core/subs.h"
#include "core/tmdb.h"
#include "cJSON.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define KEEP_DAYS 30
#define KEEP_MAX 400
#define RETRY_SEC 300 /* a failed lookup (no network, an ISP block) is asked again after 5 minutes */

static unsigned ver;
/* the lookups in flight and the ones that failed lately (by title key) */
static struct {
  char key[40];
  int busy;
  double failAt;
} Q[16];

int audiolang_auto(void) {
  return strcmp(store_get("enableDefaultAudioTrack", "true"), "true") == 0;
}
int audiolang_force(void) {
  return strcmp(store_get("forceOrigAudio", "false"), "true") == 0;
}
unsigned audiolang_version(void) {
  return ver;
}
static long today(void) {
  return (long)(time(NULL) / 86400);
}
/* the title the lookup is for: "tt123" (an episode's "tt123:1:2" cut), "m:550" / "t:1399" for TMDB ids, an AniList
   id through its IMDb one; 0 when it can't be asked */
static int title_key(const char *type, const char *id, char *out, size_t cap) {
  out[0] = 0;
  if (!id || !*id)
    return 0;
  int tv = type && (!strcmp(type, "series") || !strcmp(type, "tv") || !strcmp(type, "anime"));
  if (!strncmp(id, "tt", 2)) {
    size_t n = strcspn(id, ":");
    if (n >= cap || n < 3)
      return 0;
    memcpy(out, id, n);
    out[n] = 0;
    return 1;
  }
  if (!strncmp(id, "tmdb:", 5)) {
    int n = atoi(id + 5);
    if (n <= 0)
      return 0;
    snprintf(out, cap, "%c:%d", tv ? 't' : 'm', n);
    return 1;
  }
  if (!strncmp(id, "anilist:", 8)) {
    const char *im = anime_map_imdb(atoi(id + 8));
    return im ? title_key(type, im, out, cap) : 0;
  }
  return 0; /* kitsu, mal and addon ids: no lookup (an anime id alone doesn't say the sound is Japanese) */
}
static cJSON *kept(void) {
  cJSON *o = store_node("origLangs");
  if (!cJSON_IsObject(o)) {
    store_set_node("origLangs", cJSON_CreateObject());
    o = store_node("origLangs");
  }
  return o;
}
static void keep(const char *key, const char *code) {
  cJSON *o = kept();
  if (!o)
    return;
  cJSON_DeleteItemFromObjectCaseSensitive(o, key);
  if (cJSON_GetArraySize(o) >= KEEP_MAX)
    cJSON_DeleteItemFromArray(o, 0); /* the oldest goes */
  cJSON *e = cJSON_CreateArray();
  cJSON_AddItemToArray(e, cJSON_CreateString(code));
  cJSON_AddItemToArray(e, cJSON_CreateNumber((double)today()));
  cJSON_AddItemToObject(o, key, e);
  store_set_node("origLangs", o); /* (changed in place: marks the store for writing) */
}
static const char *known(const char *key) {
  const cJSON *o = store_node("origLangs");
  const cJSON *e = cJSON_IsObject(o) ? cJSON_GetObjectItemCaseSensitive(o, key) : NULL;
  if (!cJSON_IsArray(e) || cJSON_GetArraySize(e) < 2)
    return NULL;
  const cJSON *c = cJSON_GetArrayItem(e, 0), *d = cJSON_GetArrayItem(e, 1);
  if (!cJSON_IsString(c) || !cJSON_IsNumber(d) || today() - (long)d->valuedouble > KEEP_DAYS)
    return NULL;
  return c->valuestring;
}
/* TMDB's two letters ("ko", "zh", "cn") as the app's three ("kor", "chi"); "-" when the stream text isn't read for it */
static void to_code(const char *iso, char out[4]) {
  char b[8];
  snprintf(out, 4, "-");
  if (!iso || !*iso)
    return;
  if (!strcmp(iso, "cn"))
    iso = "zh"; /* (TMDB's Cantonese) */
  subs_lang_canon(iso, b, sizeof b);
  if (strlen(b) == 3 && best_lang_known(b))
    snprintf(out, 4, "%s", b);
}
static int slot_of(const char *key) {
  for (int i = 0; i < 16; i++)
    if (!strcmp(Q[i].key, key))
      return i;
  return -1;
}
static void on_answer(int status, const unsigned char *body, size_t len, void *ud) {
  (void)len;
  int i = (int)(intptr_t)ud;
  if (i < 0 || i >= 16 || !Q[i].busy)
    return;
  Q[i].busy = 0;
  if (status < 200 || status >= 300 || !body) {
    Q[i].failAt = app_now(); /* asked again later; the default stands in */
    fprintf(stderr, "[audiolang] %s: TMDB answered %d, the default language stands in\n", Q[i].key, status);
    return;
  }
  cJSON *j = cJSON_Parse((const char *)body);
  const cJSON *t = NULL;
  if (Q[i].key[1] == ':')
    t = j; /* /movie/<n>, /tv/<n> */
  else {
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(j, "movie_results");
    if (!cJSON_GetArraySize(a))
      a = cJSON_GetObjectItemCaseSensitive(j, "tv_results");
    t = cJSON_GetArrayItem(a, 0);
  }
  const cJSON *ol = t ? cJSON_GetObjectItemCaseSensitive(t, "original_language") : NULL;
  char code[4];
  to_code(cJSON_IsString(ol) ? ol->valuestring : "", code);
  fprintf(stderr, "[audiolang] %s: original language %s (%s)\n", Q[i].key, code,
          cJSON_IsString(ol) ? ol->valuestring : "none");
  cJSON_Delete(j);
  keep(Q[i].key, code);
  Q[i].key[0] = 0;
  ver++;
}
static void ask(const char *key) {
  int i = slot_of(key);
  if (i >= 0 && (Q[i].busy || (Q[i].failAt && app_now() - Q[i].failAt < RETRY_SEC)))
    return;
  if (i < 0) {
    for (int k = 0; k < 16 && i < 0; k++)
      if (!Q[k].key[0])
        i = k;
    for (int k = 0; k < 16 && i < 0; k++)
      if (!Q[k].busy)
        i = k; /* an old failure makes room */
    if (i < 0)
      return; /* 16 in flight: asked again on a later call */
    snprintf(Q[i].key, sizeof Q[i].key, "%s", key);
  }
  char path[96];
  if (key[1] == ':')
    snprintf(path, sizeof path, "/%s/%s", key[0] == 't' ? "tv" : "movie", key + 2);
  else
    snprintf(path, sizeof path, "/find/%s?external_source=imdb_id", key);
  Q[i].busy = 1;
  Q[i].failAt = 0;
  if (!tmdb_request(path, on_answer, (void *)(intptr_t)i)) {
    Q[i].busy = 0; /* no key (yet): asked again later */
    Q[i].failAt = app_now();
  }
}
const char *audiolang_original(const char *type, const char *id) {
  char key[40];
  if (!title_key(type, id, key, sizeof key))
    return "-";
  const char *c = known(key);
  if (c)
    return c;
  ask(key);
  return "";
}
void audiolang_prefetch(const char *type, const char *id) {
  if (audiolang_auto() && audiolang_force())
    (void)audiolang_original(type, id);
}
void audiolang_for(const char *type, const char *id, char pri[4], char fb[4]) {
  pri[0] = fb[0] = 0;
  if (!audiolang_auto())
    return;
  const char *def = store_get("defaultAudioTrack", "eng");
  if (!*def)
    def = "eng";
  snprintf(pri, 4, "%s", def);
  if (!audiolang_force())
    return;
  const char *o = audiolang_original(type, id);
  if (!o[0] || o[0] == '-' || !strcmp(o, def) || (!strcmp(o, "por") && !strcmp(def, "pob")))
    return; /* not known (yet), or the default already */
  snprintf(pri, 4, "%s", o);
  snprintf(fb, 4, "%s", def);
}
void audiolang_langs(const char *type, const char *id, BestLangs *out) {
  memset(out, 0, sizeof *out);
  audiolang_for(type, id, out->pri, out->fb);
  snprintf(out->subs, sizeof out->subs, "%s", store_get("subsLang", ""));
}
