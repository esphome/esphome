import esphome.codegen as cg

CODEOWNERS = ["@clydebarrow"]
DOMAIN = "littlefs"

LITTLEFS_VERSION = "2.11.3"


def add_library() -> None:
    """Add the littlefs C library, built without heap use, debug output or log output."""
    cg.add_library(
        "littlefs",
        LITTLEFS_VERSION,
        f"https://github.com/esphome-libs/littlefs.git#v{LITTLEFS_VERSION}-esphome.2",
    )
    for flag in ("LFS_NO_MALLOC", "LFS_NO_DEBUG", "LFS_NO_WARN", "LFS_NO_ERROR"):
        cg.add_build_flag(f"-D{flag}")
