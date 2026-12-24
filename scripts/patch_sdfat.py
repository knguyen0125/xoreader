"""
PlatformIO post: script: apply CrossPoint's SdFat patches via `git apply`.

The patches in `scripts/sdfat_patches/` make USE_SEPARATE_FAT_CACHE
overridable, invalidate the sector cache after a failed read, write the
FAT cache before the data cache on sync, ignore the reserved bits of a FAT32
entry, find free clusters fast, and give a file other clusters (see the file headers). They target
SdFat 2.3.1 only.

Unlike JPEGDEC, SdFat is a registry dependency of the SDK, so the script
patches only the copy that the current environment actually builds:
  * the target must live under this project's `.pio/libdeps/<env>/`
  * `library.properties` must say version 2.3.1
  * each target file must hash to the reviewed upstream or patched bytes
Any mismatch fails the build instead of compiling an unreviewed cache.
Upgrading SdFat therefore requires re-reviewing the patches and hashes.

The patches are applied to a copy first. Files change only when all results
have the reviewed bytes, and already-patched files are left untouched so
incremental builds do not recompile SdFat.
"""

import hashlib
import os
from pathlib import Path
import subprocess
import tempfile


# Each patch, its file, and the reviewed bytes before and after it. Patches of
# the same file follow each other. A dependency upgrade requires re-review.
PATCHES = (
    ("0001-invalidate-failed-cache-fill.patch", "src/common/FsCache.cpp",
     "ba4f99dd660c7c6a747b20abcf11354379aa689115d1ee1ad1cf9577706a67bb",
     "f46a551f97c674ab00c9c25385af7c370a776725f17e14502fcc357858f583da"),
    ("0002-allow-separate-fat-cache-override.patch", "src/SdFatConfig.h",
     "7889975cad262158e1623c873730210c41c55c2198830d668952b82e588ff7cc",
     "32104db82acc857b70c7fe20740afbffa9f7dee0a7c685c106febfa989fdbe77"),
    ("0003-sync-fat-before-data-cache.patch", "src/FatLib/FatPartition.h",
     "fb91c81beac2779a0d4b08e886a5fefdf8062b8ad422ccec4e178ae4e88b72e5",
     "10d66a5d2424ed9c6919a9dc65305ebd5854170bdeea29f4b7c70f57bee929af"),
    ("0004-ignore-reserved-fat32-bits.patch", "src/FatLib/FatPartition.cpp",
     "36163b3dc4ee985da9a6c6fb99b635fb5b63255d35fa5b3ccc1778db1534c0fe",
     "9ef99560b04347f06f19c00d78bffad133470ddb4c62afe48f447333ec74b155"),
    ("0005-fast-search-for-free-clusters.patch", "src/FatLib/FatPartition.cpp",
     "9ef99560b04347f06f19c00d78bffad133470ddb4c62afe48f447333ec74b155",
     "7bf3f2acf031f95a2df16e3d01a45f3715344e35a5589d9371a505265fcdaa63"),
    ("0005-fast-search-for-free-clusters.patch", "src/FatLib/FatPartition.h",
     "10d66a5d2424ed9c6919a9dc65305ebd5854170bdeea29f4b7c70f57bee929af",
     "3eb1cfcaf1103fe887087056a2fb8a0cb3f416706d775be4f51558d7e01230e6"),
    ("0006-give-a-file-other-clusters.patch", "src/FatLib/FatFile.h",
     "42355cd5bf5dc6e37b13931922e029a7c2a64bc409e7b3e56b632021ee925644",
     "88dc8e4ca9f5aebd6cde750a4a43f0b6c897c3068f94e097bd47f54ab9d9a320"),
    ("0006-give-a-file-other-clusters.patch", "src/FsLib/FsFile.h",
     "4c77e48772c707876f56c48ab71dbfb0b66f4de12375ead237c8d929d7755126",
     "4aaaec84a10cbde8e7c71735e7af185c828d0d80d88e154ca99de47bed013a86"),
)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def is_within(path, root):
    # Path.is_relative_to() needs Python 3.9; the documented minimum is 3.8.
    try:
        path.relative_to(root)
        return True
    except ValueError:
        return False


