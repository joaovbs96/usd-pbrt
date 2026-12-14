# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""Which channel of a PNG a float texture reads: the alpha of an RGBA image, the
mean of the colours of any other (an alpha that is 1 everywhere is dropped), as
pbrt's MIPMap does."""

import os
import struct
import tempfile
import unittest
import zlib

from pxr import UsdShade

import usd_scene_import_test as t

# PNG colour types by channel count, and the pixel of the test images.
KINDS = {
    "grey": (0, bytes([90])),
    "rgb": (2, bytes([250, 100, 10])),
    "rgba": (6, bytes([250, 100, 10, 128])),
    "opaque": (6, bytes([250, 100, 10, 255])),
}


def write_png(path, color_type, pixel):
    def chunk(tag, data):
        body = tag + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    header = struct.pack(">IIBBBBB", 2, 2, 8, color_type, 0, 0, 0)
    rows = (b"\0" + pixel * 2) * 2
    with open(path, "wb") as out:
        out.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                  chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


class FloatTextureChannelsTest(t.StageTestCase):
    def nodes(self, directory, kind):
        color_type, pixel = KINDS[kind]
        write_png(os.path.join(directory, kind + ".png"), color_type, pixel)
        path = os.path.join(directory, kind + ".pbrt")
        with open(path, "w") as scene:
            scene.write('WorldBegin\nTexture "a" "float" "imagemap" "string filename" "%s.png"\n'
                        'Shape "trianglemesh" "point3 P" [ 0 0 0 1 0 0 0 1 0 ] "point2 uv" '
                        '[ 0 0 1 0 0 1 ] "integer indices" [ 0 1 2 ] "texture alpha" "a"\n' % kind)
        self.stage = stage = t.open_stage(path)  # the shaders returned need it
        for prim in stage.Traverse():
            shader = UsdShade.Shader(prim)
            if shader and shader.GetIdAttr().Get() == "ND_open_pbr_surface_surfaceshader":
                return {UsdShade.Shader(p).GetIdAttr().Get(): UsdShade.Shader(p)
                        for p in prim.GetParent().GetChildren() if UsdShade.Shader(p)}
        self.fail("no surface")

    def test_an_rgba_image_gives_its_alpha(self):
        with tempfile.TemporaryDirectory() as directory:
            nodes = self.nodes(directory, "rgba")
            self.assertIn("ND_image_color4", nodes)
            self.assertEqual(nodes["ND_extract_color4"].GetInput("index").Get(), 3)

    def test_other_images_give_the_mean_of_the_colours(self):
        with tempfile.TemporaryDirectory() as directory:
            for kind in ("grey", "rgb", "opaque"):
                with self.subTest(kind=kind):
                    nodes = self.nodes(directory, kind)
                    self.assertIn("ND_image_color3", nodes)
                    weights = nodes["ND_luminance_color3"].GetInput("lumacoeffs").Get()
                    for weight in weights:
                        self.assertAlmostEqual(weight, 1 / 3, places=6)


if __name__ == "__main__":
    unittest.main()
