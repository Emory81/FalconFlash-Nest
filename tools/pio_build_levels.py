"""PlatformIO pre-build hook: regenerate include/super_flashy_levels.h from
levels/*.txt, and include/golf_levels.h from golf/*.txt, so a new or edited
level is picked up by a normal build/upload."""

import sys
from pathlib import Path

Import("env")  # noqa: F821  (provided by PlatformIO)

sys.path.insert(0, str(Path(env["PROJECT_DIR"]) / "tools"))  # noqa: F821
import build_golf  # noqa: E402
import build_levels  # noqa: E402

if build_levels.main(["--quiet"]) != 0 or build_golf.main(["--quiet"]) != 0:
    env.Exit(1)  # noqa: F821

# The size PlatformIO reports leaves out the image headers and padding, so it can
# pass a firmware that does not fit its partition, and the board then only
# restarts. Check the file that is actually flashed.
APP_PARTITION_BYTES = 0x180000  # app0 in partitions.csv


def check_image_size(source, target, env):
    size = Path(str(target[0])).stat().st_size
    if size > APP_PARTITION_BYTES:
        print(f"ERROR: firmware.bin is {size - APP_PARTITION_BYTES} bytes too big "
              "for the app partition")
        Path(str(target[0])).unlink()
        env.Exit(1)


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", check_image_size)  # noqa: F821