def apply_patches(project_dir, dependency_dir):
    project = Path(project_dir).resolve()
    dependency = Path(dependency_dir).resolve()
    local_root = project / ".pio" / "libdeps"
    if not is_within(dependency, local_root):
        raise RuntimeError("SdFat must be inside this project's .pio/libdeps")
    properties = dependency / "library.properties"
    targets = [properties] + [dependency / patch[1] for patch in PATCHES]
    for target in targets:
        if not is_within(target.resolve(), dependency) or not target.is_file():
            raise RuntimeError("Missing or escaping SdFat patch target: " + target.name)
    if "version=2.3.1" not in properties.read_text().splitlines():
        raise RuntimeError("SdFat patches require version 2.3.1")

    # Archive dependencies must not discover the enclosing application Git repo.
    process_env = {key: os.environ[key] for key in ("HOME", "PATH", "TMPDIR", "LANG") if key in os.environ}
    process_env.update(GIT_CEILING_DIRECTORIES=str(dependency.parent),
                       GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
    files = list(dict.fromkeys(relative for _, relative, _, _ in PATCHES))
    with tempfile.TemporaryDirectory(dir=str(dependency.parent)) as scratch:
        copy = Path(scratch) / "SdFat"
        for relative in files:
            (copy / relative).parent.mkdir(parents=True, exist_ok=True)
            (copy / relative).write_bytes((dependency / relative).read_bytes())
        applied = []
        for name in dict.fromkeys(patch[0] for patch in PATCHES):
            steps = [patch[1:] for patch in PATCHES if patch[0] == name]
            now = [digest(copy / relative) for relative, _, _ in steps]
            if now == [before for _, before, _ in steps]:
                patch = project / "scripts" / "sdfat_patches" / name
                result = subprocess.run(["git", "apply", str(patch)], cwd=copy, env=process_env,
                                        capture_output=True, text=True)
                if result.returncode:
                    raise RuntimeError("SdFat patch does not apply: " + name + "\n" + result.stderr)
                applied.append(name)
                if [digest(copy / relative) for relative, _, _ in steps] != [after for _, _, after in steps]:
                    raise RuntimeError("Unexpected patched SdFat source: " + name)
            elif not all(is_at_or_after(value, relative, after) for value, (relative, _, after) in zip(now, steps)):
                raise RuntimeError("Unrecognized SdFat source: " + ", ".join(relative for relative, _, _ in steps))
        for relative in files:
            if digest(copy / relative) != digest(dependency / relative):
                (dependency / relative).write_bytes((copy / relative).read_bytes())
        for name in applied:
            print("Applied SdFat patch: " + name)


def is_at_or_after(value, relative, wanted):
    """Whether these bytes are the result of the patch, or of a later one."""
    results = [after for _, path, _, after in PATCHES if path == relative]
    return value in results[results.index(wanted):]


def patch_selected_dependency(env):
    # PioArduino's SDK-only pass clears lib_deps; the later app pass resolves them.
    if env.get("ARDUINO_LIB_COMPILE_FLAG") == "Build":
        return
    # A post: script sees the resolved library builders on the first build too.
    selected = [builder for builder in env.GetLibBuilders()
                if builder.name == "SdFat" and builder.is_dependent]
    if len(selected) != 1:
        raise RuntimeError("Expected exactly one selected SdFat dependency")
    dependency = Path(selected[0].path).resolve()
    environment_root = Path(env.subst("$PROJECT_LIBDEPS_DIR")) / env["PIOENV"]
    if not is_within(dependency, environment_root.resolve()):
        raise RuntimeError("SdFat is outside the selected environment's dependencies")
    apply_patches(env["PROJECT_DIR"], dependency)


if "Import" in globals():
    Import("env")  # noqa: F821 -- supplied by SCons
    patch_selected_dependency(env)  # noqa: F821
