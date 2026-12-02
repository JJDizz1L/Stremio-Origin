/* Linux desktop (Arch / Omarchy): a window, keyboard keys standing in for the remote. */
#include "platform/plat.h"
#include "core/keys.h"
#include "core/applog.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#include <ctype.h>
#include <dirent.h>

static char assetDir[1024], dataDir[1024];
static SDL_Window *win; /* for the fullscreen toggle (leaving it restores the tiled/floating window) */
static int wantFs; /* the state asked for: some compositors resize without ever reporting fullscreen back */
static int drm_lines(void) { /* the tallest mode of a connected output (SDL is not up yet) */
  int best = 0;
  DIR *d = opendir("/sys/class/drm");
  if (!d)
    return 0;
  struct dirent *e;
  while ((e = readdir(d)) != NULL) {
    char p[256], st[16], line[64];
    FILE *f;
    int w, h;
    if (e->d_name[0] == '.')
      continue;
    snprintf(p, sizeof p, "/sys/class/drm/%s/status", e->d_name);
    f = fopen(p, "r");
    if (!f)
      continue;
    st[0] = 0;
    if (!fgets(st, sizeof st, f) || strncmp(st, "connected", 9)) {
      fclose(f);
      continue;
    }
    fclose(f);
    snprintf(p, sizeof p, "/sys/class/drm/%s/modes", e->d_name);
    f = fopen(p, "r");
    if (!f)
      continue;
    while (fgets(line, sizeof line, f)) {
      w = h = 0;
      if (sscanf(line, "%dx%d", &w, &h) == 2 && h > best)
        best = h;
    }
    fclose(f);
  }
  closedir(d);
  return best;
}

void plat_pre_init(const char *appId) { (void)appId;
  const char *a = getenv("SB_ASSETS");
  if (a) snprintf(assetDir, sizeof assetDir, "%s", a);
  else if (access("/usr/share/stremio-origin/assets", R_OK) == 0) snprintf(assetDir, sizeof assetDir, "%s", "/usr/share/stremio-origin/assets");
  else if (access("assets", R_OK) == 0) snprintf(assetDir, sizeof assetDir, "%s", "assets");
  else { /* launched from anywhere: beside the checkout (build/linux/stremioorigin -> ../../assets) */
    char exe[1024] = "";
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n > 0) { exe[n] = 0; char *sl = strrchr(exe, (int)'/'); if (sl) *sl = 0; snprintf(assetDir, sizeof assetDir, "%s/../../assets", exe); }
    if (!assetDir[0] || access(assetDir, R_OK) != 0) snprintf(assetDir, sizeof assetDir, "%s", "assets");
  }
  const char *xdg = getenv("XDG_DATA_HOME"); const char *h = getenv("HOME");
  if (xdg && xdg[0]) snprintf(dataDir, sizeof dataDir, "%s/StremioOrigin", xdg);
  else if (h) snprintf(dataDir, sizeof dataDir, "%s/.local/share/StremioOrigin", h);
  else snprintf(dataDir, sizeof dataDir, "/tmp/StremioOrigin");
  char cmd[1200]; snprintf(cmd, sizeof cmd, "mkdir -p \"%s\"", dataDir); if (system(cmd)) {}
  applog_start(dataDir);
#if SB_CAPS_FROM_ENV
  /* what mpv and this display can do (best.c reads it at start): the panel's height picks
     4K or HD, everything else decodes (HDR tone-mapped). SB_TVCAPS in the environment wins. */
  if (!getenv("SB_TVCAPS")) {
    int lines = drm_lines();
    char caps[160];
    snprintf(caps, sizeof caps, "maxRes=%d,hdr=1,dv=1,av1=1,dts=1,truehd=1,ac3=1,eac3=1", lines >= 2160 ? 2160 : 1080);
    setenv("SB_TVCAPS", caps, 0);
  }
