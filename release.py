#!/usr/bin/env python3
"""Make what a board's update fetches: release.py <https address of the folder> [folder to write]

Builds the program for each chip, then writes helper-N.bin and firmware.json (the version, the chip,
where the program is, its MD5) into the folder, the C6's in esp32c6/ inside it (default: release/). Put both at that address, the .bin first.
Raise VERSION in src/main.cpp before: boards only take a higher number."""
import hashlib, json, pathlib, re, subprocess, sys

here = pathlib.Path(__file__).parent
if len(sys.argv) < 2 or not sys.argv[1].startswith("https://"):
    sys.exit(__doc__)
base, out = sys.argv[1].rstrip("/"), pathlib.Path(sys.argv[2] if len(sys.argv) > 2 else here / "release")
version = int(re.search(r"^#define VERSION (\d+)", (here / "src/main.cpp").read_text(), re.M).group(1))
# A chip's program is no use to another: each has its own folder, and firmware.json says which it's for.
# The S3's is the top one, where the boards already out look (UPDATES in src/main.cpp).
for env, chip, folder in ("esp32s3", "esp32s3", ""), ("xiao-c6", "esp32c6", "esp32c6"):
    subprocess.run(["pio", "run", "-e", env], cwd=here, check=True)
    data = (here / f".pio/build/{env}/firmware.bin").read_bytes()
    if data[12] | data[13] << 8 != {"esp32s3": 9, "esp32c6": 13}[chip]:  # the chip the program itself says it's for
        sys.exit(f"{env} didn't build a program for the {chip}")
    name, at = f"helper-{version}.bin", "/".join(filter(None, (base, folder)))
    (out / folder).mkdir(parents=True, exist_ok=True)
    (out / folder / name).write_bytes(data)
    (out / folder / "firmware.json").write_text(json.dumps({"version": version, "chip": chip, "url": f"{at}/{name}", "md5": hashlib.md5(data).hexdigest()}) + "\n")
    print(f"{chip} version {version}: {len(data)} bytes, {out / folder / name} and firmware.json, for {at}/")
