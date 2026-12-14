#!/usr/bin/env python3
"""Round-trip one mounted camera folder through a local FAT USB disk image.

Export creates a verified original tree in a new host directory. Plan and
apply require that same unchanged source folder and an ejected image.
"""
import argparse
import contextlib
import fcntl
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import secrets
import shutil
import stat
import subprocess
import sys
import tempfile


def checked(name):
    path = PurePosixPath(name)
    if not name or not path.parts or path.is_absolute() or str(path) != name or len(name) > 110:
        raise ValueError(f"unsupported relative path {name!r}")
    for part in path.parts:
        if (not re.fullmatch(r"[A-Za-z0-9_()-][A-Za-z0-9_(). -]{0,85}", part)
                or part.endswith((".", " ")) or ".." in part
                or re.fullmatch(r"(?i)(?:con|nul|aux|prn|com\d|lpt\d)(?:\..*)?", part)):
            raise ValueError(f"unsupported FAT name {part!r}")
    return name


def digest(path):
    with path.open("rb") as fp:
        return hashlib.file_digest(fp, "sha256").hexdigest()


def tree(root):
    result = {}

    def visit(folder):
        for item in sorted(folder.iterdir()):
            rel = checked(item.relative_to(root).as_posix())
            mode = item.lstat().st_mode
            if stat.S_ISDIR(mode):
                result[rel] = None
                visit(item)
            elif stat.S_ISREG(mode):
                result[rel] = digest(item)
            else:
                raise ValueError(f"unsupported file or symlink {rel}")

    visit(root)
    if len({key.lower() for key in result}) != len(result):
        raise ValueError("FAT name collision")
    return result


def copy_new(src, dst, expected):
    with src.open("rb") as source, dst.open("xb") as out:
        shutil.copyfileobj(source, out, 1 << 20)
        out.flush()
        os.fsync(out.fileno())
    if digest(dst) != expected:
        raise ValueError(f"copy verification failed at {dst}")


def cmd(*args, stdout=subprocess.PIPE):
    return subprocess.run(args, check=True, stdout=stdout, stdin=subprocess.DEVNULL,
                          env={**os.environ, "LC_ALL": "C"}).stdout


@contextlib.contextmanager
def extracted(image):
    with image.open("rb") as fd, tempfile.TemporaryDirectory(prefix="usb5d4-") as directory:
        if not stat.S_ISREG(os.fstat(fd.fileno()).st_mode) or image.is_symlink():
            raise ValueError("expected a regular image file")
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        cmd("fsck.fat", "-n", image)
        root = Path(directory)
        entries = cmd("mdir", "-a", "-b", "-s", "-i", image, "::/").decode("ascii").splitlines()
        for line in entries:
            if not line.startswith("::/"):
                raise ValueError("unexpected directory listing")
            name = checked(line[3:].removesuffix("/"))
            dest = root / name
            if line.endswith("/"):
                dest.mkdir()
            else:
                with dest.open("xb") as out:
                    cmd("mcopy", "-i", image, line, "-", stdout=out)
        yield root


def export(src, work, mib):
    if not 4 <= mib <= 4095:
        raise ValueError("choose 4 through 4095 MiB")
    if src == work or src in work.parents or work in src.parents:
        raise ValueError("choose a new workspace outside the camera tree")
    baseline = tree(src)
    work.mkdir(mode=0o700)
    archive = work / "original"
    archive.mkdir()
    image = work / "camera.img"
    cmd("mkfs.fat", "-C", "-n", "ML5D4", image, str(mib * 1024))
    for name, expected in baseline.items():
        if expected is None:
            (archive / name).mkdir()
            cmd("mmd", "-i", image, "::/" + name)
        else:
            copy_new(src / name, archive / name, expected)
            cmd("mcopy", "-i", image, archive / name, "::/" + name)
    with extracted(image) as check:
        if tree(check) != baseline or tree(src) != baseline:
            raise ValueError("image or source differed after export")
    with (work / "baseline.json").open("x") as out:
        json.dump({"source": str(src), "tree": baseline}, out, indent=2)
    return {"image": str(image), "entries": len(baseline)}


def reconcile(src, work, apply=False, delete=False):
    saved = json.loads((work / "baseline.json").read_text())
    before = saved["tree"]
    if str(src) != saved["source"] or tree(work / "original") != before:
        raise ValueError("source or original backup mismatch")
    if (work / "apply.json").exists():
        raise ValueError("apply already attempted, inspect results and export a fresh snapshot")
    with extracted(work / "camera.img") as edited:
        after = tree(edited)
        if tree(src) != before:
            raise ValueError("source changed since export, refusing to overwrite")
        if len({n.lower() for n in before.keys() | after.keys()}) != len(before.keys() | after.keys()):
            raise ValueError("case-only renames need a fresh export")
        for n in before.keys() & after.keys():
            if (before[n] is None) != (after[n] is None):
                raise ValueError(f"file/directory replacement unsupported at {n}")
        remove = sorted(before.keys() - after.keys(), reverse=True)
        new = sorted(after.keys() - before.keys())
        changes = sorted(n for n in before.keys() & after.keys() if before[n] != after[n])
        plan = {"create": new, "replace": changes, "delete": remove}
        if not apply:
            return plan
        if remove and not delete:
            raise ValueError("review plan and pass --allow-delete for removals and renames")
        with (work / "apply.json").open("x") as out:
            json.dump(plan, out, indent=2)
            out.flush()
            os.fsync(out.fileno())
        # Full verified original remains on the host. No assumption of atomic
        # camera renames. Complete and check replacements before deletions.
        for n in new:
            if after[n] is None:
                (src / n).mkdir()
            else:
                copy_new(edited / n, src / n, after[n])
        for n in changes:
            target = src / n
            if digest(target) != before[n]:
                raise ValueError(f"concurrent edit at {n}")
            # Keep the original in place until the new contents are verified
            # on the card. FIO may implement rename as copy plus erase.
            stage = target.with_name("U" + secrets.token_hex(3) + ".TMP")
            copy_new(edited / n, stage, after[n])
            if digest(target) != before[n]:
                raise ValueError(f"concurrent edit at {n}, retain {stage}")
            target.unlink()
            try:
                copy_new(stage, target, after[n])
            except Exception as error:
                raise RuntimeError(f"retain {stage} and restore {n} from original") from error
            stage.unlink()
        for n in remove:
            target = src / n
            if before[n] is None:
                target.rmdir()
            else:
                if digest(target) != before[n]:
                    raise ValueError(f"concurrent edit at {n}")
                target.unlink()
        if tree(src) != after:
            raise ValueError("final tree differs, retain the host backup")
        return {**plan, "verified": True}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("operation", choices=["export", "plan", "apply"])
    parser.add_argument("folder", type=Path, help="selected data directory inside the mounted card")
    parser.add_argument("workspace", type=Path, help="local directory, must be new on export")
    parser.add_argument("--mib", type=int, default=256)
    parser.add_argument("--allow-delete", action="store_true")
    args = parser.parse_args()
    src = args.folder.resolve(strict=True)
    work = args.workspace.resolve()
    if not src.is_dir() or src == src.parent or src.name.upper() in ("A", "B", "ML"):
        parser.error("choose a data subfolder, never a volume root or ML")
    if args.operation == "export":
        result = export(src, work, args.mib)
    else:
        result = reconcile(src, work, args.operation == "apply", args.allow_delete)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, RuntimeError, subprocess.CalledProcessError, KeyError) as exc:
        sys.exit(str(exc))
