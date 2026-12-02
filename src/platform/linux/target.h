/* What the Linux desktop package has and how it behaves. The shared code reads these instead of asking which OS it is on;
   tools/build.sh includes this file in every source file. Arch Linux / Omarchy, x86-64, SDL2 + desktop GL + system libmpv. */
#ifndef SB_TARGET_H
#define SB_TARGET_H
#define SB_PKG_KIND "_linux.tar.gz"
#define SB_DL_SUFFIX ".so"
#define SB_LINUX 1 /* the native Linux desktop target (tools/targets/linux.sh) */
#define SB_HAS_USB 1
#define SB_HAS_CAST 0 /* the receiver would listen on every network at start: a firewall prompt on first launch */
#define SB_HAS_DTS 0 /* mpv decodes DTS and TrueHD itself */
#define SB_VIDEO_UNDER                                                                       \
  1 /* the video is a texture put under each finished frame, showing where it is see-through (video_linux.c) */
#define SB_TV_PACER 1 /* the frame loop's own pacing */
#define SB_VSYNC_DEFAULT                                                                        \
  0 /* never the driver's: a swap that waits for the screen blocks for ever while the window is hidden from it */
#define SB_POINTER 1 /* a mouse: rows hold still under it (board.c) */
#define SB_WINDOWED 1 /* a desktop window: resized, fullscreen, minimised; a mouse and a keyboard */
#define SB_ADAPTIVE_LAYOUT 1 /* use the entire window without stretching the 16:9 design */
#define SB_STATIC_CURL 1 /* the system's libcurl, linked */
#define SB_CACHE_MB 400
#define SB_IMG_BUDGET_MB 96
#define SB_UP_BUDGET_KB                                                                       \
  4096 /* a desktop GPU takes RGBA uploads at GB/s: the TV's 320 KB a frame (sized for its CPU-side texel swizzle and  \
          4-8x smaller ETC pictures) let only about one RGBA poster go up per frame, so rows filled slowly */
#define SB_UP_PER_FRAME 32 /* (the 3 ms a frame cap in pump_loads still holds) */
#define SB_CRASH_TO_SYSTEM 1 /* a crash is logged, then handed to the system (its crash reporter) */
#define SB_CAPS_FROM_ENV 1 /* what the display and decoders can do arrives in SB_TVCAPS (plat_pre_init sets it) */
#define SB_P2P_DISK_ONLY                                                                       \
  1 /* the P2P window in the data folder as 16 MB segment files (no hole punching here, no RAM-backed /tmp) */
#define SB_REMOTE_GUIDE 0 /* the first-start tour leaves out the remote's keys */
#define SB_PHONE_TYPE 0 /* no "Type on your phone" code in Search: a keyboard types */
#define SB_MANUAL_UPDATE 1 /* no installer: a new package opens in the browser */
#define SB_UPDATE_IN_BROWSER 1
#endif
