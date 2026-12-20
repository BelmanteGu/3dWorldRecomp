#!/bin/sh
# Super Mario 3D World: the shaders and pipelines a phone needs, recorded on the PC, as assets of the APK
# (android/app/local-assets, git-ignored: made from your game files, like the APK).
#
#   tools/sm3dw_phone_pack.sh PC_PACK PC_RECIPES REFERENCE [clamp|noclamp]
#
# PC_PACK, PC_RECIPES: shaderpack.bin and vk-*.recipes of a hidden PC run that renders like the phone. For a GPU
#   without dynamic rendering and depth clamp (Mali-G52): WWHD_VK_FORCE_API=1.1 WWHD_VK_FORCE_RENDERPASS=1
#   WWHD_VK_FORCE_DEPTH_CLAMP_EMULATION=1 WWHD_VK_SKIP_PENDING=0, all in the same run.
# REFERENCE: a shaderpack.bin recorded by the APK's own build on a phone (tools/sm3dw_shader_pack.sh pull). The PC's
#   glslang is not the APK's, and the game ignores a pack with the other one's fingerprint: the pack takes the
#   reference's after a check that every shader both have is the same (tools/shaderpack.py retag).
#   Or the word "stamp", with no phone at hand: the fingerprint of the APK's build is computed (translator version and
#   glslang below; the PC pack must come from a run with WWHD_NAN_CLAMP=1, as every phone translates).
# Several runs: first tools/shaderpack.py merge and tools/recipe_pack.py merge.
# noclamp (default): for GPUs without the depthClamp feature. The name of the recipe asset says which.
set -e
cd "$(dirname "$0")/.."
PACK=${1:?PC_PACK}; RECIPES=${2:?PC_RECIPES}; REF=${3:?REFERENCE}; KIND=${4:-noclamp}
case "$KIND" in clamp|noclamp) ;; *) echo "clamp or noclamp"; exit 2;; esac
[ "$(head -c 8 "$RECIPES")" = WWVKPR02 ] || { echo "$RECIPES: not a recipe database"; exit 1; }
OUT=android/app/local-assets; mkdir -p "$OUT"
if [ "$REF" = stamp ]; then
  VERSION=$(sed -n 's/^constexpr uint32_t kTranslatorVersion = \([0-9]*\);.*/\1/p' runtime/src/gfx/vulkan/shader_pack.cpp)
  python3 -I tools/shaderpack.py stamp "$OUT/shaderpack.bin.new" "$PACK" "$VERSION" "${APK_GLSLANG:-16.0.0}"
else
  python3 -I tools/shaderpack.py retag "$OUT/shaderpack.bin.new" "$PACK" "$REF"
fi
FP=$(python3 -I tools/shaderpack.py info "$OUT/shaderpack.bin.new" | sed -n 's/.*fingerprint \([0-9a-f]\{16\}\).*/\1/p')
[ -n "$FP" ] || { echo "no fingerprint"; exit 1; }
mv "$OUT/shaderpack.bin.new" "$OUT/shaderpack.bin"
rm -f "$OUT"/pipelines-*-"$KIND".recipes
cp "$RECIPES" "$OUT/pipelines-$FP-$KIND.recipes"
ls -l "$OUT"
