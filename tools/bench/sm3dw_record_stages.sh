#!/bin/bash
# Records the shaders and pipelines of every course, hidden, for the packs a player gets before the first visit.
# Needs a save with World Flower open and the character at Flower-12 (a 100% save): a copy of StageList.szs makes that
# node open the course of the turn. One game at a time, limited memory, everything on disk; courses already done are
# skipped, so it can be stopped and started again.
#   tools/bench/sm3dw_record_stages.sh WORK SAVE_USER_DIR START_PACK [STAGE...]
# Environment: WWHD_BIN, GAME, GPU (default Intel), MEM (default 3G), EXTRA ("VAR=value ...")
cd "$(dirname "$0")/../.." || exit 1
WORK=${1:?WORK}; SAVE=${2:?SAVE_USER_DIR}; PACK=${3:?START_PACK}; shift 3
BIN=${WWHD_BIN:-build/vk/wwhd}; GAME=${GAME:-game3dw}; LIST=$GAME/content/SystemData/StageList.szs
mkdir -p "$WORK"/{config,spirv,pipe,logs,feitas,fotos}; [ -f "$WORK/pack.bin" ] || cp "$PACK" "$WORK/pack.bin" || exit 1
[ $# -gt 0 ] || set -- $(python3 -I tools/bench/stage_list_patch.py "$LIST" --list | awk '{print $3}' | awk '!s[$0]++')
n=0; for G in "$@"; do n=$((n+1)); [ -e "$WORK/feitas/$G" ] && continue
  V=$WORK/save; rm -rf "${V:?}/user"; mkdir -p "$V"; cp -r "$SAVE" "$V/user"; mkdir -p "$WORK/fotos/$G"
  python3 -I tools/bench/stage_list_patch.py "$LIST" "$WORK/StageList.szs" ArrangeBossParadeStage "$G" >/dev/null 2>&1 || { echo "$G: not in the list"; continue; }
  t=$SECONDS
  systemd-run --user --scope --quiet -p MemoryMax=${MEM:-3G} -p MemorySwapMax=512M env SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy XDG_CONFIG_HOME="$WORK/config" \
    WWHD_VK_DEVICE=${GPU:-Intel} WWHD_PRESET=none WWHD_LANGUAGE=9 WWHD_DRC_MODE=window WWHD_VK_SKIP_PENDING=0 WWHD_RES_SCALE=0.25 WWHD_BENCH=circus WWHD_BENCH_CAP_STAGE=1 \
    WWHD_BENCH_STAGE="$G" WWHD_BENCH_STAGELIST="$WORK/StageList.szs" WWHD_BENCH_SETTLE=300 WWHD_BENCH_FRAMES=900 WWHD_BENCH_GIVE_UP=60000 WWHD_BENCH_SHOTS=1 WWHD_BENCH_OUT="$WORK/fotos/$G" \
    WWHD_HEADSTART=0 WWHD_VK_SHADER_PACK="$WORK/pack.bin" WWHD_VK_SHADER_CACHE="$WORK/spirv" WWHD_VK_PIPELINE_CACHE_DIR="$WORK/pipe" $EXTRA \
    nice -n 15 timeout 240 "$BIN" --game "$GAME" --save "$V" --user-dir "$WORK/config" > "$WORK/logs/$G.txt" 2>&1; rc=$?
  in=no; grep -aq "the game loads StageData/${G}Map1" "$WORK/logs/$G.txt" && in=yes
  echo "$n/$# $G rc=$rc entered=$in $((SECONDS-t))s $(grep -aoE 'saved: [0-9]+ hits, [0-9]+ misses' "$WORK/logs/$G.txt" | tail -1) $(grep -aoE 'saved [0-9]+ recipes' "$WORK/logs/$G.txt" | tail -1)"
  [ $rc = 0 ] && [ $in = yes ] && touch "$WORK/feitas/$G"
done
