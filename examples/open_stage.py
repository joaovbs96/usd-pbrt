# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Opens a pbrt-v4 scene as a USD stage and prints what the import made.

Needs the plugin on PXR_PLUGINPATH_NAME. Usage: python open_stage.py [scene.pbrt]
"""

import sys

from pxr import Usd

path = sys.argv[1] if len(sys.argv) > 1 else "scene.pbrt"
try:
    stage = Usd.Stage.Open(path)
except Exception:  # USD raises when no plugin reads the file or the file is missing
    stage = None

# Without the plugin there is no stage, or a layer with no import report.
note = stage.GetRootLayer().customLayerData.get("pbrt") if stage else None
if note is None:
    sys.exit(
        "%s did not open as a pbrt scene. Does the file exist, and is the plugin "
        "loaded? Put the folder with its plugInfo.json on PXR_PLUGINPATH_NAME "
        "(see docs/troubleshooting.md)."
        % path
    )

for prim in stage.Traverse():
    print(prim.GetPath(), prim.GetTypeName())

# The import's report, with line numbers: what was dropped or approximated.
for message in list(note.get("dropped", [])) + list(note.get("approximated", [])):
    print(message)
