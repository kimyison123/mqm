#!/bin/bash
# 리눅스에서 mingw-w64로 훅 DLL, 콘솔 도구, 테스트 대상을 빌드한다 (MFC 앱은 제외).
# Visual Studio 빌드와는 별개이며, 코어와 DLL을 wine으로 확인하는 용도다.
#   tools/dev/build-mingw.sh [출력 폴더]
set -e
cd "$(dirname "$0")/../.."
OUT="${1:-build-mingw}"
mkdir -p "$OUT"
DEFS="-DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00"
WARN="-Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type"
for ARCH in x86_64 i686; do
  if [ "$ARCH" = x86_64 ]; then BITS=64; else BITS=32; fi
  CC=${ARCH}-w64-mingw32-gcc
  CXX=${ARCH}-w64-mingw32-g++
  OBJ="$OUT/obj$BITS"
  mkdir -p "$OBJ"
  for f in buffer hook trampoline hde/hde32 hde/hde64; do
    $CC -O2 -c third_party/minhook/src/$f.c -o "$OBJ/mh_$(basename $f).o"
  done
  $CXX -O2 -fno-omit-frame-pointer $DEFS $WARN -shared -static -o "$OUT/mqmhook$BITS.dll" \
      hook/mqmhook.cpp "$OBJ"/mh_*.o hook/mqmhook.def -Wl,--enable-stdcall-fixup -luser32
  $CXX -O2 $DEFS $WARN -static -o "$OUT/mqmcli$BITS.exe" tools/mqmcli/main.cpp core/*.cpp \
      -ldbghelp -lpsapi -lshell32 -ladvapi32 -luser32 -lgdi32
  $CXX -O2 $DEFS $WARN -static -mwindows -o "$OUT/testtarget$BITS.exe" tools/testtarget/main.cpp \
      -lshell32 -luser32 -lgdi32
  echo "built $BITS-bit"
done
ls -la "$OUT"/*.dll "$OUT"/*.exe
