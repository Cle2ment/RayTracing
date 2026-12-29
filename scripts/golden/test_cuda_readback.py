"""Compare headless CUDA output with the pre-refactor RTX viewport, never with itself."""

import argparse
import hashlib
import subprocess
import tempfile
from pathlib import Path

# 83bde3f, RTX 5070 Ti Laptop, CUDA 13.5.37, Release. Raw bottom-up RGBA8.
EXPECTED = {
    "1.rgba": "9a790b6d58fc66c1a6a0d86d5553b8eb9f2e79620691657a3cbf4ed839653551",
    "50.rgba": "cd5baeaef613b69c47c5780657e4a36bf3bf70107288ccc9dbf038353caf95ee",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "executable", type=Path, help="explicit peanut-spheres-readback executable"
    )
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        subprocess.run([args.executable.resolve(), directory], check=True, timeout=60)
        for name, expected in EXPECTED.items():
            pixels = (Path(directory) / name).read_bytes()
            actual = hashlib.sha256(pixels).hexdigest()
            if len(pixels) != 400 * 300 * 4 or actual != expected:
                parser.exit(
                    1,
                    f"{name}: expected {expected}, got {actual} ({len(pixels)} bytes)\n",
                )
            print(f"PASS {name} {actual}")


if __name__ == "__main__":
    main()
