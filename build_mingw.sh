#!/usr/bin/env bash
# Builds CDVR (dxgi.dll) on Linux with clang targeting mingw-w64 (SEH __try supported by clang).
#   apt install clang lld g++-mingw-w64-x86-64
set -euo pipefail
cd "$(dirname "$0")"
OUT=${OUT:-build}
mkdir -p "$OUT/obj" "$OUT/minhook" "$OUT/imgui"
SYS=/usr/x86_64-w64-mingw32
GCCLIB=$(ls -d /usr/lib/gcc/x86_64-w64-mingw32/*-posix | head -1)
CXX="clang++ --target=x86_64-w64-mingw32 --sysroot=$SYS"
CC="clang --target=x86_64-w64-mingw32 --sysroot=$SYS"
DEFS="-DNOMINMAX -DWIN32_LEAN_AND_MEAN -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DVRKIT_IAT_HOOKS"
INC="-Ithird_party/directx-headers/directx -Ithird_party/directx-headers -Ithird_party/openxr/include -Ithird_party/minhook/include -Ivrkit -Ivrkit/third_party/imgui"
CXXFLAGS="-isystem $GCCLIB/include/c++ -isystem $GCCLIB/include/c++/x86_64-w64-mingw32 -isystem $GCCLIB/include/c++/backward -std=c++20 -O2 -femulated-tls -fms-extensions -Wno-everything $DEFS $INC"
JOBS=${JOBS:-$(nproc)}
compile() { # src obj kind
  local s=$1 o=$2
  if [ ! -f "$o" ] || [ "$s" -nt "$o" ] || [ "${FORCE:-0}" = 1 ]; then
    case "$s" in *.c) $CC -O2 -w $DEFS $INC -c "$s" -o "$o";; *) $CXX $CXXFLAGS -c "$s" -o "$o";; esac
  fi
}
export -f compile; export CC CXX CXXFLAGS DEFS INC FORCE
OBJS=()
LIST=()
for s in src/*.cpp vrkit/*.cpp; do o="$OUT/obj/$(basename "${s%.cpp}").o"; LIST+=("$s $o"); OBJS+=("$o"); done
for s in third_party/minhook/src/buffer.c third_party/minhook/src/hook.c third_party/minhook/src/trampoline.c third_party/minhook/src/hde/hde64.c; do
  o="$OUT/minhook/$(basename "${s%.c}").o"; LIST+=("$s $o"); OBJS+=("$o"); done
for s in vrkit/third_party/imgui/imgui*.cpp; do o="$OUT/imgui/$(basename "${s%.cpp}").o"; LIST+=("$s $o"); OBJS+=("$o"); done
printf '%s\n' "${LIST[@]}" | xargs -P "$JOBS" -L1 bash -c 'compile $0 $1'
$CXX -shared -fuse-ld=lld -static -static-libgcc -Wl,-Bstatic -static-libstdc++ -L$GCCLIB -o "$OUT/dxgi.dll" src/exports.def "${OBJS[@]}" \
  -lkernel32 -luser32 -ld3d12 -ld3dcompiler_47 -ldxgi -ldxguid -lpthread -lole32 -luuid -lshell32 -ladvapi32 -lgdi32 -lwindowscodecs -lshlwapi -lversion -lpsapi -ldbghelp -lwinmm
cp third_party/openxr/bin/openxr_loader.dll "$OUT/"
echo "Built $OUT/dxgi.dll"
