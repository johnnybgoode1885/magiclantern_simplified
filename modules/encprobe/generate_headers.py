"""Generate private encoder probe headers from the owner's firmware and source."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parent
rom = Path(os.environ["ML_5D4_ROM"]).resolve()
if hashlib.sha256(rom.read_bytes()).hexdigest() != "f8c99dda61b9a27775197b2da9ed6658f5d8dae2be72a59443437bccfa98e159":
    raise SystemExit("Expected the 5D4 1.3.3 ROM image")
os.environ["ML_5D4_ROM"] = str(rom)
os.environ["H4K_ALLI_KBPS"] = "90000"
os.environ.pop("H4K_DIMS", None)
os.environ.pop("H4K_BUF16", None)

with tempfile.TemporaryDirectory() as tmp:
    def run(*args):
        subprocess.run(args, cwd=tmp, check=True)

    for name, folder in (("hook", "reloc"), ("exc", "exc")):
        run("arm-none-eabi-as", "-march=armv7-a", root/folder/(name+".S"), "-o", name+".o")
        run("arm-none-eabi-objcopy", "-O", "binary", name+".o", name+".bin")
    run(sys.executable, root/"reloc/reloc.py")
    run(sys.executable, root/"reloc/gen.py", "0x9800000", "h4k_blob.h")
    symbols = subprocess.check_output(["arm-none-eabi-nm", "exc.o"], cwd=tmp, text=True)
    offsets = {row[2]: int(row[0], 16) for row in map(str.split, symbols.splitlines()) if len(row) == 3}
    code = (Path(tmp)/"exc.bin").read_bytes()
    size = offsets["data"]
    words = struct.unpack(f"<{size//4}I", code[:size])
    header = ["/* Generated from exc/exc.S. Keep this file private. */"]
    for symbol in ("und_entry", "pabt_entry", "dabt_entry", "data"):
        header.append(f"#define EXC_{symbol.upper()} {offsets[symbol]:#x}")
    header += [f"#define EXC_CODE_WORDS {len(words)}", f"#define EXC_DATA_SIZE {len(code)-size:#x}",
               "static const uint32_t exc_code[EXC_CODE_WORDS] = {"]
    for i in range(0, len(words), 6):
        header.append("    " + ", ".join(f"{word:#010x}" for word in words[i:i+6]) + ",")
    (root/"exc_blob.h").write_text("\n".join(header) + "\n};\n")
    (root/"h4k_blob.h").write_bytes((Path(tmp)/"h4k_blob.h").read_bytes())
