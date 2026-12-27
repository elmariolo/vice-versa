#!/bin/bash
# Cross-build of Vice-Versa.dll with zig. Objects of third_party come from /tmp/chk.
set -e
cd /home/claude/Vice-Versa
O=/tmp/chk
FL="-target x86_64-windows-gnu -std=c++17 -O2 -fms-extensions -DUNICODE -D_UNICODE -DNOMINMAX -DWIDL_EXPLICIT_AGGREGATE_RETURNS -Ithird_party/minhook/include -Ithird_party/imgui -Ithird_party/qrcodegen"
objs=""
for f in dllmain log safe_mem game_image phone_state text_labels d3d12_hooks app_buttons real_phone_control overlay link_service link_menu input_block ringtone_sound game_icons; do
  python3 -m ziglang c++ $FL -c src/$f.cpp -o $O/$f.o &
  objs="$objs $O/$f.o"
done
python3 -m ziglang c++ $FL -c third_party/qrcodegen/qrcodegen.cpp -o $O/qrcodegen.o &
objs="$objs $O/qrcodegen.o"
for job in $(jobs -p); do wait $job || { echo "compile failed"; exit 1; }; done
python3 -m ziglang c++ -target x86_64-windows-gnu -shared -o $O/Vice-Versa.dll $objs \
  $O/buffer.o $O/hook.o $O/tramp.o $O/hde64.o $O/im_imgui.o $O/im_imgui_draw.o $O/im_imgui_tables.o $O/im_imgui_widgets.o $O/im_dx12.o $O/font.res \
  -lkernel32 -luser32 -lgdi32 -luuid -ld3d12 -ld3dcompiler_47 -lwinmm \
  -lws2_32 -lole32 -loleaut32 -lmfplat -lmfuuid -lwmcodecdspuuid -lwindowscodecs -lurlmon -lstrmiids -liphlpapi
python3 -m ziglang c++ -target x86_64-windows-gnu -std=c++17 -O2 -DUNICODE -D_UNICODE -municode -Wl,--subsystem,windows \
  -o $O/Vice-Versa-watch.exe src/watch/vv_watch.cpp -lkernel32 -lshell32
echo built
