#!/bin/sh
# Every conversation in the game asked everything: u7engine --play talking to each NPC that
# has one (numbers 1-255 with a usecode function), every answer picked once, from a stage's
# saved game (tools/play-through.sh first).
#
#   tools/play-sweep.sh <work> [slot]
#
# <work>: play-through.sh's folder; slot: the saved game to start from (4: out of Trinsic).
# Out: <work>/out/sweep.log (who was talked to, the answers picked, FAIL lines: one that does
# not end, a usecode call not done) and a count.
here=$(cd "$(dirname "$0")/.." && pwd)
work=$(cd "$1" && pwd) || exit 1
slot=${2:-4}
{
	echo "hour 12"
	n=1
	while [ $n -le 255 ]; do
		echo "say npc $n"
		echo "talk $n"
		n=$(expr $n + 1)
	done
} > "$work/sweep.play"
(cd "$work/game" && timeout -s KILL 1800 "$here/build-host/u7engine" "$work/game/" 0 0 --avatar --walk 0 0 1 \
	--load "$slot" --play "$work/sweep.play" --out "$work/out/sweep" < /dev/null 2>&1) \
	| grep -E --line-buffered '^(==|FAIL|PASS|play over|frame [0-9]+: (talk|> |\(the conv))|intrinsic 0x.. not done' \
	| head -c 50000000 > "$work/out/sweep.log"
echo "$(grep -c ': talk ' "$work/out/sweep.log") talked to, $(grep -c ': > ' "$work/out/sweep.log") answers picked, $(grep -c -E '^FAIL.*(does not end)|intrinsic 0x' "$work/out/sweep.log") failures"
grep -E '^FAIL.*does not end|intrinsic 0x' "$work/out/sweep.log" | sed 's/^/    /'
grep -q '^play over' "$work/out/sweep.log"
