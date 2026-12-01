#!/bin/bash
# tools/ci/keys.sh [android]: the app keys file, and with android the APK signing key, for the release workflow.
#   RELEASE=true  the real ones, from the repository's secrets, which the workflow passes as KEYS_ENV (the whole
#                 keys.env), ANDROID_JKS_B64 (secret ANDROID_RELEASE_JKS_B64, the keystore in base64) and ANDROID_JKS_PASS
#                 (secret ANDROID_RELEASE_PASS). The keystore is checked against
#                 packaging/android/release-cert.sha256 before anything is built with it.
#   otherwise     a dry run: placeholder Nuvio settings, and a throwaway signing key whose certificate goes to
#                 ANDROID_CERT_SHA256 (release.sh build checks the APKs against it)
# Nothing secret is printed.
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/../paths.sh"
die() { echo "STOPPED: $*" >&2; exit 1; }
umask 077; mkdir -p "$ORIGIN_BUILD/keys"
if [ "${RELEASE:-}" = true ]; then
  [ -n "${KEYS_ENV:-}" ] || die "no KEYS_ENV secret"
  printf '%s\n' "$KEYS_ENV" | tr -d '\r' > "$KEYS"
  grep -q '^NUVIO_SUPABASE_URL=.' "$KEYS" && grep -q '^NUVIO_SUPABASE_ANON_KEY=.' "$KEYS" || die "KEYS_ENV has no Nuvio settings"
  echo "app keys: from KEYS_ENV ($(grep -c '=' "$KEYS") settings)"
else
  printf 'NUVIO_SUPABASE_URL=https://dry-run.invalid\nNUVIO_SUPABASE_ANON_KEY=dry-run\n' > "$KEYS"
  echo "app keys: placeholders (dry run)"
fi
[ "${1:-}" = android ] || exit 0

KS="$ORIGIN_BUILD/keys/android-release.jks"; KP="$ORIGIN_BUILD/keys/android-release.pass"
cert() { keytool -list -v -keystore "$KS" -storepass "$(cat "$KP")" -alias stremioorigin | sed -n 's/.*SHA256: //p' | head -1 | tr -d ':' | tr 'A-F' 'a-f'; }
if [ "${RELEASE:-}" = true ]; then
  [ -n "${ANDROID_JKS_B64:-}" ] && [ -n "${ANDROID_JKS_PASS:-}" ] || die "no ANDROID_RELEASE_JKS_B64 / ANDROID_RELEASE_PASS secret"
  printf '%s' "$ANDROID_JKS_B64" | tr -d '\r\n ' | base64 -d > "$KS"
  printf '%s' "$ANDROID_JKS_PASS" | tr -d '\r\n' > "$KP"
  [ "$(cert)" = "$(tr -d '[:space:]' < "$ROOT/packaging/android/release-cert.sha256")" ] ||
    die "the ANDROID_RELEASE_JKS_B64 secret is not the release key (packaging/android/release-cert.sha256): updates would not install"
  echo "signing key: the release key"
else
  head -c 24 /dev/urandom | base64 | tr -d '/+=' > "$KP"
  keytool -genkeypair -keystore "$KS" -storetype PKCS12 -alias stremioorigin -keyalg RSA -keysize 2048 -validity 1 \
    -storepass "$(cat "$KP")" -keypass "$(cat "$KP")" -dname "CN=Origin dry run" > /dev/null
  echo "ANDROID_CERT_SHA256=$(cert)" >> "${GITHUB_ENV:-/dev/null}"
  echo "signing key: a throwaway one (dry run)"
fi
