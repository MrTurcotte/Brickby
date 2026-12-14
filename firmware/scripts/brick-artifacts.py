#!/usr/bin/env python3
"""Build-host provenance and atomic publication for Brick artifacts."""
import argparse
from contextlib import contextmanager
import ctypes
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import uuid


SCHEMA = 1
REPO = Path(__file__).resolve().parents[1]
BOARD = REPO / "buildroot/board/brick"


class PublicationError(RuntimeError):
    def __init__(self, message, status):
        super().__init__(message)
        self.status = status


IMAGE_FILES = ("sdcard.img", "manifest.json")
MODULES = ("brick-pad", "pvrsrvkm", "dc_sunxi", "cfg80211", "xr829_mac",
           "xr829_core", "xr829_wlan", "bluetooth", "hci_uart", "xradio_btlpm", "xradio_btfdi")
MODULES = tuple(name + ".ko" for name in MODULES)


def digest(path, target=None):
    checksum = hashlib.sha256()
    size = 0
    fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as stream:
        if not stat.S_ISREG(os.fstat(stream.fileno()).st_mode):
            raise ValueError("artifact input is not a regular file")
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            checksum.update(block)
            size += len(block)
            if target is not None:
                target.write(block)
    return {"sha256": checksum.hexdigest(), "size": size}


def json_write(path, record):
    with path.open("x", encoding="utf-8") as stream:
        json.dump(record, stream, sort_keys=True, indent=2)
        stream.write("\n")


def json_read(path):
    fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW)
    with os.fdopen(fd, "rb") as stream:
        if not stat.S_ISREG(os.fstat(stream.fileno()).st_mode):
            raise ValueError("artifact record is not a regular file")
        data = stream.read(4 * 1024 * 1024 + 1)
    if len(data) > 4 * 1024 * 1024:
        raise ValueError("oversized artifact record")
    record = json.loads(data)
    if not isinstance(record, dict) or record.get("schema") != SCHEMA:
        raise ValueError("unsupported artifact record")
    return record


def sync(path):
    with os.fdopen(os.open(path, os.O_RDONLY), "rb") as stream:
        os.fsync(stream.fileno())


