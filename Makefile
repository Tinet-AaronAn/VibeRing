PORT ?= /dev/cu.usbmodem1101
HOST ?= $(shell ipconfig getifaddr en0)
PIO := uvx --from platformio==6.2.0 pio
BRIDGE := uv run --locked python -m bridge

.PHONY: test firmware probe survey survey-card survey-front survey-map survey-ask init pair status demo start inspect pair-relay relay-demo relay-start relay-package
.PHONY: speech voice-authorize voice-start relay-voice-start
.PHONY: send-setup send-authorize send-check send-survey send-enable send-disable
.PHONY: service-install service-status service-restart service-uninstall

test:
	uv run --locked python -m unittest discover -s tests -v
	$(MAKE) -C native test
	mkdir -p firmware/.build
	$(CXX) -std=c++11 -Wall -Wextra -Ifirmware/include firmware/tests/motion.cpp -o firmware/.build/motion-test
	firmware/.build/motion-test
	$(CXX) -std=c++11 -Wall -Wextra -Ifirmware/include firmware/tests/settings.cpp -o firmware/.build/settings-test
	firmware/.build/settings-test
	$(CXX) -std=c++11 -Wall -Wextra -Ifirmware/include firmware/tests/ui_layout.cpp -o firmware/.build/ui-layout-test
	firmware/.build/ui-layout-test
	$(CXX) -std=c++11 -Wall -Wextra -Ifirmware/include firmware/tests/voice.cpp -o firmware/.build/voice-test
	firmware/.build/voice-test

firmware:
	$(PIO) run -d firmware

probe survey:
	$(MAKE) -C native
	native/.build/vibering-ax $@

survey-card:
	$(MAKE) -C native
	native/.build/vibering-ax survey --enable-electron

survey-front:
	$(MAKE) -C native
	@echo '请在 15 秒内切换到 Grok Build，保持卡片打开，等待 5 秒再返回终端。'
	native/.build/vibering-ax survey --enable-electron --wait-for-editor

survey-map:
	$(MAKE) -C native
	@echo '请在 15 秒内切回 Grok Build，保持卡片打开 5 秒。本机仅核对控件与任务的关联。'
	$(BRIDGE) survey-map

survey-ask:
	$(MAKE) -C native
	@echo '请在 15 秒内切回 Grok Build，先别作答。只读采样，脱敏结构保存到 native/.build/ask-survey.json。'
	$(BRIDGE) survey-ask

init:
	$(BRIDGE) init "$(HOST)"

.PHONY: seed-home
pair status seed-home:
	$(BRIDGE) $@ "$(PORT)"

pair-relay:
	$(BRIDGE) pair --relay "$(PORT)"

relay-demo:
	$(BRIDGE) serve --relay --demo

relay-start:
	$(BRIDGE) serve --relay

speech:
	$(MAKE) -C native .build/vibering-speech

voice-authorize: speech
	native/.build/vibering-speech --authorize

send-setup:
	.venv/bin/python3 -Es native/Signing.py setup
	$(MAKE) -C native sender

send-authorize send-check send-survey send-enable send-disable:
	python3 native/SendLauncher.py $(@:send-%=%)

voice-start: speech
	$(BRIDGE) serve --voice

relay-voice-start: speech
	$(BRIDGE) serve --relay --voice

service-install: speech
	uv sync --locked
	.venv/bin/python3 -Es -m bridge.launchagent install

service-status service-restart service-uninstall:
	.venv/bin/python3 -Es -m bridge.launchagent $(@:service-%=%)

relay-package:
	COPYFILE_DISABLE=1 tar -czf vibering-relay.tar.gz -C "$(CURDIR)/bridge" relay.py -C "$(CURDIR)/deploy" README.md vibering-relay.service

demo:
	$(BRIDGE) serve --demo

start:
	$(BRIDGE) serve

inspect:
	$(BRIDGE) inspect
