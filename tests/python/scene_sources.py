# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Where the downloaded test scenes are.

Two layouts are read, the first one wins for a scene found in both:

- the folder in USD_SCENE_IMPORT_TEST_SCENES (<root>/<scene>/pbrt-v4/<scene>/scene*.pbrt
  and <root>/pbrt-v4-scenes/<scene>/*.pbrt, as prism-rt-test-data's tools/fetch.py writes it);
- a cache folder of already fetched scenes, in PRISM_TEST_DATA_CACHE: archives
  are unpacked into <cache>/<name>/ (marked by .fetched), git checkouts into
  <cache>/git/<repository>-<commit>/. The entry file of each scene is found by
  its name.
"""

import glob
import os

ROOT = os.environ.get("USD_SCENE_IMPORT_TEST_SCENES", "")
CACHE = os.environ.get("PRISM_TEST_DATA_CACHE", "")


def _glob(base, pattern):
    if not base or not os.path.isdir(base):
        return []
    return sorted(glob.glob(os.path.join(base, pattern)))


def resource_scenes():
    """{scene name: scene*.pbrt} of the rendering-resources scenes."""
    found = {}
    for path in _glob(ROOT, os.path.join("*", "pbrt-v4", "*", "scene*.pbrt")):
        found.setdefault(os.path.basename(os.path.dirname(path)), path)
    # <cache>/resources-pbrt-<scene>/<scene>/scene-v4.pbrt
    for path in _glob(CACHE, os.path.join("resources-pbrt-*", "*", "scene*.pbrt")):
        recipe = os.path.dirname(os.path.dirname(path))
        if os.path.exists(os.path.join(recipe, ".fetched")):
            found.setdefault(os.path.basename(os.path.dirname(path)), path)
    return found


def pbrt_v4_scenes_files():
    """The .pbrt files of the pbrt-v4-scenes folders (<scene>/<file>.pbrt)."""
    found = _glob(ROOT, os.path.join("pbrt-v4-scenes", "*", "*.pbrt"))
    seen = {name_of(p) for p in found}
    # <cache>/git/pbrt-v4-scenes-<commit>/<scene>/<file>.pbrt
    for path in _glob(CACHE, os.path.join("git", "pbrt-v4-scenes-*", "*", "*.pbrt")):
        if name_of(path) not in seen:
            found.append(path)
            seen.add(name_of(path))
    return sorted(found)


def name_of(path):
    """<scene>/<file> of a file from pbrt_v4_scenes_files."""
    return "/".join(os.path.normpath(path).split(os.sep)[-2:])
