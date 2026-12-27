set -e; : "${ROOT:?the folder that holds PortableKit and Unplugged, deps/ and thirdparty/ (docs/BUILDING.md)}"; ROOTW="$(cygpath -m "$ROOT")"; cd "$ROOT"
export DEVKITPRO=/opt/devkitpro PATH=/opt/devkitpro/devkitA64/bin:/opt/devkitpro/tools/bin:$PATH
cmake -S $ROOT/Unplugged -B $ROOT/switch-kit-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake -DPORTABLEKIT_RENDERER=ON -DPSPRECOMP_BUILD_TESTS=OFF \
  -DPORTABLEKIT_FFMPEG=system -DPORTABLEKIT_GENERATED_DIR=$ROOT/switch-kit-empty -DPORTABLEKIT_NO_KEYS=ON \
  -DPORTABLEKIT_RELEASE=ON -DPORTABLEKIT_SWITCH_SDL3_HEADERS=$ROOT/deps/SDL3-3.4.16/include \
  -DPORTABLEKIT_SWITCH_VULKAN_HEADERS=/c/VulkanSDK/1.4.363.0/Include &&
cmake --build $ROOT/switch-kit-build -j 6
