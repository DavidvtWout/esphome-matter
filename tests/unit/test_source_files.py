from pathlib import Path

from esphome.const import SOURCE_FILE_EXTENSIONS
from esphome.loader import ComponentManifest

import components.matter as matter

COMPONENT_DIR = Path(matter.__file__).parent


def test_all_source_files_are_discovered() -> None:
    """ESPHome silently skips source files that it doesn't discover, which only shows up as compile or link errors.

    With recursive_sources, which to_code enables, ESPHome looks one directory deep and skips directories that contain
    an __init__.py.
    """
    manifest = ComponentManifest(matter, recursive_sources=True)

    discovered = {resource.resource for resource in manifest.resources}
    on_disk = {
        path.relative_to(COMPONENT_DIR).as_posix()
        for path in COMPONENT_DIR.rglob("*")
        if path.suffix in SOURCE_FILE_EXTENSIONS
    }

    assert discovered == on_disk
