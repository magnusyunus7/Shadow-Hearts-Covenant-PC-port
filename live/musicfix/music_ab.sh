#!/bin/sh
# music_ab.sh <label> <exe> <launcher.cmd> ["K=V;..."] : bench save, walk until a random battle, then 60 s
# idle at the command menu; keeps bench\<label>.run.log (music key-ons in the [spu2] lines).
W="$(cd "$(dirname "$0")/.." && pwd)"; G="$W/vulkan-prototype/game"
B="$G/bench"; P="$W/claude-padscript"
label=$1; exe=$2; launcher=$3; extra=$4
cp "$B/battle-pad.txt" "$B/pad.txt"; : > "$B/probe.txt"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$P/bench.ps1" -exe "$exe" -extra "$extra" -launcher "$launcher" > "$B/$label.launch" 2>&1
pid=$(grep -o "started pid [0-9]*" "$B/$label.launch" | awk '{print $3}')
[ -z "$pid" ] && { echo "$label: did not start"; cat "$B/$label.launch"; exit 1; }
t=0
until grep -aq 'shatter:signal\] battle-ready signal held' "$B/run.log" 2>/dev/null; do
  sleep 5; t=$((t+5))
  if [ $t -ge 300 ]; then echo "$label: no battle after 300 s"; powershell.exe -NoProfile -Command "Stop-Process -Id $pid -Force"; cp "$B/run.log" "$B/$label.run.log"; exit 1; fi
done
echo "$label: battle after ${t}s"
sleep 60
powershell.exe -NoProfile -Command "Stop-Process -Id $pid -Force; Wait-Process -Id $pid -Timeout 30 -ErrorAction SilentlyContinue" >/dev/null 2>&1
cp "$B/run.log" "$B/$label.run.log"
n=$(grep -an 'battle-ready signal held' "$B/$label.run.log" | head -1 | cut -d: -f1)
tail -n +$n "$B/$label.run.log" | grep -a '^\[spu2\] kon' | awk '{split($3,a,"/"); s+=a[1]; c++} END {printf "'$label': %d spu2 lines after battle start, key-ons %d, per line %.1f\n", c, s, s/c}'
tail -n +$n "$B/$label.run.log" | grep -a 'iop-timer\] 10s' | awk '{split($4,a,"/"); printf "timer fires per 10 s: %s\n", a[3]}' | head -6