#endif
}
void plat_post_window(SDL_Window *w) { win = w; }
const char *plat_asset_dir(void) { return assetDir; }
const char *plat_data_dir(void) { return dataDir; }
void plat_window_size(int *w, int *h, Uint32 *flags) {
  const char *s = getenv("SB_WINDOW"); int ww = 1280, hh = 720;
  if (s && sscanf(s, "%dx%d", &ww, &hh) == 2 && ww > 100 && hh > 100) {}
  *w = ww; *h = hh; *flags = SDL_WINDOW_OPENGL | SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_RESIZABLE;
}
int plat_map_key(const SDL_KeyboardEvent *e) {
  switch (e->keysym.sym) {
    case SDLK_LEFT: return K_LEFT; case SDLK_RIGHT: return K_RIGHT; case SDLK_UP: return K_UP; case SDLK_DOWN: return K_DOWN;
    case SDLK_RETURN: case SDLK_KP_ENTER: return K_OK;
    case SDLK_ESCAPE: case SDLK_BACKSPACE: return K_BACK;
    case SDLK_SPACE: return K_PLAYPAUSE;
    case SDLK_F1: return K_RED; case SDLK_F2: return K_GREEN; case SDLK_F3: return K_YELLOW; case SDLK_F4: return K_BLUE;
    case SDLK_COMMA: return K_REW; case SDLK_PERIOD: return K_FF;
    case SDLK_PAGEUP: return K_CH_UP; case SDLK_PAGEDOWN: return K_CH_DOWN;
    default: return K_NONE;
  }
}
const char *plat_device_name(void) { return "Linux"; }
int plat_text_input(void) { return getenv("SB_NO_TEXTINPUT") ? 0 : 1; }
void plat_thread_background(int nice) { (void)nice; }
int plat_mem_total_mb(void) { struct sysinfo si; if (sysinfo(&si)) return 0; return (int)((si.totalram * si.mem_unit) >> 20); }
int plat_lifecycle(const SDL_Event *e) {
  if (e->type == SDL_WINDOWEVENT) { if (e->window.event == SDL_WINDOWEVENT_RESTORED) return 1; if (e->window.event == SDL_WINDOWEVENT_MINIMIZED) return -1; }
  return 0;
}
const char *plat_ui_locale(void) { return NULL; }
char *plat_luna_call(const char *uri, const char *payload, int timeoutMs) { (void)uri; (void)payload; (void)timeoutMs; return NULL; }
unsigned long plat_luna_subscribe(const char *uri, const char *payload, PlatLunaCb cb, void *ud) { (void)uri; (void)payload; (void)cb; (void)ud; return 0; }
void plat_luna_cancel(unsigned long handle) { (void)handle; }
void plat_luna_pump(void) {}
int plat_luna_send(const char *uri, const char *payload) { (void)uri; (void)payload; return 0; }
int plat_panel_lines(void) { SDL_DisplayMode m; if (SDL_GetDesktopDisplayMode(0, &m) == 0 && m.h > 0) return m.h; return 0; } /* the desktop's own height: the caps' maxRes (a 4K screen keeps 4K streams) */
int plat_fullscreen_on(void) {
  if (wantFs)
    return 1;
  if (!win)
    return 0;
  Uint32 f = SDL_GetWindowFlags(win);
  return (f & (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
}
void plat_fullscreen_toggle(void) {
  int full = plat_fullscreen_on();
  wantFs = !full;
  if (!win)
    return;
  SDL_SetWindowFullscreen(win, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
  fprintf(stderr, "[window] %s\n", full ? "windowed" : "fullscreen");
}
/* a frame drawn by fn while the window's border is dragged (the app's loop waits then) */
static void (*liveDraw)(void);
static int live_watch(void *ud, SDL_Event *e) {
  (void)ud;
  if (liveDraw && e->type == SDL_WINDOWEVENT &&
      (e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e->window.event == SDL_WINDOWEVENT_EXPOSED))
    liveDraw();
  return 1;
}
void plat_live_draw(void (*fn)(void)) {
  if (!liveDraw)
    SDL_AddEventWatch(live_watch, NULL);
  liveDraw = fn;
}
/* the country from the locale (en_IE.UTF-8 -> "IE"), or NULL: the locale's is used */
const char *plat_country(void) {
  static char cc[4];
  static int done;
  const char *l;
  if (done)
    return cc[0] ? cc : NULL;
  done = 1;
  l = getenv("LC_ALL");
  if (!l || !l[0])
    l = getenv("LANG");
  if (l && (l = strchr(l, '_')) && isalpha((unsigned char)l[1]) && isalpha((unsigned char)l[2])) {
    cc[0] = (char)toupper((unsigned char)l[1]);
    cc[1] = (char)toupper((unsigned char)l[2]);
    cc[2] = 0;
  }
  return cc[0] ? cc : NULL;
}
void plat_cursor_visible(int on) { SDL_ShowCursor(on ? SDL_ENABLE : SDL_DISABLE); }
int plat_color_keys(void) { return 1; } /* F1-F4 stand in for them */
int plat_random(void *buf, int n) {
  FILE *f = fopen("/dev/urandom", "rb");
  if (!f)
    return 0;
  size_t g = fread(buf, 1, (size_t)n, f);
  fclose(f);
  return g == (size_t)n;
}
/* phones only (core/form.h): nothing to turn, hide or buzz here */
void plat_orientation(int landscape) { (void)landscape; }
void plat_immersive(int on) { (void)on; }
void plat_haptic(void) {}
void plat_safe_area(int *top, int *bottom, int *left, int *right) { *top = *bottom = *left = *right = 0; }
int plat_brightness_get(void) { return -1; }
int plat_brightness_set(int pct) {
  (void)pct;
  return 0;
}
int plat_sysvol_get(void) { return -1; }
int plat_sysvol_set(int pct) {
  (void)pct;
  return 0;
}
void plat_gesture_insets(int *left, int *top, int *right, int *bottom) { *left = *top = *right = *bottom = 0; }
unsigned plat_touch_cancel_event(void) { return 0; }
int plat_open_url(const char *url) {
  if (!url || (strncmp(url, "https://", 8) && strncmp(url, "http://", 7)))
    return 0;
  return SDL_OpenURL(url) == 0;
}