#!/bin/sh
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: CC0-1.0
#
# Runs each game with each build (see Makefile) and compares the frame
# hashes with those of the upstream build. Upstream runs twice, to show that
# a run gives the same hashes every time. Games are given by path, and only
# the ones given are run:
#
#   KEEN4=.../KEEN4E.EXE      Commander Keen 4 shareware (real mode, EGA)
#   WOLF3D=.../WOLF3D.EXE     Wolfenstein 3D shareware 1.4 (real mode, VGA)
#   DOOM=.../DOOM.EXE         Doom shareware 1.9 (DOS/4GW, protected mode)
#   QUAKE=.../QUAKE.EXE       Quake shareware 1.06 (CWSDPMI: protected mode
#                             with paging on)
#
# OUT is the Makefile's output folder. Results go to $OUT/runs/<game>/<build>/
# (hashes.txt, log.txt, screenshots). Exit status 0 only if every compared
# run matches.

set -u
OUT=${OUT:-${TMPDIR:-/tmp}/dbp-hosttest}
BUILDS="upstream upstream2 tlb65536 tlb256 tlb64 raw8"

# name|path|frames|harness options (keys, screenshots, core options)
GAMES="
keen4|${KEEN4:-}|5000|-k 150:enter -s 3500 -s 4999
wolf3d|${WOLF3D:-}|5000|-k 300:enter -s 1200 -s 4000 -s 4999
doom|${DOOM:-}|3000|-s 600 -s 2999
quake|${QUAKE:-}|3000|-k 150:enter -O dosbox_pure_cycles=80000 -O dosbox_pure_memory_size=16 -s 800 -s 2999
"

status=0
mkdir -p "$OUT/runs" "$OUT/tmp"

run_game() {
    name=$1 path=$2 frames=$3 opts=$4
    for b in $BUILDS; do
        exe=$OUT/${b%2}/harness
        dir=$OUT/runs/$name/$b
        rm -rf "$dir"
        mkdir -p "$dir"
        # shellcheck disable=SC2086 # opts is a list of options
        "$exe" -n "$frames" -t "$OUT/tmp" -o "$dir" $opts "$path" >"$dir/log.txt" 2>&1 &
    done
    wait
}

echo "$GAMES" | while IFS='|' read -r name path frames opts; do
    [ -n "$name" ] || continue
    if [ -z "$path" ]; then
        echo "$name: skipped (no path given)"
        continue
    fi
    run_game "$name" "$path" "$frames" "$opts"
done

printf '%-7s %-9s %-7s %-9s %-8s %-10s %-22s %s\n' game build frames emu-ms/f paging distinct tlb result
for g in keen4 wolf3d doom quake; do
    [ -d "$OUT/runs/$g/upstream" ] || continue
    ref=$OUT/runs/$g/upstream/hashes.txt
    for b in $BUILDS; do
        dir=$OUT/runs/$g/$b
        log=$dir/log.txt
        n=$(grep -c '^[0-9]' "$dir/hashes.txt" 2>/dev/null || echo 0)
        ms=$(sed -n 's/^emulation thread: .* (\([0-9.]*\) ms\/frame)/\1/p' "$log")
        pg=$(sed -n 's/paging on in \([0-9]*\) of.*/\1/p' "$log")
        distinct=$(awk '/^[0-9]/ {print $3}' "$dir/hashes.txt" 2>/dev/null | sort -u | wc -l)
        tlb=$(sed -n 's/tlb: \([0-9]*\) claims, \([0-9]*\) evictions/\1c\/\2e/p' "$log")
        if [ "$b" = upstream ]; then
            res=reference
        elif cmp -s "$ref" "$dir/hashes.txt"; then
            res=SAME
        else
            res="DIFFERENT from frame $(diff "$ref" "$dir/hashes.txt" | sed -n '2s/^< \([0-9a-z]*\).*/\1/p')"
            status=1
        fi
        printf '%-7s %-9s %-7s %-9s %-8s %-10s %-22s %s\n' "$g" "$b" "$n" "${ms:-?}" "${pg:-?}" "$distinct" "${tlb:--}" "$res"
    done
done
exit $status
