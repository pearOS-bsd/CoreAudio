#!/bin/sh
# run-mac.sh FRAMEWORK-DIR OUT: on a Mac with an audio device (the CI installs BlackHole), run hal_diff with Apple's
# CoreAudio and with the one in FRAMEWORK-DIR, part by part, and compare.  Exits 1 on a difference.
H="$(cd "$(dirname "$0")" && pwd)"; FW="$(cd "$1" && pwd)"; O="$2"; mkdir -p "$O"
codesign -f -s - "$FW/CoreAudio.framework/Versions/A/CoreAudio" || exit 1
clang -w -o "$O/hal_diff" "$H/hal_diff.c" -framework CoreAudio -framework CoreFoundation || exit 1
# our framework must be the one loaded in the second run
if ! DYLD_FRAMEWORK_PATH="$FW" DYLD_PRINT_LIBRARIES=1 "$O/hal_diff" none 2>&1 | grep -q "$FW/CoreAudio.framework"; then
	echo "our CoreAudio was not loaded"; exit 1
fi
# the known differences (docs/CLIENT.md): the plug-in object inside Apple's own client, which makes the system object
# own one more object, and the deprecated clock source selector
known() { grep -v -e '^system ownd:' -e '^device[0-9]* csrc ' "$1"; }
compare() {
	"$O/hal_diff" $1 > "$O/$1.apple" 2> "$O/$1.apple.err"; a=$?
	DYLD_FRAMEWORK_PATH="$FW" "$O/hal_diff" $1 > "$O/$1.ours" 2> "$O/$1.ours.err"; b=$?
	known "$O/$1.apple" > "$O/$1.apple.cmp"; known "$O/$1.ours" > "$O/$1.ours.cmp"
	diff "$O/$1.apple.cmp" "$O/$1.ours.cmp" > "$O/$1.diff"
	[ $a = 0 ] && [ $b = 0 ] && [ ! -s "$O/$1.diff" ]
}
export HAL_DIFF_STEPS=1
fail=0
for part in system objects set io misc; do
	# the IO part measures time: one more try on a loaded machine
	compare $part || { [ $part = io ] && compare $part; } || fail=1
	echo "$part: exit $a $b, $(wc -l < "$O/$part.apple" | tr -d ' ') lines, $(grep -c '^<' "$O/$part.diff") differ"
	cat "$O/$part.diff"
	[ $part = io ] && head -20 "$O/$part.apple.err" "$O/$part.ours.err"
done
# every framework of the Mac that imports CoreAudio still loads, symbols bound at once
clang -w -o "$O/load" "$H/load.c" || exit 1
list=$(cat "$H/importers.txt")
"$O/load" $list > "$O/load.apple" 2>&1
DYLD_FRAMEWORK_PATH="$FW" "$O/load" $list > "$O/load.ours" 2>&1
grep -q "CoreAudio from $FW" "$O/load.ours" || { echo "load: ours was not used"; fail=1; }
grep '^FAIL' "$O/load.apple" | cut -d: -f1 | sort > "$O/load.apple.failed"
grep '^FAIL' "$O/load.ours" | cut -d: -f1 | sort > "$O/load.ours.failed"
new=$(comm -13 "$O/load.apple.failed" "$O/load.ours.failed")
tail -1 "$O/load.ours"
[ -z "$new" ] || { echo "load: only with ours: $new"; grep '^FAIL' "$O/load.ours"; fail=1; }
exit $fail
