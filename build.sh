#!/bin/bash
set -euo pipefail

# Build script for Anime Player (Nintendo Switch homebrew, .nro).
# Requires Docker Desktop (WSL2 backend) or WSL2 + Ubuntu + devkitPro.

BUILD_DIR="cmake-build-switch"
BOREALIS_VENDOR_DIR="vendor/borealis"
SWITCH_PORTLIBS_DIR="vendor/switch-portlibs"
PORTLIBS_VOLUME="${PORTLIBS_VOLUME:-anime-player-portlibs}"
NO_CACHE=0
DOCKER_IMAGE="${DOCKER_IMAGE:-devkitpro/devkita64}"
APP_ONLY=0

for arg in "$@"; do
    case "$arg" in
        --clean)
            rm -rf "$BUILD_DIR"
            ;;
        --app-only)
            APP_ONLY=1
            ;;
        --no-cache)
            NO_CACHE=1
            ;;
    esac
done

# Verify vendored dependencies exist.
if [ ! -d "$BOREALIS_VENDOR_DIR" ] || [ ! -d "$SWITCH_PORTLIBS_DIR" ]; then
    echo "Missing vendored build dependencies."
    echo "Copy them from ytb-player:"
    echo "  cp -r ../ytb-player/vendor/borealis vendor/"
    echo "  cp -r ../ytb-player/vendor/switch-portlibs vendor/"
    echo "  cp -r ../ytb-player/vendor/quickjs vendor/"
    echo "  cp -r ../ytb-player/vendor/lunasvg vendor/"
    exit 1
fi

if [ "$NO_CACHE" -eq 1 ]; then
    docker volume rm -f "$PORTLIBS_VOLUME" >/dev/null 2>&1 || true
fi

if [ "$APP_ONLY" -eq 0 ]; then
    echo "Building custom portlibs (FFmpeg + mpv) for Switch..."
    docker run --rm \
      -v "$PORTLIBS_VOLUME:/portlibs-cache" \
      -v "$PWD:/work" -w /work \
      "$DOCKER_IMAGE" \
      bash -lc '
        set -euo pipefail
        if [ -n "$(find /portlibs-cache -mindepth 1 -maxdepth 1 -print -quit 2>/dev/null)" ]; then
          echo "Restoring cached portlibs..."
          cp -a /portlibs-cache/. /opt/devkitpro/portlibs/switch/
        fi
        ./vendor/switch-portlibs/build_custom_portlibs.sh --skip-mpv --skip-app
        MPV_PC=/opt/devkitpro/portlibs/switch/lib/pkgconfig/mpv.pc
        if [ -f "$MPV_PC" ] && ! grep -q "mbedtls" "$MPV_PC"; then
          sed -i "s#^Libs\\.private: .*#& -lmbedtls -lmbedx509 -lmbedcrypto#" "$MPV_PC"
        fi
        find /portlibs-cache -mindepth 1 -maxdepth 1 -exec rm -rf {} + 2>/dev/null || true
        cp -a /opt/devkitpro/portlibs/switch/. /portlibs-cache/
      '
fi

echo "Configuring CMake for Switch..."
docker run --rm \
  -v "$PORTLIBS_VOLUME:/portlibs-cache" \
  -v "$PWD:/work" -w /work \
  "$DOCKER_IMAGE" \
  bash -lc '
    set -euo pipefail
    if [ -n "$(find /portlibs-cache -mindepth 1 -maxdepth 1 -print -quit 2>/dev/null)" ]; then
      cp -a /portlibs-cache/. /opt/devkitpro/portlibs/switch/
    fi
    source /opt/devkitpro/switchvars.sh
    export PATH=/opt/devkitpro/devkitA64/bin:$PATH
    cmake -B '\"$BUILD_DIR\"' \
      -DCMAKE_BUILD_TYPE=Release \
      -DPLATFORM_SWITCH=ON \
      -DUSE_DEKO3D=OFF
    cmake --build '\"$BUILD_DIR\"' -j$(nproc) --target anime-player.nro
    chown -R '\"$(id -u):$(id -g)\"' /work/'"$BUILD_DIR"'
  '

echo ""
echo "Build complete: $BUILD_DIR/anime-player.nro"
echo ""
echo "Install on Switch:"
echo "  mkdir -p /mnt/sd/switch/anime-player"
echo "  cp $BUILD_DIR/anime-player.nro /mnt/sd/switch/anime-player/anime-player.nro"
echo "  cp resources/icon/icon.jpg /mnt/sd/switch/anime-player/icon.png"
echo ""
echo "Launch from Homebrew Menu (hold R when starting a game for full memory)."
