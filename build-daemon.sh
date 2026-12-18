#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_LATEST_HOME:-${ANDROID_NDK_ROOT:-}}}"
if [ -z "$NDK" ] && [ -n "${ANDROID_HOME:-}" ]; then NDK="$(ls -d "$ANDROID_HOME"/ndk/* 2>/dev/null | sort -V | tail -1)"; fi
[ -d "$NDK" ] || { echo "E02: NDK tidak ditemukan (set ANDROID_NDK_HOME)"; exit 2; }
CC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang"
[ -x "$CC" ] || { echo "E02: compiler tidak ada: $CC"; exit 2; }
OUT=app/src/main/jniLibs/arm64-v8a/libalsad.so
mkdir -p "$(dirname "$OUT")"
"$CC" -O2 -Wall -pie -fPIE -o "$OUT" app/src/main/cpp/alsad.c
ls -lh "$OUT"
