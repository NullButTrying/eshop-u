#!/usr/bin/env bash
# Inside the devkitPro container, after the NUSspli adaptations are applied.
# Compiles the candidate engine source set object-by-object (never stopping at
# the first error), then lists every symbol the set needs but does not define.
# That list is the exact bill of materials for host shims / extra sources.
set -u
cd /project
CC="$(find "$DEVKITPRO" -path '*/bin/powerpc-eabi-gcc' -print -quit)"
NM="$(find "$DEVKITPRO" -path '*/bin/powerpc-eabi-nm' -print -quit)"
OUT=/project/build-logs; OBJ=/tmp/engine-objs; mkdir -p "$OUT" "$OBJ"
MOCHA_H="$(find "$DEVKITPRO" -path '*mocha/mocha.h' -print -quit 2>/dev/null)"
MOCHA_INC=""; [ -n "$MOCHA_H" ] && MOCHA_INC="-I$(dirname "$(dirname "$MOCHA_H")")"
echo "mocha.h: ${MOCHA_H:-NOT FOUND}" > "$OUT/toolchain-notes.txt"
find "$DEVKITPRO" -name 'rpxloader.h' -print -quit 2>/dev/null | sed 's/^/rpxloader.h: /' >> "$OUT/toolchain-notes.txt"
FLAGS="$MOCHA_INC -I$DEVKITPRO/wut/usr/include -std=gnu11 -O1 -ffunction-sections -D__WIIU__ -D__WUT__ -DIOAPI_NO_64 -D__unix__ -w
  -I$DEVKITPRO/wut/include -I$DEVKITPRO/wums/include -I$DEVKITPRO/portlibs/ppc/include
  -I$DEVKITPRO/portlibs/wiiu/include -I$DEVKITPRO/portlibs/ppc/include/SDL2
  -Ithird_party/NUSspli/include -Ithird_party/NUSspli -Isrc"
SRCS="queue downloader installer ioQueue crypto ticket file filesystem utils titles thread config keygen no-intro deinstaller host_enqueue ac_wrapper otp"
: > "$OUT/compile-status.txt"
for s in $SRCS; do
  f=third_party/NUSspli/src/$s.c; [ -f "$f" ] || f=third_party/NUSspli/src/$s.cpp
  [ -f "$f" ] || { echo "MISSING $s" >> "$OUT/compile-status.txt"; continue; }
  if "$CC" $FLAGS -c "$f" -o "$OBJ/$s.o" 2> "$OUT/cc-$s.log"; then echo "OK   $s" >> "$OUT/compile-status.txt"
  else echo "FAIL $s ($(grep -c 'error' "$OUT/cc-$s.log") errors)" >> "$OUT/compile-status.txt"; fi
done
if "$CC" $FLAGS -c engine/host_shims.c -o "$OBJ/host_shims.o" 2> "$OUT/cc-shims.log"
then echo "OK   shims" >> "$OUT/compile-status.txt"; else echo "FAIL shims" >> "$OUT/compile-status.txt"; fi
if "$CC" $FLAGS -DESHOP_NUS_SOCKETS_COORDINATED -c engine/eshop_nus_engine.c -o "$OBJ/eshop_nus_engine.o" 2> "$OUT/cc-engine.log"
then echo "OK   engine" >> "$OUT/compile-status.txt"; else echo "FAIL engine" >> "$OUT/compile-status.txt"; fi
ls "$OBJ"/*.o >/dev/null 2>&1 || exit 0
"$NM" -g --defined-only "$OBJ"/*.o 2>/dev/null | awk 'NF==3{print $3}' | sort -u > "$OUT/defined.txt"
"$NM" -u "$OBJ"/*.o 2>/dev/null | awk 'NF==2{print $2}' | sort -u > "$OUT/undefined-all.txt"
comm -23 "$OUT/undefined-all.txt" "$OUT/defined.txt" > "$OUT/undefined-unresolved.txt"
# Symbols that the toolchain/libc/portlibs provide at link time are not our problem;
# what remains is NUSspli-internal or host-side and needs a source or a shim.
grep -Ev '^(FSA|MCP_|OS|MEM|mbedtls_|json_|UC|IOS_|nn|__|GetCloseStatus|ACI|AC[A-Z]|SYS|VPAD|WPAD|KPAD|WHB|Mocha_|memcpy|memset|memmove|snprintf|sprintf|strcat|strchr|strcmp|strcpy|strlen|strncmp|strncpy|strnlen|strstr|strtol|malloc|free|calloc|realloc|curl_|netconf_|socket|connect|recv|send|setsockopt|select|ProcUI|proc_ui)' \
  "$OUT/undefined-unresolved.txt" > "$OUT/undefined-internal.txt" || true
echo "objects: $(ls $OBJ/*.o | wc -l)  unresolved: $(wc -l < $OUT/undefined-unresolved.txt)  internal-unresolved: $(wc -l < $OUT/undefined-internal.txt)" >> "$OUT/compile-status.txt"
exit 0
