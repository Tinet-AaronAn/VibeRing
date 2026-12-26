# Run from firmware/ after PlatformIO has resolved the board libraries.
GFX = .pio/libdeps/m5stack-stopwatch/M5GFX/src
VPATH = $(GFX)/lgfx/v1:$(GFX)/lgfx/utility:$(GFX)/lgfx/Fonts/efont:$(GFX)/lgfx/Fonts/IPA
CPPFLAGS = -Iinclude -I$(GFX) -DLGFX_SDL $(shell pkg-config --cflags sdl2)
CXXFLAGS = -std=c++17 -O1 -Wno-vla-cxx-extension
OBJECTS = $(addprefix .build/,LGFXBase.o lgfx_fonts.o lgfx_v1.o lgfx_v1_panel.o lgfx_v1_touch.o lgfx_v1_platforms.o lgfx_efont_cn.o lgfx_efont_ja.o lgfx_efont_kr.o lgfx_efont_tw.o lgfx_font_japan.o lgfx_miniz.o lgfx_pngle.o lgfx_qoi.o lgfx_qrcode.o lgfx_tjpgd.o)

.PHONY: preview connection activity daily questions swim
preview connection activity daily questions: .build/face
	.build/face $@
	uv run --no-project --with pillow python -c 'from PIL import Image; from pathlib import Path; [Image.frombytes("RGB",(466,466),p.read_bytes()).save(p.with_suffix(".png")) for p in Path(".build").glob("$(if $(filter preview,$@),vibering,$@)-*.rgb")]'

swim: .build/face
	.build/face swim | uv run --no-project --with pillow python -c 'from PIL import Image; import sys; frames = [Image.frombytes("RGB", (466,466), sys.stdin.buffer.read(466*466*3)).quantize(256, dither=0) for _ in range(180)]; frames[0].save(".build/track-swim.gif", save_all=True, append_images=frames[1:], duration=40, loop=0, optimize=False)'

.build/face: $(OBJECTS) tests/face.cpp src/dial.cpp src/question_page.cpp include/dial.h include/approval.h include/questions.h include/ui_layout.h include/motion.h include/connection.h include/settings.h include/daily.h include/photo_render.h include/task_reader.h
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(filter %.cpp %.o,$^) $(shell pkg-config --libs sdl2) -o $@

.PHONY: wifi-panel
wifi-panel: .build/wifi-panel .build/face
	.build/wifi-panel
	.build/face test

.build/wifi-panel: $(OBJECTS) tests/wifi_panel.cpp src/wifi_panel.cpp src/dial.cpp include/wifi_panel.h include/transport.h include/dial.h include/ui_layout.h include/settings.h include/daily.h include/task_reader.h
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(filter %.cpp %.o,$^) $(shell pkg-config --libs sdl2) -o $@

.PHONY: ws-touch
ws-touch: $(OBJECTS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -DVIBERING_WS175C tests/ws175c/wifi.cpp src/wifi_panel.cpp src/dial.cpp $(OBJECTS) $(shell pkg-config --libs sdl2) -o .build/ws-wifi
	.build/ws-wifi
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -DVIBERING_WS175C tests/face.cpp src/dial.cpp src/question_page.cpp $(OBJECTS) $(shell pkg-config --libs sdl2) -o .build/ws-face
	.build/ws-face test

.build/%.o: %.cpp | .build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
.build/%.o: %.c | .build
	$(CC) $(CPPFLAGS) -c $< -o $@
.build:
	mkdir -p $@
