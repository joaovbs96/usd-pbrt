# Copyright 2025-2026 João Vítor Silva
# SPDX-License-Identifier: Apache-2.0

"""The code blocks of README.md and docs/*.md are tested or marked.

Every fenced code block follows a marker comment that says what it is:

  <!-- snippet: file <path> -->  the block is the file at <path> (relative to
                                 the repository), which a test runs
  <!-- snippet: run -->          shell commands, run here in a copy of
                                 examples/ (usdcat); usdview lines are not run,
                                 but every scene argument must open as a layer
  <!-- snippet: build -->        configure, build, test or install commands
  <!-- snippet: text -->         output, a layout or a fragment; not run

A block without a marker fails the test, so a new example cannot go untested by
accident.
"""

import glob
import os
import re
import shlex
import shutil
import tempfile
import unittest

from pxr import Sdf

import usd_scene_import_test as t

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
MARKER = re.compile(r"^<!-- snippet: (file \S+|run|build|text) -->$")
FENCE = re.compile(r"^(```+)")


def documents():
    paths = [os.path.join(ROOT, "README.md")]
    paths += sorted(glob.glob(os.path.join(ROOT, "docs", "*.md")))
    return paths


def blocks(path):
    """(line, marker or None, code) for every fenced block of a Markdown file."""
    with open(path, encoding="utf-8") as f:
        lines = f.read().splitlines()
    out = []
    i = 0
    while i < len(lines):
        m = FENCE.match(lines[i])
        if not m:
            i += 1
            continue
        start = i
        # The marker is the last non-blank line before the fence.
        j = i - 1
        while j >= 0 and not lines[j].strip():
            j -= 1
        marker = MARKER.match(lines[j].strip()) if j >= 0 else None
        i += 1
        code = []
        while i < len(lines) and not lines[i].startswith(m.group(1)):
            code.append(lines[i])
            i += 1
        out.append((start + 1, marker.group(1) if marker else None, code))
        i += 1
    return out


def all_blocks():
    for path in documents():
        for line, marker, code in blocks(path):
            yield os.path.relpath(path, ROOT).replace(os.sep, "/"), line, marker, code


def scene_arguments(args):
    """The arguments of a usdcat or usdview line that name a layer."""
    return [a for a in args if not a.startswith("-") and ".pbrt" in a]


class DocsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls._folder = tempfile.TemporaryDirectory()
        cls.examples = os.path.join(cls._folder.name, "examples")
        shutil.copytree(os.path.join(ROOT, "examples"), cls.examples)

    @classmethod
    def tearDownClass(cls):
        cls._folder.cleanup()

    def test_every_block_is_marked(self):
        unmarked = ["%s:%d" % (doc, line) for doc, line, marker, _ in all_blocks()
                    if marker is None]
        self.assertEqual(unmarked, [], "code blocks without a snippet marker")

    def test_file_blocks_match_their_files(self):
        count = 0
        for doc, line, marker, code in all_blocks():
            if not marker or not marker.startswith("file "):
                continue
            path = os.path.join(ROOT, marker[5:])
            with open(path, encoding="utf-8") as f:
                expected = f.read().splitlines()
            self.assertEqual(code, expected, "%s:%d differs from %s" % (doc, line, marker[5:]))
            count += 1
        self.assertGreater(count, 0)

    def check_plugin_path(self, where, value):
        # The documented build-tree folder is the one the tests load the plugin from.
        # The documentation names the Release configuration; the tests may run
        # from another one, so the configuration folder is not compared.
        def neutral(path):
            return re.sub(r"/plugin/(Release|RelWithDebInfo|Debug|MinSizeRel)/",
                          "/plugin/<config>/", path.replace("\\", "/"))

        tail = neutral(value).split("<repo>/build/", 1)
        self.assertEqual(len(tail), 2, "%s: %s" % (where, value))
        loaded = [p.replace("\\", "/") for p in
                  os.environ.get("PXR_PLUGINPATH_NAME", "").split(os.pathsep)]
        self.assertTrue(any(neutral(p).endswith("/" + tail[1]) for p in loaded),
                        "%s: %s is not the plugin folder %s" % (where, tail[1], loaded))
        self.assertTrue(any(os.path.isfile(os.path.join(p, "plugInfo.json")) for p in loaded))

    def run_command(self, where, command):
        if command.startswith("set ") or command.startswith("export "):
            name, _, value = command.split(" ", 1)[1].partition("=")
            self.assertEqual(name, "PXR_PLUGINPATH_NAME", where)
            self.check_plugin_path(where, value)
            return
        args = shlex.split(command)
        tool = args[0]
        self.assertIn(tool, ("usdcat", "usdview"), "%s: %s" % (where, command))
        scenes = scene_arguments(args[1:])
        self.assertTrue(scenes, "%s: no scene in %s" % (where, command))
        for scene in scenes:
            # The path is relative to examples/, as in the documentation.
            layer = Sdf.Layer.FindOrOpen(os.path.join(self.examples, scene))
            self.assertIsNotNone(layer, "%s: %s does not open" % (where, scene))
        if tool == "usdcat":
            cwd = os.getcwd()
            os.chdir(self.examples)
            try:
                code, out, err = t.run_tool(*args)
            finally:
                os.chdir(cwd)
            self.assertEqual(code, 0, "%s: %s\n%s" % (where, command, err))
            if "-o" not in args:
                self.assertIn('def Xform "Scene"', out, where)

    def test_run_blocks(self):
        count = 0
        for doc, line, marker, code in all_blocks():
            if marker != "run":
                continue
            for k, command in enumerate(code):
                command = command.strip()
                if command and not command.startswith("#"):
                    self.run_command("%s:%d" % (doc, line + 1 + k), command)
                    count += 1
        self.assertGreater(count, 0)

    def test_links_to_local_files_exist(self):
        link = re.compile(r"\]\(([^)#\s]+)(#[^)\s]*)?\)")
        missing = []
        for path in documents():
            with open(path, encoding="utf-8") as f:
                text = f.read()
            for target, _ in link.findall(text):
                if re.match(r"^[a-z]+:", target):
                    continue
                if not os.path.exists(os.path.join(os.path.dirname(path), target)):
                    missing.append("%s: %s" % (os.path.relpath(path, ROOT), target))
        self.assertEqual(missing, [])

    def test_section_links_exist(self):
        # Links to #anchors of the Markdown files in this repository.
        link = re.compile(r"\]\(([^)#\s]*)#([^)\s]+)\)")
        missing = []
        for path in documents():
            with open(path, encoding="utf-8") as f:
                text = f.read()
            for target, anchor in link.findall(text):
                if re.match(r"^[a-z]+:", target):
                    continue
                doc = os.path.normpath(os.path.join(os.path.dirname(path), target)) if target else path
                if not doc.endswith(".md"):
                    continue
                if anchor not in anchors(doc):
                    missing.append("%s: %s#%s" % (os.path.relpath(path, ROOT), target, anchor))
        self.assertEqual(missing, [])


def anchors(path):
    """GitHub's anchors for the headings of a Markdown file."""
    out = set()
    in_code = False
    with open(path, encoding="utf-8") as f:
        for line in f:
            if FENCE.match(line):
                in_code = not in_code
            if in_code or not line.startswith("#"):
                continue
            title = line.lstrip("#").strip().lower()
            title = re.sub(r"[^\w\- ]", "", title)
            slug = title.replace(" ", "-")
            n = 1
            base = slug
            while slug in out:
                slug = "%s-%d" % (base, n)
                n += 1
            out.add(slug)
    return out


if __name__ == "__main__":
    t.run()
