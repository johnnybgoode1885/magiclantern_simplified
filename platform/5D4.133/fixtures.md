# Private offline inputs for the 5D4 port

The core build and synthetic tests require no personal captures. Keep
reference inputs outside the checkout. Use an external directory of
aliases or symbolic links to avoid renaming originals.

- Set `RESEARCH_5D4` to the fixture directory for extended platform
  checks. Provide the trusted RAM image digest as `ML_5D4_RAM_SHA256`
  for the foundation audit, volume audit and webcam replay. These checks
  reject an image when the expected digest is missing or different.
- The platform checks use `data/calibration.MLV`, `data/unpacked.MLV`,
  `data/usb-logs/fhd-ch8/ch8-1.bin` and `data/usb-logs/burst/` for
  the calibration, unpacked clip, single-frame and burst fixtures.
- For USB reference replay, use `reference.MLV` and `partial.MLV` at the
  reference root and `stream.MLV` next to the streaming trace. Set
  `ML_5D4_RAW_SHA256` to the trusted decoded RAW digest for the reference clip.
- To generate the optional USB menu labels, set `USB_MENU_FONT` to a
  standalone TTF or OTF you may use. The module uses its bitmap fallback otherwise.
- For Filmlook regeneration set `ML_LOOKS_DIR` to the directory containing
  the reference looks module. For replay also set `ML_5D4_RAM` to the
  RAM image. The normal module build uses the included color tables.

Do not derive an expected digest from an unverified test input. Preserve
the reference digests separately with the trusted fixtures.
