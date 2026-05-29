.PHONY: all test-display test-vbe test-audio test-win95 test-win98 clean

all: test-display test-audio test-win95 test-win98

test-display:
	@bash test_display.sh

test-vbe:
	@bash test_vbe_config.sh

test-audio:
	@python3 test_audio.py

test-win95:
	@bash test_win95_boot.sh

test-win98:
	@bash test_win98_boot.sh

clean:
	@echo "Nothing to clean in integration tests"
