# The native Linux desktop target: Arch / Omarchy, SDL2 + desktop GL + system libmpv (real playback).
# Sourced by tools/build.sh.
CC="${HOSTCC:-cc}"; WEBPCC="$CC"; CXX="${HOSTCXX:-c++}"; AR=ar
PLAT=linux
MODULES_OFF="core/cast.c core/castlink.c"   # no receiver on a desktop build (SB_HAS_CAST=0)
B="$BUILD_ROOT/linux$BSUF"
case "$(uname -m)" in
  x86_64|i?86) webp_skip() { case "$1" in *_neon*) return 0;; esac; return 1; };;
  *)           webp_skip() { case "$1" in *_sse*) return 0;; esac; return 1; };;
esac
prepare_target() {
  local s="$B/shim"; mkdir -p "$s/OpenGL"
  for h in gl gl3; do printf '#define GL_GLEXT_PROTOTYPES 1\n#include <GL/gl.h>\n#include <GL/glext.h>\n' > "$s/OpenGL/$h.h"; done
}
TFLAGS="-I$B/shim $(sdl2-config --cflags)"
LIBS="$(sdl2-config --libs) -lGL -lmpv -lcurl -lz -ldl -lpthread -lm"

link_app() {
  $CXX $OPT -o "$B/stremioorigin" "${OBJS[@]}" "$B/tp/libass.a" "$B/tp/libtp.a" $LIBS
  ls -l "$B/stremioorigin" | awk '{printf "%s  %.1f MB\n", $NF, $5/1048576}'
}
