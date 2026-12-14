#!/usr/bin/env python3
"""Regular-file tests for Brick publication and build provenance."""
import argparse
import fcntl
import os
from pathlib import Path
import runpy
import subprocess
import tempfile
import unittest
from unittest.mock import patch


REPO = Path(__file__).resolve().parents[4]
ARTIFACTS = REPO / "scripts/brick-artifacts.py"
API = runpy.run_path(str(ARTIFACTS))
FUNCTIONS = API["publish"].__globals__
CORE_CHECK = runpy.run_path(str(REPO / "scripts/verify-brick-cores.py"))


class ArtifactsTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="brick-provenance-")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.store = self.root / ".builds"
        self.store.mkdir()
        self.image = self.root / "sdcard.img"
        self.manifest = self.root / "manifest.json"
        self.aliases = {self.image: "sdcard.img", self.manifest: "manifest.json"}

    def bundle(self, data, complete=True):
        stage = Path(tempfile.mkdtemp(dir=self.store))
        (stage / "sdcard.img").write_bytes(data)
        API["json_write"](stage / "manifest.json", {
            "schema": 1, "image": API["digest"](stage / "sdcard.img"),
            "invocation": stage.name, "build_succeeded": complete,
        })
        return stage

    def test_core_acceptance_replays_and_compares_all_bytes(self):
        vendor = self.root / "vendor"
        (vendor / "cores").mkdir(parents=True)
        for name in CORE_CHECK["CORES"]:
            (vendor / "cores" / name).write_bytes(b"original")
        self.image.write_bytes(b"image")
        API["json_write"](self.manifest, {
            "schema": 1, "build_succeeded": True, "image": API["digest"](self.image),
            "observed_external_inputs": {"vendor": {
                "cores/" + name: API["digest"](vendor / "cores" / name)
                for name in CORE_CHECK["CORES"]
            }},
        })

        shipped = b"stripped+normalized"

        def run(argv, **kwargs):
            tool = argv[0].name
            if tool.endswith("-strip"):
                self.assertEqual(argv[1:-1], ["--remove-section=.comment", "--remove-section=.note"])
                argv[-1].write_bytes(b"stripped")
            elif tool == "patchelf":
                self.assertEqual(argv[1], "--make-rpath-relative")
                self.assertEqual(argv[-2], "--no-standard-lib-dirs")
                argv[-1].write_bytes(argv[-1].read_bytes() + b"+normalized")
            else:
                self.assertEqual(tool, "unsquashfs")
                kwargs["stdout"].write(shipped)

        with patch.object(subprocess, "run", run):
            CORE_CHECK["verify"](self.image, vendor, self.root / "host")
            shipped = b"stripped+different!"
            with self.assertRaisesRegex(ValueError, "shipped bytes differ"):
                CORE_CHECK["verify"](self.image, vendor, self.root / "host")

    def publish(self, data):
        with API["lock"](self.store / ".lock"):
            return API["publish"](self.bundle(data), self.store, self.aliases)

    def test_legacy_regular_image_and_two_successes(self):
        self.image.write_bytes(b"old standalone image")
        first = self.publish(b"first")
        current = API["current"](self.store)
        self.assertEqual(current, first)
        self.assertEqual((current / "sdcard.img").read_bytes(), b"first")
        self.assertEqual(API["json_read"](current / "manifest.json")["image"], API["digest"](self.image))
        self.assertTrue(self.image.is_symlink())
        legacy, = self.store.glob("legacy-*")
        self.assertEqual(legacy.read_bytes(), b"old standalone image")
        second = self.publish(b"second")
        third = self.publish(b"third")
        self.assertFalse(first.exists())
        self.assertEqual((third / ".previous").read_text(), second.name)
        self.assertEqual(self.image.read_bytes(), b"third")
        self.assertTrue(second.is_dir())

    def test_populated_directory_migration(self):
        release = self.root / "release"
        release.mkdir()
        (release / "existing.img.xz").write_bytes(b"original")
        with API["lock"](self.store / ".lock"):
            API["publish"](self.bundle(b"new release"), self.store, {release: "."})
        self.assertTrue(release.is_symlink())
        self.assertEqual((release / "sdcard.img").read_bytes(), b"new release")
        legacy, = self.store.glob("legacy-*")
        self.assertEqual((legacy / "existing.img.xz").read_bytes(), b"original")

    def test_failures_before_and_after_pointer_switch(self):
        first = self.publish(b"first")
        with patch.dict(FUNCTIONS, sync=lambda path: self.raise_io_error()):
            with self.assertRaises(OSError):
                self.publish(b"file sync failure")
        self.assertEqual(API["current"](self.store), first)
        replace = os.replace

        def reject_pointer(source, destination):
            if destination == self.store / "current":
                raise OSError("injected rename failure")
            return replace(source, destination)

        with patch.object(os, "replace", reject_pointer):
            with self.assertRaisesRegex(OSError, "rename"):
                self.publish(b"rename fails")
        self.assertEqual(API["current"](self.store), first)
        sync_dir = API["sync_dir"]

        def reject_after_switch(path):
            if path == self.store and API["current"](self.store) != first:
                raise OSError("injected directory sync failure")
            sync_dir(path)

        with patch.dict(FUNCTIONS, sync_dir=reject_after_switch):
            with self.assertRaises(API["PublicationError"]) as raised:
                self.publish(b"durability uncertain")
        self.assertEqual(raised.exception.status, 2)
        selected = API["current"](self.store)
        self.assertNotEqual(selected, first)
        self.assertEqual(API["successful_generation"](self.store, selected), first)
        final = self.publish(b"confirmed")
        self.assertEqual((final / ".previous").read_text(), first.name)
        self.assertFalse(selected.exists())

    @staticmethod
    def raise_io_error():
        raise OSError("injected I/O failure")

    def test_export_rejects_partial_and_mismatched_build(self):
        output = self.root / "out"
        API["export_image"](self.bundle(b"working"), output, False)
        with self.assertRaisesRegex(ValueError, "did not complete"):
            API["export_image"](self.bundle(b"partial", False), output, False)
        modified = self.bundle(b"source")
        (modified / "sdcard.img").write_bytes(b"corrupted")
        with self.assertRaisesRegex(ValueError, "does not match"):
            API["export_image"](modified, output, False)
        self.assertEqual((output / "brick-sdcard.img").read_bytes(), b"working")

    def test_staged_copy_checks_the_manifest_it_copied(self):
        source = self.bundle(b"image")
        stage = self.root / "staging"
        stage.mkdir()
        digest = API["digest"]

        def replace_manifest(path, target=None):
            if path == source / "manifest.json" and target is not None:
                target.write(b'{"schema":1,"image":{"sha256":"wrong"},"build_succeeded":true}')
            return digest(path, None if path == source / "manifest.json" else target)

        with patch.dict(FUNCTIONS, digest=replace_manifest):
            with self.assertRaisesRegex(ValueError, "does not match"):
                API["stage_copy"](source, stage, API["IMAGE_FILES"])

    def test_explicit_previous_pins_generation_during_export(self):
        images = self.root / "images"
        store = images / ".brick-builds"
        store.mkdir(parents=True)
        alias = {images / "sdcard.img": "sdcard.img"}
        for data in (b"earlier", b"latest"):
            stage = self.bundle(data)
            with API["lock"](store / ".lock"):
                API["publish"](stage, store, alias)
        real_export = API["export_image"]

        def verify_lock(source, dest, previous):
            with (store / ".lock").open("rb") as stream:
                with self.assertRaises(BlockingIOError):
                    fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
            self.assertTrue(previous)
            self.assertEqual((source / "sdcard.img").read_bytes(), b"earlier")
            real_export(source, dest, previous)

        output = self.root / "out"
        with patch.dict(FUNCTIONS, export_image=verify_lock):
            API["export_previous"](argparse.Namespace(images=images, destination=output, generation="previous"))
        self.assertEqual((output / "brick-previous.img").read_bytes(), b"earlier")

    def test_kernel_receipt_and_shipped_module_mismatch(self):
        names = ("Image", "brick.dtb", *API["MODULES"])
        kernel = self.root / "kernel"
        kernel.mkdir()
        for name in names:
            (kernel / name).write_text(name)
        outputs = API["inventory"](kernel, names)
        modules = {name: outputs[name] for name in API["MODULES"]}
        receipt = kernel / "receipt.json"
        with patch.dict(FUNCTIONS, kernel_inputs=lambda: {}):
            dev = API["kernel_provenance"](kernel, modules, receipt, outputs, False)
            self.assertIsNone(dev["receipt"])
            API["json_write"](receipt, {"schema": 1, "outputs": outputs, "inputs": {}})
            report = API["kernel_provenance"](kernel, modules, receipt, outputs, True)
            self.assertTrue(report["receipt_matches_selected_outputs"])
            wrong_boot = dict(outputs, Image={"size": 1, "sha256": "wrong"})
            report = API["kernel_provenance"](kernel, modules, receipt, wrong_boot, False)
            self.assertTrue(report["installed_modules_match_selected_outputs"])
            self.assertFalse(report["boot_matches_selected_outputs"])
            with self.assertRaisesRegex(ValueError, "matching kernel"):
                API["kernel_provenance"](kernel, modules, receipt, wrong_boot, True)
            modules["brick-pad.ko"] = {"size": 1, "sha256": "wrong"}
            with self.assertRaisesRegex(ValueError, "matching kernel"):
                API["kernel_provenance"](kernel, modules, receipt, outputs, True)
            (kernel / "Image").write_bytes(b"wrong")
            self.assertIsNone(API["kernel_provenance"](kernel, modules, receipt, outputs, False)["receipt"])

    def test_release_requires_clean_revisions_and_passes_verified_vendor_snapshot(self):
        observed = {"revision": "0" * 40, "dirty": True}
        with patch.dict(FUNCTIONS, git_observation=lambda directory: observed):
            with self.assertRaisesRegex(ValueError, "clean committed"):
                API["build_inputs"](True)
        vendor = self.root / "vendor"
        vendor.mkdir()
        (vendor / "input.h").write_bytes(b"original")
        checks = API["inventory"](vendor, ["input.h"])
        snapshot = self.root / "snapshot"
        API["copy_verified_inputs"](vendor, snapshot, checks)
        (vendor / "input.h").write_bytes(b"replacement")
        self.assertEqual(API["inventory"](snapshot, checks), checks)
        with self.assertRaisesRegex(ValueError, "changed during"):
            API["copy_verified_inputs"](vendor, self.root / "failed", checks)

    def test_release_copy_checks_brick_pair_and_preserves_previous_bundle(self):
        source = self.root / "release-inputs"
        source.mkdir()
        compressed = source / "TortOS-v1-brick.img.xz"
        compressed.write_bytes(b"first Brick")
        for name in ("brick-sources.tar", "pixel2-sources.tar", "pixel2.img.xz"):
            (source / ("TortOS-v1-" + name)).write_bytes(b"fixture")
        API["json_write"](source / "TortOS-v1-brick.manifest.json", {
            "schema": 1, "mode": "release", "build_succeeded": True,
            "compressed_image": {"name": compressed.name, **API["digest"](compressed)},
        })
        args = argparse.Namespace(source=source, destination=self.root)
        API["release_export"](args)
        compressed.write_bytes(b"damaged")
        with self.assertRaisesRegex(ValueError, "digest mismatch"):
            API["release_export"](args)
        self.assertEqual((self.root / "release" / compressed.name).read_bytes(), b"first Brick")
        self.assertIn("TortOS-v1-brick.manifest.json", (self.root / "release/SHA256SUMS").read_text())

    def test_finish_rejects_verified_image_from_another_invocation(self):
        run = self.root / ".brick-run.current"
        verified = run / "verified"
        verified.mkdir(parents=True)
        inputs = {"checkout_observations": {}, "observed_external_inputs": {}}
        API["json_write"](run / "inputs.json", {"schema": 1, "mode": "development", **inputs})
        API["json_write"](verified / "verified.json", {"schema": 1, "invocation": "old"})
        with patch.dict(FUNCTIONS, build_inputs=lambda release: inputs):
            with self.assertRaisesRegex(ValueError, "different invocation"):
                API["finish"](argparse.Namespace(run=run))

    def test_shell_only_finishes_successful_full_invocation(self):
        text = (REPO / "scripts/build.sh").read_text()
        flow = text[text.index("ARTIFACTS=/src"):].replace("python3 ", "artifact ")
        for goal, make_status, calls in (([], 0, "capture\nfinish\n"),
                                         ([], 9, "capture\n"),
                                         (["host-squashfs-dirclean"], 0, "")):
            with self.subTest(goal=goal, make_status=make_status):
                # The actual Brick orchestration runs with synthetic make and
                # artifact functions to isolate it from Buildroot and Docker.
                script = """
set -eu
OUTPUT=$1
status=$2
shift 2
BUILDROOT=/unused EXTERNAL=/unused DEFCONFIG=brick_defconfig
tarball=/unused BUILDROOT_VERSION=test
unset PLASTRON_RELEASE BRICK_ARTIFACT_EXPORT
make() {
    case " $* " in *' brick_defconfig '*) return 0 ;; esac
    return "$status"
}
artifact() { printf '%s\n' "$2"; }
""" + flow
                result = subprocess.run(["sh", "-c", script, "test", self.root, str(make_status), *goal],
                                        capture_output=True, text=True)
                self.assertEqual(result.stdout, calls, result.stderr)
                self.assertEqual(result.returncode, 1 if make_status else 0)


if __name__ == "__main__":
    unittest.main()
