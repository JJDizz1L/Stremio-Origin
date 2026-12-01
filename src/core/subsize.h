#pragma once
#include <stdlib.h>
/* The subtitles' size: "subtitleSize" holds an id. 0..6 are the first sizes (72 .. 180 %) and keep their meaning, so a
   saved choice and an older build stay right; 7..13 came later for steps of 10 % (#29). An older build reads 7..13 as
   its default, 100 %. */
static const int SUBSIZE_PCT[] = { 72, 80, 100, 120, 140, 160, 180, 90, 110, 130, 150, 170, 190, 200 };
#define SUBSIZE_N ((int)(sizeof SUBSIZE_PCT / sizeof *SUBSIZE_PCT))
#define SUBSIZE_DEF 2
/* the ids smallest first: the order the choices are shown and stepped through */
static const int SUBSIZE_ORDER[] = { 0, 1, 7, 2, 8, 3, 9, 4, 10, 5, 11, 6, 12, 13 };
static inline int subsize_id(const char *v) {
  int i = v && *v ? atoi(v) : SUBSIZE_DEF;
  return i < 0 || i >= SUBSIZE_N ? SUBSIZE_DEF : i;
}
static inline int subsize_next(int id) { /* the next larger, after the largest the smallest */
  for (int k = 0; k < SUBSIZE_N; k++)
    if (SUBSIZE_ORDER[k] == id)
      return SUBSIZE_ORDER[(k + 1) % SUBSIZE_N];
  return SUBSIZE_DEF;
}
