#!/bin/sh
# The Black Gate played through by the engine's PC build (u7engine --play), a stage at a time.
#
#   tools/play-through.sh <engine-data> <work> [first [last]]
#
# <engine-data>: the engine's folder (STATIC, GAMEDAT, ENGINE), only read. <work>: where the
# game is played (links to the data, the stages' saved games, logs and pictures). The stages
# are engine/play/NN-*.play: stage 1 starts a new game, stage n the game stage n-1 saved (slot
# n-1), and saves slot n. With first (and last), only those stages (their saves there already).
# Out: <work>/out/NN.log (all that was said and done), NN.<name>.ppm (the "shot" steps), and
# the PASS and FAIL lines of each, counted.
here=$(cd "$(dirname "$0")/.." && pwd)
data=$(cd "$1" && pwd) || exit 1
work=$2
first=${3:-1}
last=${4:-99}
mkdir -p "$work/game/ENGINE" "$work/out" || exit 1
work=$(cd "$work" && pwd)
ln -sfn "$data/STATIC" "$work/game/STATIC"
ln -sfn "$data/GAMEDAT" "$work/game/GAMEDAT"
for f in "$data"/ENGINE/*; do
	case $(basename "$f") in
	SAVE*|LAST.DAT) ;;
	*) ln -sfn "$f" "$work/game/ENGINE/$(basename "$f")" ;;
	esac
done
failed=0
for stage in "$here"/engine/play/[0-9][0-9]-*.play; do
	n=$(basename "$stage" | cut -c1-2)
	k=$(expr "$n" + 0)
	[ "$k" -lt "$first" ] || [ "$k" -gt "$last" ] && continue
	if [ "$k" -eq 1 ]; then from=--opening; else from="--load $(expr "$k" - 1)"; fi
	(cd "$work/game" && timeout -s KILL 1800 "$here/build-host/u7engine" "$work/game/" 0 0 --avatar \
		--walk 0 0 1 $from --play "$stage" --out "$work/out/$n" < /dev/null > "$work/out/$n.log" 2>&1)
	echo "$(basename "$stage" .play): $(grep -c '^PASS' "$work/out/$n.log") passed, $(grep -c '^FAIL' "$work/out/$n.log") failed$(grep -q '^play over' "$work/out/$n.log" || echo ' (did not finish)')"
	grep -E '^FAIL|intrinsic 0x.. not done' "$work/out/$n.log" | sed 's/^/    /'
	grep -q '^FAIL' "$work/out/$n.log" && failed=1
	grep -q '^play over' "$work/out/$n.log" || failed=1
done
# the extras (engine/play/x-*.play; each "# from N": the stage whose saved game it starts from):
# what the stages go round, tried on its own. Run when no stages are picked, or with first 0.
if [ "$first" -le 1 ] && [ "$last" -ge 99 ] || [ "$first" -eq 0 ]; then
	for extra in "$here"/engine/play/x-*.play; do
		[ -f "$extra" ] || continue
		n=$(basename "$extra" .play)
		from=$(sed -n 's/^# from \([0-9]*\).*/\1/p' "$extra" | head -1)
		(cd "$work/game" && timeout -s KILL 1800 "$here/build-host/u7engine" "$work/game/" 0 0 --avatar \
			--walk 0 0 1 --load "${from:-4}" --play "$extra" --out "$work/out/$n" < /dev/null > "$work/out/$n.log" 2>&1)
		echo "$n: $(grep -c '^PASS' "$work/out/$n.log") passed, $(grep -c '^FAIL' "$work/out/$n.log") failed$(grep -q '^play over' "$work/out/$n.log" || echo ' (did not finish)')"
		grep -E '^FAIL|intrinsic 0x.. not done' "$work/out/$n.log" | sed 's/^/    /'
		grep -q '^FAIL' "$work/out/$n.log" && failed=1
		grep -q '^play over' "$work/out/$n.log" || failed=1
	done
fi
exit $failed
