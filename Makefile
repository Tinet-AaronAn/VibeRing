PORT ?= /dev/cu.usbmodem1101
PIO := uvx --from platformio==6.2.0 pio
USB := uv run --locked python -m bridge
JSON := firmware/.pio/libdeps/m5stack-stopwatch/ArduinoJson/src
CRYPTO_CASES := firmware/tests/zenava_storage.cpp firmware/tests/cache_record.cpp
HOST_CASES := $(filter-out firmware/tests/face.cpp firmware/tests/wifi_panel.cpp $(CRYPTO_CASES),$(wildcard firmware/tests/*.cpp))

.PHONY: test firmware pair status diagnostics unpair wifi-gui wifi-list wifi-prefer wifi-remove photo-info photo-set photo-clear
test:
	uv run --locked python -m unittest discover -s tests -v
	@test -f $(JSON)/ArduinoJson.h || { echo "请先用 make firmware 安装固件依赖"; exit 1; }
	@mkdir -p firmware/.build
	@set -e; for src in $(HOST_CASES); do \
		bin=firmware/.build/$$(basename "$$src" .cpp)-test; \
		echo "Test $$src"; \
		$(CXX) -std=c++11 -Wall -Wextra -Ifirmware/include -I$(JSON) "$$src" -o "$$bin"; \
		"$$bin"; \
	done
	@set -e; if pkg-config --exists mbedcrypto; then \
		for src in $(CRYPTO_CASES); do \
			bin=firmware/.build/$$(basename "$$src" .cpp)-test; \
			echo "Test $$src"; \
			$(CXX) -std=c++11 -Wall -Wextra -Ifirmware/include "$$src" \
				$$(pkg-config --cflags --libs mbedcrypto) -o "$$bin"; \
			"$$bin"; \
		done; \
	else echo "Skip encrypted storage tests: host mbedcrypto unavailable"; fi
	@if test -d firmware/.pio/libdeps/m5stack-stopwatch/M5GFX && pkg-config --exists sdl2; then \
		$(MAKE) -C firmware -f tests/face.mk wifi-panel ws-touch; \
	fi

firmware:
	$(PIO) run -d firmware -e m5stack-stopwatch -e waveshare-175c

.PHONY: sound-preview
sound-preview:
	@mkdir -p firmware/.build
	$(CXX) -std=c++11 -Wall -Wextra -Ifirmware/include firmware/tools/sound_preview.cpp -o firmware/.build/sound-preview
	@set -e; for name in sounds boot shutdown; do \
		uv run --no-project python -c 'import subprocess,sys,wave; name=sys.argv[1]; pcm=subprocess.check_output(["firmware/.build/sound-preview"] + ([] if name=="sounds" else [name])); f=wave.open("firmware/.build/vibering-"+name+".wav","wb"); f.setparams((1,2,16000,0,"NONE","")); f.writeframes(pcm); f.close()' $$name; \
	done

.PHONY: flash-diagnostics
pair status diagnostics flash-diagnostics unpair:
	$(USB) $@ "$(PORT)"

wifi-gui:
	$(USB) wifi-gui

wifi-list:
	$(USB) wifi "$(PORT)" list

wifi-prefer wifi-remove:
	$(USB) wifi "$(PORT)" $(@:wifi-%=%) "$(INDEX)"

photo-info photo-clear:
	$(USB) photo "$(PORT)" $(@:photo-%=%)

photo-set:
	$(USB) photo "$(PORT)" set "$(FILE)"
