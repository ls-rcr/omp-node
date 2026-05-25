#!/bin/bash

# Available configs: Debug, [RelWithDebInfo], Release, MinSizeRel
[[ -z "$CONFIG" ]] \
&& config=RelWithDebInfo \
|| config="$CONFIG"

[[ -z "$TARGET_BUILD_ARCH" ]] \
&& target_build_arch=x64 \
|| target_build_arch="$TARGET_BUILD_ARCH"

docker build \
    -t omp-node/build:ubuntu-18.04 ./ \
|| exit 1

folders=('build')
for folder in "${folders[@]}"; do
    if [[ ! -d "./${folder}" ]]; then
        mkdir ${folder}
    fi
    if [[ "$OSTYPE" != "msys" && "$OSTYPE" != "cygwin" && -z "$WSLENV" ]]; then
        sudo chown -R 1000:1000 ${folder} || exit 1
    fi
done

if command -v cygpath &>/dev/null; then
    MOUNT_ROOT=$(cygpath -u "$PWD/..")
    MOUNT_BUILD=$(cygpath -u "$PWD/build")
else
    MOUNT_ROOT="$PWD/.."
    MOUNT_BUILD="$PWD/build"
fi

MSYS_NO_PATHCONV=1 docker run \
    --rm \
    -t \
    -w /code \
    -v "$MOUNT_ROOT":/code \
    -v "$MOUNT_BUILD":/code/build \
    -e CONFIG=${config} \
    -e TARGET_BUILD_ARCH=${target_build_arch} \
    omp-node/build:ubuntu-18.04
