"""Fetch the official Intel Embree 4.5.0 Windows x64 release for the LEWD EMBREE raycast branch.

Downloads embree-4.5.0.x64.windows.zip from the RenderKit/embree GitHub release, checks its sha256 against the
pinned value BEFORE unpacking, then unpacks it to <dest>/4.5.0 (default dest: H:/ai_modding/engine/thirdparty/embree).
The xrEngine post-build step copies bin/embree4.dll, tbb12.dll, tbbmalloc.dll from there next to the exe; the
headers the code compiles against are already in src/3rd party/embree4/include.

Usage:  python tools/fetch_embree.py [--dest DIR] [--force]
"""
import argparse
import hashlib
import os
import shutil
import sys
import tempfile
import urllib.request
import zipfile

VERSION = "4.5.0"
URL = ("https://github.com/RenderKit/embree/releases/download/v%s/embree-%s.x64.windows.zip"
       % (VERSION, VERSION))
SHA256 = "06771c1463008e2fac2c9ae165902de302946f70b1b0fd21f91c55a4c88683f6"
DEFAULT_DEST = r"H:\ai_modding\engine\thirdparty\embree"


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def safe_extract(zf, target):
    """Unpack without letting any member escape the target folder."""
    root = os.path.realpath(target)
    for member in zf.infolist():
        out = os.path.realpath(os.path.join(root, member.filename))
        if out != root and not out.startswith(root + os.sep):
            raise RuntimeError("zip member escapes the target folder: %s" % member.filename)
    zf.extractall(root)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--dest", default=DEFAULT_DEST, help="parent folder (default %(default)s)")
    ap.add_argument("--force", action="store_true", help="re-download and re-unpack even if present")
    args = ap.parse_args()

    dl_dir = os.path.join(args.dest, "dl_" + VERSION)
    out_dir = os.path.join(args.dest, VERSION)
    zip_path = os.path.join(dl_dir, "embree-%s.x64.windows.zip" % VERSION)

    if os.path.isfile(os.path.join(out_dir, "bin", "embree4.dll")) and not args.force:
        print("already unpacked: %s (use --force to redo)" % out_dir)
        return 0

    os.makedirs(dl_dir, exist_ok=True)
    if args.force or not os.path.isfile(zip_path):
        print("downloading %s" % URL)
        fd, tmp = tempfile.mkstemp(dir=dl_dir, suffix=".part")
        os.close(fd)
        req = urllib.request.Request(URL, headers={"User-Agent": "fetch_embree"})
        with urllib.request.urlopen(req) as r, open(tmp, "wb") as f:
            shutil.copyfileobj(r, f)
        os.replace(tmp, zip_path)

    got = sha256_of(zip_path)
    if got != SHA256:
        print("sha256 MISMATCH for %s\n  expected %s\n  got      %s" % (zip_path, SHA256, got))
        print("not unpacking. Delete the zip and retry, or check the release page.")
        return 1
    print("sha256 ok")

    if os.path.isdir(out_dir):
        shutil.rmtree(out_dir)
    os.makedirs(out_dir)
    with zipfile.ZipFile(zip_path) as zf:
        safe_extract(zf, out_dir)

    for f in ("bin/embree4.dll", "bin/tbb12.dll", "bin/tbbmalloc.dll", "include/embree4/rtcore.h"):
        if not os.path.isfile(os.path.join(out_dir, f)):
            print("WARNING: expected file missing after unpack: %s" % f)
    print("unpacked to %s" % out_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
