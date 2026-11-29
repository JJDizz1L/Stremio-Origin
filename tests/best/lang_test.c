/* The audio-language order of streams (Settings > Audio): how each stream's text fits the wanted languages, and that
   the pick prefers the wanted one. tests/best/lang.sh builds and runs it. */
#include "core/best.h"
#include <stdio.h>
#include <string.h>

const char *T(const char *en) {
  return en;
}
const char *T1(const char *en, const char *k, const char *v) {
  (void)k;
  (void)v;
  return en;
}
const TvCaps *best_caps(void) {
  return NULL;
}
double best_net_mbps(void) {
  return 0;
}

static int fails;
static Stream mk(const char *name, const char *title) {
  Stream s;
  memset(&s, 0, sizeof s);
  snprintf(s.name, sizeof s.name, "%s", name);
  snprintf(s.title, sizeof s.title, "%s", title);
  snprintf(s.url, sizeof s.url, "https://x/%s", title);
  return s;
}
static void tier(const char *title, const BestLangs *L, int want) {
  Stream s = mk("Addon", title);
  int got = best_lang_tier(&s, L);
  if (got != want) {
    printf("FAIL tier(\"%s\", %s/%s) = %d, want %d\n", title, L->pri, L->fb, got, want);
    fails++;
  }
}
int main(void) {
  BestLangs kor = { "kor", "eng", "" }, hin = { "hin", "", "" }, tel = { "tel", "hin", "" }, off = { "", "", "" };
  /* Force original language on a Korean film, English the default */
  tier("Parasite 2019 1080p KOR WEB-DL", &kor, 0);
  tier("Parasite 2019 1080p Korean DDP5.1", &kor, 0);
  tier("Parasite 2019 1080p ENG Dub", &kor, 1);
  tier("Parasite 2019 1080p BluRay x264", &kor, 2); /* none named: the original */
  tier("Parasite 2019 1080p MULTI", &kor, 2);
  tier("Parasite 2019 1080p Russian Dub", &kor, 3);
  tier("Parasite 2019 1080p \xf0\x9f\x87\xb0\xf0\x9f\x87\xb7", &kor, 0); /* the flag */
  /* Hindi the default */
  tier("Movie 2024 1080p Hindi DD5.1", &hin, 0);
  tier("Movie 2024 1080p [Hindi + English]", &hin, 0);
  tier("Movie 2024 1080p English", &hin, 2);
  tier("Movie 2024 1080p Tamil", &hin, 3);
  /* subtitles are not the sound */
  tier("Movie 2024 1080p English Hindi Subs", &hin, 2);
  tier("Movie 2024 1080p English ESub Hindi", &hin, 2);
  tier("Movie 2024 1080p Tamil Subtitles", &tel, 2);
  /* Indian languages by name; the India flag is Hindi only when no other is named */
  tier("RRR 2022 1080p Telugu", &tel, 0);
  tier("RRR 2022 1080p Hindi", &tel, 1);
  tier("RRR 2022 1080p Telugu \xf0\x9f\x87\xae\xf0\x9f\x87\xb3", &tel, 0);
  tier("RRR 2022 1080p Malayalam \xf0\x9f\x87\xae\xf0\x9f\x87\xb3", &tel, 3);
  tier("RRR 2022 1080p \xf0\x9f\x87\xae\xf0\x9f\x87\xb3", &tel, 1);
  tier("Hotel Mumbai 2018 1080p", &tel, 2); /* "tel" in a word is no Telugu */
  /* two-letter codes, as addons list them */
  tier("Parasite 1080P Remux \xe2\x9c\x93 KO \xc2\xb7 SUB (EN)", &kor, 0); /* SELection's own words */
  tier("Parasite 1080P \xe2\x9c\x93 EN \xc2\xb7 SUB (KO)", &kor, 1);
  tier("Movie 1080p \xf0\x9f\x97\xa3 HI | TA | TE", &tel, 0);
  tier("Movie 1080p EN / HI", &hin, 0); /* beside another code */
  tier("Movie 1080p SUB EN \xc2\xb7 HI", &hin, 2); /* subtitles */
  tier("Movie 1080p \xe2\x9c\x93 RU \xc2\xb7 SUB (KO)", &kor, 3);
  tier("IT 2017 1080p BluRay", &kor, 2); /* a name, not Italian */
  tier("Say HI to the Movie 1080p", &hin, 2);
  tier("IT \xc2\xb7 2017 1080p", &kor, 2); /* a separator alone isn't a list */
  /* Auto audio track off: no order */
  tier("Parasite KOR", &off, 2);
  tier("Parasite Russian", &off, 2);
  if (!best_lang_known("tam") || !best_lang_known("pob") || best_lang_known("xyz") || best_lang_known("")) {
    printf("FAIL best_lang_known\n");
    fails++;
  }
  /* the pick: same quality, the wanted language wins */
  Stream a = mk("Addon", "Parasite 2019 1080p WEB-DL ENG"), b = mk("Addon", "Parasite 2019 1080p WEB-DL KOR");
  const Stream *l[2] = { &a, &b };
  const Stream *p = best_pick_l(l, 2, 130, NULL, 100, NULL, &kor);
  if (p != &b) {
    printf("FAIL pick: %s\n", p ? p->title : "none");
    fails++;
  }
  p = best_pick_l(l, 2, 130, NULL, 100, NULL, &hin);
  if (p != &a) { /* English beats a language named that isn't wanted */
    printf("FAIL pick hin: %s\n", p ? p->title : "none");
    fails++;
  }
  printf(fails ? "%d failed\n" : "all passed\n", fails);
  return fails != 0;
}
