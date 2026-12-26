.PHONY: generate test sim module probe
generate:
	python3 protocol/generate.py

sim:
	$(MAKE) -C ../../modules/mcp_usb/tests test

module:
	$(MAKE) -C ../../modules/mcp_usb build/module_complete

test: generate sim
	python3 -m unittest discover -s tests -v
	$(MAKE) module

.PHONY: preview
preview: gui/build/lj92
gui/build/lj92: ../5d4_stream_lj92.c
	mkdir -p gui/build
	$(CC) -O3 -Wall -Wextra -Werror $< -o $@
