# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Opens a pbrt-v4 scene with file format arguments and references it.

Needs the plugin on PXR_PLUGINPATH_NAME. Run it in the folder of scene.pbrt.
"""

from pxr import Sdf, Usd

# Arguments in the asset path, after :SDF_FORMAT_ARGS:, separated by '&'.
stage = Usd.Stage.Open(
    "scene.pbrt:SDF_FORMAT_ARGS:convertCoordinates=0&environmentMap=uniform")
print(stage.GetDefaultPrim().GetPath())

# The same arguments as a dictionary. With invalidValues=refuse, a file with an
# element that cannot be converted does not open.
layer = Sdf.Layer.FindOrOpen("scene.pbrt", args={"invalidValues": "refuse"})
print(layer is not None)

# A .pbrt file is a layer like any other: reference it from a USD stage.
stage = Usd.Stage.CreateInMemory()
prim = stage.DefinePrim("/World/Imported")
prim.GetReferences().AddReference("scene.pbrt")
print(stage.GetPrimAtPath("/World/Imported/Lights"))
