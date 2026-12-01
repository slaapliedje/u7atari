#!/bin/sh
# The engine's music (ENGINE/MUSIC.FLX): the original's AdLib songs played by its own song player
# and music driver (u7musdro), their register writes recorded at the 60 Hz tick and packed; the
# intro's and main menu's songs (INTROADM.DAT) with them as songs 64 on. With adlconvert and a
# second output, also the intro's sounds (ENGINE/INTRO.FLX): its eight synth effects rendered,
# and the Guardian's speech; and the ending's songs (ENDSCORE.XMI's AdLib ones, 3 and 4, as the
# 1991 AIL Ad Lib driver ENDGAME.EXE ships plays them with XMIDI.AD, its TVFX timbres too: an
# adlconvert with them) as songs 70 and 71, and the ending's speech
# (ENDGAME.DAT's, as ENGINE/ENDING.FLX beside INTRO.FLX, with the main menu's thunder).
#
#   mkmusic.sh <u7musdro> <STATIC dir> <out MUSIC.FLX> [<adlconvert> <out INTRO.FLX>]
#
# u7musdro is a target of the PC build (cmake --build build-host --target u7musdro).
set -e
[ $# -eq 3 ] || [ $# -eq 5 ] || {
	echo "usage: mkmusic.sh <u7musdro> <STATIC dir> <out MUSIC.FLX> [<adlconvert> <out INTRO.FLX>]" >&2
	exit 2
}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"$1" "$2" "$work" > /dev/null
extra=""
if [ $# -eq 5 ] && [ -f "$2/ENDSCORE.XMI" ] && [ -f "$2/XMIDI.AD" ]; then
	"$4" dump "$2/ENDSCORE.XMI" --bank "$2/XMIDI.AD" --song 3 --ail-build 1991 > "$work/end70.txt"
	"$4" dump "$2/ENDSCORE.XMI" --bank "$2/XMIDI.AD" --song 4 --ail-build 1991 > "$work/end71.txt"
	extra="70=$work/end70.txt 71=$work/end71.txt"
fi
python3 "$(dirname "$0")/muspack.py" "$work/index.txt" "$work" "$3" $extra
if [ $# -eq 5 ]; then
	for f in "$work"/isfx*.dro; do
		"$4" render "$f" -o "${f%.dro}.wav" --rate 15980 --tail 200 > /dev/null
	done
	python3 "$(dirname "$0")/intropack.py" "$work/isfx.txt" "$work" "$2" "$5"
	# the ending's speech beside it (ENGINE/ENDING.FLX)
	if [ -f "$2/ENDGAME.DAT" ]; then
		python3 "$(dirname "$0")/endpack.py" "$2" "$(dirname "$5")/ENDING.FLX" "$work/isfx9.wav"
	fi
fi
