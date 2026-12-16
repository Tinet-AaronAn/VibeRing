SWIFTC ?= swiftc
BIN := .build/vibering-ax
SPEECH_APP := .build/VibeRingSpeech.app
SPEECH_BIN := $(SPEECH_APP)/Contents/MacOS/vibering-speech
SEND_APP := .build/VibeRing Send.app
SEND_SRC := Decision.swift Mac.swift SurveyMap.swift Composer.swift Delivery.swift Send.swift

.PHONY: all test sender
all: $(BIN)

sender: .build/send-signed

.build/send-signed: $(SEND_SRC) SendInfo.plist Signing.py Makefile
	mkdir -p "$(SEND_APP)/Contents/MacOS"
	plutil -convert binary1 -o "$(SEND_APP)/Contents/Info.plist" SendInfo.plist
	$(SWIFTC) -O -module-name VibeRingSend $(SEND_SRC) -o "$(SEND_APP)/Contents/MacOS/VibeRing Send"
	../.venv/bin/python3 -Es Signing.py sign
	touch "$@"

$(BIN): Decision.swift Mac.swift SurveyMap.swift AskSurvey.swift Survey.swift main.swift
	mkdir -p .build
	$(SWIFTC) -O $^ -o $@

$(SPEECH_BIN): Speech.swift SpeechInfo.plist
	mkdir -p $(SPEECH_APP)/Contents/MacOS
	plutil -convert binary1 -o $(SPEECH_APP)/Contents/Info.plist SpeechInfo.plist
	$(SWIFTC) -O -module-name VibeRingSpeech Speech.swift -o $@
	codesign --force --sign - --timestamp=none $(SPEECH_APP)
	codesign --verify --strict $(SPEECH_APP)

.build/vibering-voice-copy: VoiceCopy.swift
	mkdir -p .build
	$(SWIFTC) -O $< -o $@

.build/vibering-speech: SpeechLauncher.py $(SPEECH_BIN) .build/vibering-voice-copy
	install -m 755 SpeechLauncher.py $@

test: $(BIN) .build/vibering-speech
	$(SWIFTC) -typecheck $(SEND_SRC)
	.build/vibering-voice-copy --self-test
	$(SWIFTC) Decision.swift tests/DecisionTests.swift -o .build/decision-tests
	.build/decision-tests
	$(SWIFTC) SurveyMap.swift AskSurvey.swift Composer.swift tests/SurveyMapTests.swift -o .build/survey-map-tests
	.build/survey-map-tests
	python3 tests/protocol.py
