.PHONY: generate test sim module probe
generate:
	python3 protocol/generate.py

sim:
	$(MAKE) -C ../../modules/mcp_usb/tests test

module:
	$(MAKE) -C ../../modules/mcp_usb build/module_complete

probe:
	$(MAKE) -C ../../modules/mcphello build/module_complete

test: generate sim
	python3 -m unittest discover -s tests -v
	$(MAKE) module probe
