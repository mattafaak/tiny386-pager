.PHONY: host flash test test-unit test-integration clean help

help:
	@echo "tiny386-pager build targets:"
	@echo "  make host              - Build Linux/SDL host binary (tiny386-host)"
	@echo "  make test              - Run all tests (unit + integration)"
	@echo "  make test-unit         - Run C99 unit tests"
	@echo "  make test-integration  - Run integration tests (requires SDL)"
	@echo "  make flash             - Flash firmware to T-LoRa Pager via ESP-IDF"
	@echo "  make clean             - Remove build artifacts"

host:
	@if [ -f esp/host/Makefile ]; then \
		$(MAKE) -C esp/host; \
	else \
		echo "Host build: run 'make' from esp/host/ once host/Makefile is set up"; \
		echo "  (Task 0.3 — pending)"; \
	fi

test: test-unit test-integration

test-unit:
	@if [ -f tests/unit/Makefile ]; then \
		$(MAKE) -C tests/unit; \
	else \
		echo "Unit tests: run 'make' from tests/unit/ once Makefile is set up"; \
		echo "  (Task 0.4 — pending)"; \
	fi

test-integration:
	@if [ -f tests/integration/Makefile ]; then \
		$(MAKE) -C tests/integration; \
	else \
		echo "Integration tests: run 'make' from tests/integration/ once set up"; \
		echo "  (Task 2.5, 8.2 — pending)"; \
	fi

flash:
	@echo "Flashing T-LoRa Pager via ESP-IDF v5.2.6 at /tmp/esp-idf"
	@echo "Run: bash -c 'source /tmp/esp-idf/export.sh > /dev/null 2>&1 && cd esp && idf.py -p /dev/ttyUSB0 flash'"
	@echo "Or set IDF_PATH=/tmp/esp-idf and source its export.sh first."

clean:
	@rm -f tiny386-host
	@rm -rf esp/build/
	@$(MAKE) -C tests/unit clean 2>/dev/null || true
	@$(MAKE) -C tests/integration clean 2>/dev/null || true
	@echo "Clean done."
