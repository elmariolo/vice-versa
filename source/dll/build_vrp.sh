#!/bin/bash
# Cross-build of Vice-Versa.dll and Vice-Versa-watch.exe on Linux with zig, into build/ (as build.cmd does).
# Needs zig in the PATH, or `pip install ziglang`. ZIG="..." picks another one.
set -e
cd "$(dirname "$(readlink -f "$0")")"
if [ -z "$ZIG" ]; then
  if command -v zig >/dev/null; then ZIG=zig; else ZIG="python3 -m ziglang"; fi
fi
O=build/zig
mkdir -p $O
T="-target x86_64-windows-gnu"
MHFL="$T -O2 -DNDEBUG -Ithird_party/minhook/include"
FL="$T -std=c++17 -O2 -fms-extensions -DUNICODE -D_UNICODE -DNOMINMAX -DWIDL_EXPLICIT_AGGREGATE_RETURNS -Ithird_party/minhook/include -Ithird_party/imgui -Ithird_party/qrcodegen"
objs=""
for f in buffer hook trampoline hde/hde64; do
  o=$O/mh_$(basename $f).o
  $ZIG cc $MHFL -c third_party/minhook/src/$f.c -o $o &
  objs="$objs $o"
done
for f in third_party/imgui/{imgui,imgui_draw,imgui_tables,imgui_widgets} third_party/imgui/backends/imgui_impl_dx12 \
    third_party/qrcodegen/qrcodegen \
    src/{dllmain,log,safe_mem,game_image,phone_state,text_labels,d3d12_hooks,app_buttons,real_phone_control,overlay,link_service,link_menu,input_block,ringtone_sound,game_icons}; do
  o=$O/$(basename $f).o
  $ZIG c++ $FL -c $f.cpp -o $o &
  objs="$objs $o"
done
for job in $(jobs -p); do wait $job || { echo "compile failed"; exit 1; }; done
# font.rc has a Windows path relative to src
sed 's#"\.\.\\\\#"#; s#\\\\#/#g' src/font.rc > $O/font.rc
$ZIG rc /:auto-includes gnu /fo $O/font.res $O/font.rc
$ZIG c++ $T -shared -o build/Vice-Versa.dll $objs $O/font.res \
  -lkernel32 -luser32 -lgdi32 -luuid -ld3d12 -ld3dcompiler_47 -lwinmm \
  -lws2_32 -lole32 -loleaut32 -lmfplat -lmfuuid -lwmcodecdspuuid -lwindowscodecs -lurlmon -lstrmiids -liphlpapi
$ZIG c++ $T -std=c++17 -O2 -DUNICODE -D_UNICODE -municode -Wl,--subsystem,windows \
  -o build/Vice-Versa-watch.exe src/watch/vv_watch.cpp -lkernel32 -lshell32
[ -f build/Vice-Versa.ini ] || cp Vice-Versa.ini build/
echo "built build/Vice-Versa.dll and build/Vice-Versa-watch.exe"