def sync_dir(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


@contextmanager
def lock(path, mode=fcntl.LOCK_EX):
    if path.parent.is_symlink():
        raise ValueError("unexpected lock directory symlink")
    path.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(path, os.O_CREAT | os.O_RDONLY | os.O_NOFOLLOW, 0o644)
    try:
        fcntl.flock(fd, mode)
        yield fd
    finally:
        os.close(fd)


def generation(store, name):
    if not re.fullmatch(r"generation-[0-9a-f]{32}", name):
        raise ValueError("invalid generation name")
    path = store / name
    if path.is_symlink() or not path.is_dir():
        raise ValueError("missing generation directory")
    return path


def current(store):
    pointer = store / "current"
    if pointer.is_symlink():
        return generation(store, os.readlink(pointer))
    if pointer.exists():
        raise ValueError("unexpected non-symlink generation pointer")
    return None


def successful_generation(store, selected):
    if selected is not None and not (selected / ".published").is_file():
        previous = (selected / ".previous").read_text().strip()
        return generation(store, previous) if previous else None
    return selected


def exchange(left, right):
    """Linux atomic exchange preserves a populated legacy directory in migration."""
    libc = ctypes.CDLL(None, use_errno=True)
    if not hasattr(libc, "renameat2"):
        raise ValueError("this host cannot atomically migrate a legacy directory")
    if libc.renameat2(-100, os.fsencode(left), -100, os.fsencode(right), 2):
        raise OSError(ctypes.get_errno(), "could not atomically migrate legacy directory")


def publish(stage, store, aliases):
    """Call with the store's exclusive lock, after staging on the same filesystem."""
    selected = current(store)
    old = successful_generation(store, selected)
    previous = (old / ".previous").read_text().strip() if old else ""
    name = "generation-" + uuid.uuid4().hex
    result = store / name
    pointer = store / "current"
    pending = store / (".pointer-" + name)
    (stage / ".previous").write_text(old.name if old else "", encoding="ascii")
    for item in stage.iterdir():
        if item.is_symlink() or not item.is_file():
            raise ValueError("unexpected staged artifact")
        sync(item)
    sync_dir(stage)
    installed = []
    switched = False
    try:
        stage.rename(result)
        sync_dir(store)
        if stage.parent != store:
            sync_dir(stage.parent)
        for path, member in aliases.items():
            target = os.path.relpath(pointer / member, path.parent)
            if path.is_symlink() and os.readlink(path) == target:
                continue
            if path.is_symlink():
                raise ValueError("unexpected publication symlink")
            legacy = None
            if path.exists():
                if not path.is_file() and not path.is_dir():
                    raise ValueError("unexpected publication destination")
                legacy = store / ("legacy-" + uuid.uuid4().hex + "-" + path.name)
                if path.is_dir():
                    # The link is swapped with the legacy directory after
                    # current points to a complete generation.
                    installed.append((path, target, legacy, True))
                    continue
                os.link(path, legacy)
                sync_dir(store)
            installed.append((path, target, legacy, False))

        pending.symlink_to(name)
        os.replace(pending, pointer)
        switched = True
        for path, target, legacy, directory in installed:
            link = legacy if directory else store / (".alias-" + uuid.uuid4().hex)
            link.symlink_to(target)
            # Relative paths are interpreted at the destination after swap.
            try:
                if directory:
                    exchange(link, path)
                else:
                    os.replace(link, path)
            finally:
                if link.is_symlink():
                    link.unlink()
            sync_dir(path.parent)
        sync_dir(store)
    except (OSError, ValueError) as error:
        if switched:
            raise PublicationError("generation pointer switched; publication durability or compatibility "
                                   "links are unconfirmed", 2) from error
        if result.exists():
            shutil.rmtree(result)
        raise
    finally:
        pending.unlink(missing_ok=True)
    try:
        (result / ".published").touch(exist_ok=False)
        sync_dir(result)
    except OSError as error:
        (result / ".published").unlink(missing_ok=True)
        raise PublicationError("generation synchronized; could not record successful publication", 3) from error

    obsolete = {previous}
    if selected is not None and selected != old:
        obsolete.add(selected.name)
    for prior in obsolete - {""}:
        try:
            shutil.rmtree(generation(store, prior))
            sync_dir(store)
        except (OSError, ValueError) as error:
            raise PublicationError("generation published and synchronized; previous-generation cleanup failed", 3) from error
    return result


def tool_version(*argv):
    result = subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
    if result.returncode:
        return None
    lines = result.stdout.decode(errors="replace").splitlines()
    for line in lines[:4]:
        version = re.search(r"\b\d+\.\d+(?:\.\d+){0,2}(?:[-+][A-Za-z0-9.]+)?\b", line)
        if version:
            return version.group()
        version = re.fullmatch(r"(?:genimage\s+)?(\d+)", line.strip())
        if version:
            return version[1]
    return None


def git_observation(directory):
    command = ["git", "--no-optional-locks", "-c", f"safe.directory={directory}", "-C", directory]
    try:
        revision = subprocess.check_output(command + ["rev-parse", "HEAD"], text=True).strip()
        dirty = subprocess.check_output(command + ["status", "--porcelain", "--untracked-files=all"])
    except subprocess.CalledProcessError:
        return {"revision": None, "dirty": None}
    return {"revision": revision, "dirty": bool(dirty)}


def inventory(root, paths):
    return {str(path): digest(root / path) for path in sorted(paths)}


def kernel_inputs():
    return inventory(REPO, [
        "scripts/build-brick-kernel.sh", "docker/brick-kernel/Dockerfile",
        str((BOARD / "dts/sun50iw10p1-trimui-brick.dts").relative_to(REPO)),
        *(str(path.relative_to(REPO)) for path in sorted((BOARD / "linux/patches").glob("*.patch"))),
    ])


MONOREPO_COMPONENTS = {"plastron": "firmware", "launcher": "frontend", "diatom": "emulator"}


def monorepo_observations(root, mounts):
    """Observe one checkout, recording each mounted component's exact tree."""
    for name, component in MONOREPO_COMPONENTS.items():
        if not (root / component).samefile(mounts[name]):
            raise ValueError(f"monorepo mount mismatch: {name}")
    observation = git_observation(root)
    if not observation["revision"]:
        raise ValueError("cannot observe canonical Brickby checkout")
    command = ["git", "--no-optional-locks", "-c", f"safe.directory={root}", "-C", root]
    components = {**MONOREPO_COMPONENTS, "mgba": "cores/mgba"}
    return {name: {**observation, "component": component,
                   "tree": subprocess.check_output(command + ["rev-parse", observation["revision"] + ":" + component],
                                                   text=True).strip()}
            for name, component in components.items()}


def build_inputs(release):
    roots = {"plastron": REPO, "launcher": Path("/tortos"), "diatom": Path("/diatom")}
    monorepo = os.environ.get("BRICKBY_MONOREPO")
    if monorepo:
        sources = monorepo_observations(Path(monorepo), roots)
    else:
        sources = {name: git_observation(path) for name, path in roots.items()}
    if release and monorepo:
        raise ValueError("canonical release packaging is not yet qualified; use development image builds")
    if release and any(source["revision"] is None or source["dirty"] for source in sources.values()):
        raise ValueError("Brick release requires clean committed source checkouts")
    vendor = Path("/tortos-vendor")
    cores = [path.relative_to(vendor) for path in (vendor / "cores").glob("*.so")]
    overlay = Path("pico8-overlay.so")
    if (vendor / overlay).is_file():
        cores.append(overlay)
    xz = [path.relative_to(vendor) for path in (vendor / "xz-embedded").rglob("*")
          if path.is_file() and path.suffix in (".c", ".h")]
    # The consolidated native tree no longer consumes xz-embedded. Keep the
    # historical standalone inventory contract for standalone builds.
    if release and (not cores or (not monorepo and not xz)):
        raise ValueError("missing Brick release vendor inputs")
    external = {"vendor": inventory(vendor, cores + xz)}
    for package, mount in (("pvr-ge8300", "brick-gpu"), ("xr829-firmware", "brick-xr829")):
        checks = REPO / "buildroot/package" / package / "files.sha256"
        names = [line.split()[1] for line in checks.read_text().splitlines()]
        root = Path("/") / mount
        if package == "pvr-ge8300":
            names += [str(path.relative_to(root)) for path in (root / "include").rglob("*.h")]
        external[mount] = inventory(root, names)
    return {"checkout_observations": sources, "observed_external_inputs": external}


def kernel_provenance(path, installed, receipt, boot, release):
    actual = inventory(path, ("Image", "brick.dtb", *MODULES))
    modules_match = all(actual[name] == installed.get(name) for name in MODULES)
    boot_matches = all(actual[name] == boot[name] for name in ("Image", "brick.dtb"))
    record = json_read(receipt) if receipt.exists() else None
    attested = bool(record and record.get("outputs") == actual)
    if release and (not modules_match or not boot_matches or not attested
                    or record.get("inputs") != kernel_inputs()):
        raise ValueError("Brick release requires matching kernel receipt, current inputs and installed modules")
    return {"receipt": record if attested else None, "receipt_matches_selected_outputs": attested,
            "installed_modules_match_selected_outputs": modules_match,
            "boot_matches_selected_outputs": boot_matches, "selected_outputs": actual,
            "installed_modules": installed}


def archive_checkout(source, destination, commit):
    destination.mkdir()
    command = ["git", "-c", f"safe.directory={source}", "-C", source, "archive", commit]
    with subprocess.Popen(command, stdout=subprocess.PIPE) as archive:
        try:
            subprocess.run(["tar", "-x", "-C", destination], stdin=archive.stdout, check=True)
        finally:
            archive.stdout.close()
        if archive.wait():
            raise ValueError("could not snapshot committed release sources")


def release_snapshot(run, inputs):
    snapshot = run / "release-inputs"
    snapshot.mkdir()
    for name, mount, source in (("plastron", "plastron", REPO), ("launcher", "tortos", Path("/tortos")),
                                ("diatom", "diatom", Path("/diatom"))):
        observation = inputs["checkout_observations"][name]
        if "component" in observation:
            source = Path(os.environ["BRICKBY_MONOREPO"])
            treeish = observation["revision"] + ":" + observation["component"]
        else:
            treeish = observation["revision"]
        archive_checkout(source, snapshot / mount, treeish)
    for name, files in inputs["observed_external_inputs"].items():
        mount = Path("/tortos-vendor" if name == "vendor" else "/" + name)
        copy_verified_inputs(mount, snapshot / name, files)


def copy_verified_inputs(source, snapshot, files):
    for path, expected in files.items():
        destination = snapshot / path
        destination.parent.mkdir(parents=True, exist_ok=True)
        with destination.open("xb") as stream:
            if digest(source / path, stream) != expected:
                raise ValueError("vendor input changed during release snapshot")


def capture(args):
    release = args.mode == "release"
    args.run.mkdir(exist_ok=True)
    inputs = build_inputs(release)
    if release:
        release_snapshot(args.run, inputs)
    json_write(args.run / "inputs.json", {"schema": SCHEMA, "mode": args.mode, **inputs})


def finish(args):
    initial = json_read(args.run / "inputs.json")
    release = initial["mode"] == "release"
    final = build_inputs(release)
    changed = any(initial[key] != value for key, value in final.items())
    if release and changed:
        raise ValueError("Brick release inputs changed during the build")
    if release:
        snapshot = args.run / "release-inputs"
        for name, files in initial["observed_external_inputs"].items():
            if inventory(snapshot / name, files) != files:
                raise ValueError("consumed Brick release vendor snapshot changed during the build")
    candidate = args.run / "verified"
    verified = json_read(candidate / "verified.json")
    if verified["invocation"] != args.run.name:
        raise ValueError("verified candidate is from a different invocation")
    image = digest(candidate / "sdcard.img")
    if verified["image"] != image:
        raise ValueError("verified candidate changed before build completion")
    kernel = Path(os.environ.get("BRICK_KERNEL_IMAGES", "/work/brick-kernel/images")).resolve(strict=True)
    receipt = kernel / "receipt.json"
    kernel_info = kernel_provenance(kernel, verified["modules"], receipt, verified["inputs"], release)
    manifest = {**initial, "invocation": args.run.name, "build_succeeded": True,
                "checkout_role": "observed build inputs; incremental binary origins are unverified"
                if not release else "clean committed sources used by a fresh Buildroot output",
                "observations_changed": changed, "image": image, "verified": verified,
                "kernel": kernel_info, "buildroot_version": args.version,
                "buildroot_archive": digest(args.archive) if args.archive.is_file() else None,
                "buildroot_config": digest(args.output / ".config"),
                "target_compiler": [tool_version(path, "-dumpfullversion") for path in
                                    sorted((args.output / "host/bin").glob("aarch64-*-gcc"))]}
    if release:
        manifest["consumed_vendor_inputs"] = manifest.pop("observed_external_inputs")
    copy = args.run / "complete"
    copy.mkdir()
    (candidate / "sdcard.img").rename(copy / "sdcard.img")
    json_write(copy / "manifest.json", manifest)
    images = args.output / "images"
    store = images / ".brick-builds"
    with lock(store / ".lock"):
        generation_path = publish(copy, store, {images / "sdcard.img": "sdcard.img",
                                                images / "manifest.json": "manifest.json"})
        if args.export is not None:
            try:
                export_image(generation_path, args.export, False)
            except PublicationError as error:
                raise PublicationError(f"build published and synchronized; export: {error}",
                                       error.status) from error
            except (OSError, ValueError) as error:
                raise PublicationError(f"build published and synchronized; export failed: {error}", 3) from error


def verify_candidate(args):
    # Run the existing verifier against the private invocation directory.
    args.run.joinpath("verified").mkdir()
    destination = args.run / "verified"
    subprocess.run(["python3", BOARD / "verify-brick-image.py", "publish", args.stage,
                    args.host, destination / "sdcard.img"], check=True)
    inputs = {path.name: digest(path) for path in sorted((args.stage / "input").iterdir())}
    inputs.update({name: digest(args.stage / name) for name in ("boot.cmd",)})
    inputs["rdinit"] = digest(args.stage / "initramfs/rdinit")
    inputs["genimage.cfg"] = digest(BOARD / "genimage.cfg")
    tools = {name: tool_version(args.host / "bin" / name, option)
             for name, option in (("genimage", "--version"), ("mkimage", "-V"),
                                  ("mdir", "-V"), ("lz4", "--version"), ("unsquashfs", "-version"))}
    tools.update({name: tool_version(name, "--version") for name in ("gzip", "cpio", "python3")})
    tools["e2fsck"] = tool_version(args.host / "sbin/e2fsck", "-V")
    modules = json.loads((args.stage / "modules.json").read_bytes())
    json_write(destination / "verified.json", {"schema": SCHEMA, "invocation": args.run.name,
               "inputs": inputs, "modules": modules,
               "image": digest(destination / "sdcard.img"), "tools": tools})


def stage_copy(source, stage, files):
    image = None
    for name in files:
        src = source / name
        if src.is_symlink() or not src.is_file():
            raise ValueError("missing regular export input")
        with (stage / name).open("xb") as out:
            info = digest(src, out)
        if name == "sdcard.img":
            image = info
    if image is not None:
        manifest = json_read(stage / "manifest.json")
        if image != manifest["image"] or manifest.get("build_succeeded") is not True:
            raise ValueError("export image does not match a completed build manifest")


def export_image(source, destination, previous):
    manifest = json_read(source / "manifest.json")
    if manifest.get("build_succeeded") is not True:
        raise ValueError("image build did not complete")
    stem = "brick-previous" if previous else "brick-sdcard"
    store = destination / ("." + stem + "-builds")
    with lock(store / ".lock"), tempfile.TemporaryDirectory(prefix=".stage-", dir=store) as directory:
        stage = Path(directory)
        stage_copy(source, stage, IMAGE_FILES)
        generation_path = publish(stage, store, {destination / (stem + ".img"): "sdcard.img",
                                                  destination / (stem + ".manifest.json"): "manifest.json"})
    if previous:
        print(f"Exported earlier Brick build {manifest['invocation']} {manifest['image']['sha256']}")
    else:
        print(f"Exported current Brick build {manifest['invocation']} {generation_path.name}")


def export_previous(args):
    store = args.images / ".brick-builds"
    with lock(store / ".lock", fcntl.LOCK_SH):
        selected = successful_generation(store, current(store))
        if selected is None:
            raise ValueError("no successful Brick build to export")
        if args.generation == "previous":
            selected = generation(store, (selected / ".previous").read_text().strip())
        export_image(selected, args.destination, True)


def kernel_capture(args):
    json_write(args.stage / "input-check.json", {"schema": SCHEMA, "inputs": kernel_inputs(),
                                                 "source_archive": digest(args.archive)})


def kernel_publish(args):
    initial = json_read(args.stage / "input-check.json")
    if initial["inputs"] != kernel_inputs() or initial["source_archive"] != digest(args.archive):
        raise ValueError("kernel inputs changed during the build")
    (args.stage / "input-check.json").unlink()
    store = args.destination.parent / ".kernel-builds"
    json_write(args.stage / "receipt.json", {**initial, "config": digest(args.config),
               "outputs": inventory(args.stage, ("Image", "brick.dtb", *MODULES)),
               "tools": {name: tool_version(name, "--version" if name != "dtc" else "-v")
                         for name in ("aarch64-linux-gnu-gcc", "aarch64-linux-gnu-strip", "dtc")}})
    with lock(store / ".lock"):
        publish(args.stage, store, {args.destination: "."})


def release_manifest(args):
    record = json_read(args.source)
    if record.get("mode") != "release" or record.get("build_succeeded") is not True:
        raise ValueError("Brick release image did not complete")
    record["compressed_image"] = {"name": args.image.name, **digest(args.image)}
    json_write(args.manifest, record)


def release_export(args):
    store = args.destination / ".release-builds"
    files = sorted(path.name for path in args.source.iterdir() if path.name != "SHA256SUMS")
    with lock(store / ".lock"), tempfile.TemporaryDirectory(prefix=".stage-", dir=store) as directory:
        stage = Path(directory)
        stage_copy(args.source, stage, files)
        manifests = sorted(stage.glob("*-brick.manifest.json"))
        if len(manifests) != 1:
            raise ValueError("expected one Brick release manifest")
        manifest = json_read(manifests[0])
        prefix = manifests[0].name.removesuffix("-brick.manifest.json")
        expected = {f"{prefix}-{board}{suffix}" for board in ("brick", "pixel2")
                    for suffix in (".img.xz", "-sources.tar")}
        compressed = f"{prefix}-brick.img.xz"
        if set(files) != expected | {manifests[0].name} or manifest.get("compressed_image") != {
                "name": compressed, **digest(stage / compressed)}:
            raise ValueError("incomplete release or Brick compressed image digest mismatch")
        with (stage / "SHA256SUMS").open("x", encoding="ascii") as checks:
            for name in files:
                if not re.fullmatch(r"[a-zA-Z0-9._+-]+", name):
                    raise ValueError("invalid release artifact name")
                checks.write(f"{digest(stage / name)['sha256']}  {name}\n")
        publish(stage, store, {args.destination / "release": "."})


def run_locked(args):
    with lock(args.path) as fd:
        return subprocess.run(args.command, check=False, pass_fds=(fd,)).returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    for action, function, paths, strings in (
        ("capture", capture, ("run",), ("mode",)),
        ("verify", verify_candidate, ("stage", "host", "run"), ()),
        ("finish", finish, ("run", "output", "archive"), ("version",)),
        ("kernel-inputs", kernel_capture, ("stage", "archive"), ()),
        ("kernel", kernel_publish, ("stage", "destination", "config", "archive"), ()),
        ("release-manifest", release_manifest, ("source", "image", "manifest"), ()),
        ("previous", export_previous, ("images", "destination"), ("generation",)),
        ("release-export", release_export, ("source", "destination"), ()),
        ("locked", run_locked, ("path",), ()),
    ):
        command = commands.add_parser(action)
        command.set_defaults(function=function)
        for field in paths:
            command.add_argument(field, type=Path)
        for field in strings:
            command.add_argument(field)
        if action == "finish":
            command.add_argument("--export", type=Path)
        if action == "locked":
            command.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if args.action == "previous" and args.generation not in ("latest", "previous"):
        parser.error("generation must be latest or previous")
    try:
        return args.function(args)
    except PublicationError as error:
        parser.exit(error.status, f"Brick artifacts: {error}\n")
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"Brick artifacts: {error}\n")


if __name__ == "__main__":
    raise SystemExit(main())
