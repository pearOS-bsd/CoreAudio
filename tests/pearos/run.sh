#!/bin/sh
# run.sh DIR: on the FreeBSD build VM with darwinator, a Mac cache disk (label MACCACHE, second disk) and launchd/notifyd of d
# built in /root/cur/dout: our coreaudiod serves, tests/hal_diff.c runs with the cache's CoreAudio and with ours.
# DIR holds coreaudiod, hal_diff (built on a Mac: clang hal_diff.c -framework CoreAudio -framework CoreFoundation) and
# CoreAudio.framework (build.sh).  It replaces /usr/lib/dyld with the Mac's (kept as dyld.ca-orig): use a throw-away overlay.
C="$(cd "$1" && pwd)"; R=/var/tmp/ca
kldstat -q -n darwinator.ko || kldload "${DARWINATOR_KO:-/root/darwinator/darwinator.ko}" || exit 1	# a current one: the cache's client needs io_service_add_notification
mkdir -p /cache /System/Library; mount | grep -q ' /cache ' || mount -t msdosfs -o ro,longnames /dev/msdosfs/MACCACHE /cache || exit 1
[ -e /System/Library/dyld ] || ln -s /cache/Preboot/Cryptexes/OS/System/Library/dyld /System/Library/dyld
[ -f /usr/lib/dyld.ca-orig ] || cp /usr/lib/dyld /usr/lib/dyld.ca-orig
cp /cache/dyld /usr/lib/dyld && sysctl kern.darwinator.dyld=1 || exit 1
pkill -9 -f "$R/" 2>/dev/null; sleep 0.5; rm -rf "$R"; mkdir -p $R/fw
cp "$C/coreaudiod" "$C/hal_diff" $R/; cp -R "$C/CoreAudio.framework" $R/fw/
cp /root/cur/dout/launchd/launchd $R/alaunchd; cp /root/cur/dout/notifyd/notifyd $R/notifyd; chmod 755 $R/coreaudiod $R/hal_diff $R/alaunchd $R/notifyd
cat > $R/client.sh <<'X'
R=/var/tmp/ca
sleep 1
for part in system objects set io misc; do
	$R/hal_diff $part > $R/$part.apple 2> $R/$part.apple.err; echo "apple $part $?"
	DYLD_FRAMEWORK_PATH=$R/fw $R/hal_diff $part > $R/$part.ours 2> $R/$part.ours.err; echo "ours $part $?"
done
touch $R/done
X
cat > $R/coreaudiod.plist <<X
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict><key>Label</key><string>com.apple.audio.coreaudiod</string>
<key>ProgramArguments</key><array><string>$R/coreaudiod</string></array><key>RunAtLoad</key><true/>
<key>EnvironmentVariables</key><dict><key>COREAUDIOD_DSP</key><string>$R/out.pcm</string></dict>
<key>MachServices</key><dict><key>com.apple.audio.audiohald</key><true/><key>com.apple.audio.coreaudiod</key><true/></dict></dict></plist>
X
chmod 644 $R/coreaudiod.plist
cd $R && env HOME=$R nohup $R/alaunchd $R/notifyd $R/coreaudiod.plist "/bin/sh $R/client.sh" >$R/run.log 2>&1 &
i=0; while [ ! -f $R/done ] && [ $i -lt 90 ]; do sleep 2; i=$((i+1)); done
pkill -9 -f "$R/" 2>/dev/null
grep -E '^(apple|ours) ' $R/run.log
for part in system objects set io misc; do echo "== $part"; diff $R/$part.apple $R/$part.ours | head -20; done
# ours must run every part on our daemon
! grep -E '^ours [a-z]+ [1-9]' $R/run.log && grep -q '^ours misc 0' $R/run.log
