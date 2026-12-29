#!/bin/sh
# sh build.sh OUTDIR  ->  OUTDIR/CoreAudio.framework (x86_64), with clang and ld64.lld, on FreeBSD, Linux or a Mac, with no
# header or library of Apple's (the .tbd stubs made here name what is imported).
#   CC (default clang), LD (default ld64.lld), NM (default llvm-nm)
set -e
H="$(cd "$(dirname "$0")" && pwd)"; mkdir -p "${1:-$H/out}"; O="$(cd "${1:-$H/out}" && pwd)"
CC="${CC:-clang}"; LD="${LD:-ld64.lld}"; NM="${NM:-llvm-nm}"
mkdir -p "$O/o" "$O/fw"
CF="--target=x86_64-apple-macosx14.0 -ffreestanding -fno-builtin -fblocks -fvisibility=hidden -fno-stack-protector -O2 -Wall -Werror -Wno-unused-parameter -I$H/src"
for f in wire object listen io legacy; do "$CC" $CF -c "$H/src/$f.c" -o "$O/o/$f.o"; done
"$CC" $CF -fobjc-runtime=macosx-14.0 -fno-objc-arc -Wno-objc-property-implementation -c "$H/src/tap.m" -o "$O/o/tap.o"

$NM --undefined-only --format=just-symbols "$O"/o/*.o | grep '^_' | LC_ALL=C sort -u > "$O/undefined.txt"
$NM --defined-only --extern-only --format=just-symbols "$O"/o/*.o | grep '^_' | LC_ALL=C sort -u > "$O/defined.txt"
LC_ALL=C comm -23 "$O/undefined.txt" "$O/defined.txt" > "$O/imports.txt"
# stub NAME INSTALL-NAME SYMBOL-REGEX: a .tbd with the imported symbols that match
stub() {
	list=$(grep -E "$3" "$O/imports.txt" | sed "s/.*/'&'/" | tr '\n' ',' | sed 's/,$//')
	printf -- "--- !tapi-tbd\ntbd-version: 4\ntargets: [ x86_64-macos ]\ninstall-name: '%s'\nexports:\n  - targets: [ x86_64-macos ]\n    symbols: [ %s ]\n...\n" "$2" "$list" > "$O/fw/$1.tbd"
}
CFRE='^(_CF|___CF|_kCF)'
OBJC='^(_objc_|__objc_|_OBJC_(CLASS|METACLASS)_\$_NSObject$)'
NSF='^_OBJC_(CLASS|METACLASS)_\$_NSUUID$'
stub CoreFoundation /System/Library/Frameworks/CoreFoundation.framework/Versions/A/CoreFoundation "$CFRE"
stub libobjc /usr/lib/libobjc.A.dylib "$OBJC"
grep -vE "$CFRE|$OBJC|$NSF|^dyld_stub_binder$" "$O/imports.txt" > "$O/libsystem.txt" || true
cp "$O/imports.txt" "$O/imports.all"; cp "$O/libsystem.txt" "$O/imports.txt"; echo dyld_stub_binder >> "$O/imports.txt"
stub libSystem /usr/lib/libSystem.B.dylib '.'
cp "$O/imports.all" "$O/imports.txt"

V="$O/CoreAudio.framework/Versions/A"; rm -rf "$O/CoreAudio.framework"; mkdir -p "$V/Resources"
# -undefined dynamic_lookup: NSUUID is reached through the Foundation that the program has loaded
"$LD" -arch x86_64 -platform_version macos 14.0 26.0 -dylib -install_name /System/Library/Frameworks/CoreAudio.framework/Versions/A/CoreAudio \
	-compatibility_version 1 -current_version 1 -undefined dynamic_lookup -o "$V/CoreAudio" "$O"/o/*.o "$O/fw/CoreFoundation.tbd" "$O/fw/libobjc.tbd" "$O/fw/libSystem.tbd"
cp "$H/Info.plist" "$V/Resources/Info.plist"
ln -s A "$O/CoreAudio.framework/Versions/Current"
ln -s Versions/Current/CoreAudio "$O/CoreAudio.framework/CoreAudio"
ln -s Versions/Current/Resources "$O/CoreAudio.framework/Resources"
echo "built $O/CoreAudio.framework"
