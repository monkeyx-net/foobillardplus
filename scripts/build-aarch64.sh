#!/bin/sh
# Build an aarch64 (arm64) binary for PortMaster handhelds (RK3326 etc.)
# inside an Ubuntu 20.04 arm64 container. glibc 2.31 keeps the binary
# compatible with the firmwares PortMaster supports.
#
# On an x86_64 host this needs qemu-user-static with binfmt_misc, e.g.
#   docker run --privileged --rm tonistiigi/binfmt --install arm64
# On an arm64 host (or inside an arm64 chroot) you can skip docker and run
#   cmake -S . -B build-aarch64 -DFOO_PORTMASTER=ON && cmake --build build-aarch64
#
# Usage: scripts/build-aarch64.sh [extra cmake args]
set -e

IMAGE=${IMAGE:-ubuntu:20.04}
BUILD_DIR=${BUILD_DIR:-build-aarch64}
SRC=$(cd "$(dirname "$0")/.." && pwd)

docker run --rm --platform linux/arm64 \
  -v "$SRC":/src -w /src \
  -e BUILD_DIR="$BUILD_DIR" -e HOST_UID="$(id -u)" -e HOST_GID="$(id -g)" \
  "$IMAGE" sh -c '
    set -e
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -qq
    apt-get install -y -qq --no-install-recommends \
      build-essential cmake pkg-config libsdl2-dev libsdl2-mixer-dev \
      libfreetype6-dev libpng-dev libgles2-mesa-dev >/dev/null
    cmake -S . -B "$BUILD_DIR" -DFOO_PORTMASTER=ON "$@"
    cmake --build "$BUILD_DIR" -j"$(nproc)"
    strip "$BUILD_DIR/foobillardplus"
    chown -R "$HOST_UID:$HOST_GID" "$BUILD_DIR"
  ' sh "$@"

echo "Built $BUILD_DIR/foobillardplus"
file "$SRC/$BUILD_DIR/foobillardplus" 2>/dev/null || true
