#!/bin/sh
# Builds the single-elf release (launcher + boot3 + injector) into build/lpz_framegen.elf.
# Needs PS5_PAYLOAD_SDK and LLVM (clang, ld.lld, llvm-objcopy, llvm-nm) on PATH.
# Extra compiler flags for all three payloads can be passed in LPZ_CFLAGS (e.g. -DLPZ_HDR_DIAG).
set -e
S="${PS5_PAYLOAD_SDK:?set PS5_PAYLOAD_SDK to your ps5-payload-sdk folder}"
ROOT="$(cd "$(dirname "$0")" && pwd)"
OUT="${LPZ_OUT:-$ROOT/build}"
mkdir -p "$OUT"
export PATH="$S/win:$PATH"
CC="clang --sysroot=$S -target x86_64-sie-ps5 -isysroot $S -isystem $S/target/include -L $S/target/lib -L $S/target/user/homebrew/lib -fno-stack-protector -fno-plt -femulated-tls -Wall -O2 $LPZ_CFLAGS"
LIBS="-lc -lkernel_web -lSceLibcInternal -lSceNet -lSceNotification"

cd "$ROOT/source/boot3"
$CC -o "$OUT/lpz_boot3.elf" main.c $LIBS

cd "$ROOT/source/mihawk"
python -I mkpipe.py
python -I -c "b=open('../menu/font.bin','rb').read();open('font_bin.h','w',newline='').write('#define FONT_LEN %d\nstatic const unsigned char FONT[%d] = {%s};\n'%(len(b),len(b),','.join(str(x) for x in b)))"
clang -target x86_64-unknown-none -ffreestanding -fno-pic -fno-pie -mno-red-zone -fno-stack-protector -fno-builtin -mgeneral-regs-only -fno-jump-tables -O2 -Wall $LPZ_CFLAGS -c blob.c -o "$OUT/blob.o"
ld.lld -T blob.ld -o "$OUT/blob.elf" "$OUT/blob.o" 2>/dev/null
llvm-objcopy -O binary "$OUT/blob.elf" blob.bin
llvm-nm "$OUT/blob.elf" | awk '$3=="mh_pad"{print "#define BLOB_PAD_OFF (0x" $1 " - 0x9369800)"}' > blob_off.h
grep -q BLOB_PAD_OFF blob_off.h
python -I -c "b=open('blob.bin','rb').read();assert len(b)<0x2800,len(b);open('blob_bin.h','w',newline='\n').write('static const unsigned char BLOB[%d] = {%s};\n'%(len(b),','.join(str(x) for x in b)))"
$CC -DMODE=2 -DAUTO -DNO_LSFG -o "$OUT/lpz_mihawk.elf" main.c weights.c $LIBS

cd "$ROOT/source/auto"
$CC -DBOOT3_ELF="$OUT/lpz_boot3.elf" -DMIHAWK_ELF="$OUT/lpz_mihawk.elf" -o "$OUT/lpz_framegen.elf" main.c $LIBS
ls -la "$OUT"/*.elf
