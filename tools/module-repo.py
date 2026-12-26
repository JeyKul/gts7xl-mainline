#!/usr/bin/env python3
"""Move optional kernel modules out of a modules_install tree into a pacman repo.

Usage: module-repo.py modules <modules_install root> <output dir>
       module-repo.py kernel <modules_install root> <output dir> <boot.img> <install hook>
       module-repo.py add <dir>/gts7xl.db <package.pkg.tar.gz>...
Needs only Python, so it also runs on the CI machine, which has no pacman.
"""
import gzip
import hashlib
import io
import os
import re
import sys
import tarfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
LIST = os.path.join(HERE, "..", "modules-repo", "packages.txt")
REPO = "gts7xl"
ARCH = "aarch64"
PACKAGER = "gts7xl-mainline"
URL = "https://github.com/JeyKul/gts7xl-mainline"


def add(tar, name, data, mode=0o644):
    info = tarfile.TarInfo(name)
    info.size = len(data)
    info.mode = mode
    info.mtime = int(time.time())
    tar.addfile(info, io.BytesIO(data))


def add_dir(tar, name):
    info = tarfile.TarInfo(name)
    info.type = tarfile.DIRTYPE
    info.mode = 0o755
    info.mtime = int(time.time())
    tar.addfile(info)


def packages():
    with open(LIST) as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#"):
                name, desc, files = [p.strip() for p in line.split("|")]
                yield name, desc, files.split()


def version_of(kernel):
    """7.3.0-gts7xl-85 -> 7.3.0.85-1 (CI builds), 7.4.0-rc5-gts7xl-86 -> 7.4.0rc5.86-1
    (release candidates sort before the release in pacman's vercmp),
    7.3.0-gts7xl -> 7.3.0-0 (local builds)"""
    m = re.fullmatch(r"(\d+\.\d+\.\d+)(?:-(rc\d+))?-gts7xl(?:-(\d+))?", kernel)
    if not m:
        sys.exit(f"unexpected kernel release {kernel}")
    base = m[1] + (m[2] or "")
    return f"{base}.{m[3]}-1" if m[3] else f"{base}-0"


def make_pkg(out, name, version, desc, files, install, depends=(), backup=()):
    """files: [(path inside the package, bytes, mode)]. Writes the package, returns its path."""
    size = sum(len(d) for _, d, _ in files)
    lines = [f"pkgname = {name}", f"pkgbase = {name}", f"pkgver = {version}", f"pkgdesc = {desc}",
             f"url = {URL}", f"builddate = {int(time.time())}", f"packager = {PACKAGER}",
             f"size = {size}", f"arch = {ARCH}", "license = GPL-2.0-only"]
    lines += [f"depend = {d}" for d in depends]
    lines += [f"backup = {b}" for b in backup]
    pkg = os.path.join(out, f"{name}-{version}-{ARCH}.pkg.tar.gz")
    with tarfile.open(pkg, "w:gz") as tar:
        add(tar, ".PKGINFO", ("\n".join(lines) + "\n").encode())
        add(tar, ".INSTALL", install.encode())
        made = set()
        for path, data, mode in files:
            parts = os.path.dirname(path).split("/")
            for i in range(1, len(parts) + 1):
                d = "/".join(parts[:i])
                if d not in made:
                    made.add(d)
                    add_dir(tar, d + "/")
            add(tar, path, data, mode)
    return pkg


def build(root, out, kernel, name, desc, files):
    """One optional module package; the files leave the modules_install tree"""
    base = os.path.join("usr/lib/modules", kernel, "kernel")
    version = version_of(kernel)
    blobs = []
    for rel in files:
        path = os.path.join(root, "lib/modules", kernel, "kernel", rel)
        with open(path, "rb") as f:
            blobs.append((os.path.join(base, rel), f.read(), 0o644))
        os.remove(path)
    install = (f"post_install() {{\n  depmod {kernel}\n}}\n"
               f"post_upgrade() {{\n  depmod {kernel}\n}}\n"
               f"post_remove() {{\n  depmod {kernel}\n}}\n")
    # Only loads into the kernel it was built with
    return make_pkg(out, name, version, desc, blobs, install, depends=[f"linux-gts7xl={version}"])


def build_kernel(root, out, boot_img, hook):
    """linux-gts7xl: every module still in the tree plus the boot image; its install hook
    writes the boot partition on the tablet"""
    kernel = os.listdir(os.path.join(root, "lib/modules"))[0]
    files = []
    top = os.path.join(root, "lib/modules", kernel)
    for d, _, names in os.walk(top):
        for n in sorted(names):
            p = os.path.join(d, n)
            if os.path.islink(p):
                continue
            with open(p, "rb") as f:
                files.append(("usr/lib/modules/" + kernel + "/" + os.path.relpath(p, top), f.read(), 0o644))
    with open(boot_img, "rb") as f:
        files.append((f"usr/lib/gts7xl/boot/boot-{kernel}.img", f.read(), 0o644))
    with open(hook) as f:
        install = f.read().replace("@KERNEL@", kernel)
    return make_pkg(out, "linux-gts7xl", version_of(kernel),
                    "Linux for the Galaxy Tab S7+ (SM-T970): kernel, modules and boot image", files, install)


def pkginfo(path):
    with tarfile.open(path) as t:
        info = {}
        for line in t.extractfile(".PKGINFO").read().decode().splitlines():
            k, _, v = line.partition(" = ")
            info.setdefault(k, []).append(v)
    return info


def desc(fn, path, info):
    """The repo database entry of one package"""
    name, ver = info["pkgname"][0], info["pkgver"][0]
    with open(path, "rb") as f:
        blob = f.read()
    d = (f"%FILENAME%\n{fn}\n\n%NAME%\n{name}\n\n%BASE%\n{info.get('pkgbase', [name])[0]}\n\n"
         f"%VERSION%\n{ver}\n\n%DESC%\n{info['pkgdesc'][0]}\n\n%CSIZE%\n{len(blob)}\n\n"
         f"%ISIZE%\n{info['size'][0]}\n\n%SHA256SUM%\n{hashlib.sha256(blob).hexdigest()}\n\n"
         f"%URL%\n{info.get('url', [URL])[0]}\n\n%ARCH%\n{info.get('arch', [ARCH])[0]}\n\n"
         f"%BUILDDATE%\n{info['builddate'][0]}\n\n"
         f"%PACKAGER%\n{info.get('packager', [PACKAGER])[0]}\n\n")
    # makepkg's packages (libfprint-gts7xl, ...) stand in for Arch's: pacman must see that
    for key, field in (("depend", "DEPENDS"), ("optdepend", "OPTDEPENDS"), ("provides", "PROVIDES"),
                       ("conflict", "CONFLICTS"), ("replaces", "REPLACES")):
        if info.get(key):
            d += f"%{field}%\n" + "\n".join(info[key]) + "\n\n"
    return f"{name}-{ver}", d.encode()


def write_entries(out, entries):
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w") as db:
        for key, d in sorted(entries.items()):
            add_dir(db, f"{key}/")
            add(db, f"{key}/desc", d)
            print("in db", key)
    with open(os.path.join(out, REPO + ".db"), "wb") as f:
        f.write(gzip.compress(raw.getvalue()))


def write_db(out):
    """Repo database from every package in out (old versions stay downloadable, newest wins)"""
    newest = {}
    for fn in sorted(os.listdir(out)):
        if not fn.endswith(".pkg.tar.gz"):
            continue
        info = pkginfo(os.path.join(out, fn))
        name, ver = info["pkgname"][0], info["pkgver"][0]
        old = newest.get(name)
        if old is None or vercmp(ver, old[1]) > 0:
            newest[name] = (fn, ver, info)
    write_entries(out, dict(desc(fn, os.path.join(out, fn), info) for fn, _, info in newest.values()))


def add_to_db(db_path, pkgs):
    """Put these packages into an existing database, replacing other versions of them"""
    entries = {}
    with tarfile.open(db_path) as db:
        for m in db.getmembers():
            if m.isfile() and m.name.endswith("/desc"):
                entries[m.name[:-5]] = db.extractfile(m).read()
    for p in pkgs:
        info = pkginfo(p)
        name = info["pkgname"][0]
        for key in [k for k in entries if k.rsplit("-", 2)[0] == name]:
            del entries[key]
        key, d = desc(os.path.basename(p), p, info)
        entries[key] = d
    write_entries(os.path.dirname(os.path.abspath(db_path)), entries)


def vercmp(a, b):
    """Enough of pacman's vercmp for these versions: numeric dotted pkgver, then pkgrel"""
    def key(v):
        ver, _, rel = v.partition("-")
        return [int(x) if x.isdigit() else 0 for x in ver.split(".")], int(rel or 0)
    ka, kb = key(a), key(b)
    return (ka > kb) - (ka < kb)


def kernel_of(root):
    kernels = os.listdir(os.path.join(root, "lib/modules"))
    if len(kernels) != 1:
        sys.exit(f"expected one kernel in {root}, found {kernels}")
    return kernels[0]


def main():
    """modules <modroot> <out>: move optional modules into packages
    kernel <modroot> <out> <boot.img> <hook>: package linux-gts7xl, then write the db
    add <gts7xl.db> <pkg.tar.gz>...: put packages built elsewhere into an existing db
    meta <out> <version> <depends file>: gts7xl-device, which only depends on what the tablet needs"""
    if sys.argv[1:2] == ["add"] and len(sys.argv) > 3:
        add_to_db(sys.argv[2], sys.argv[3:])
        return
    if sys.argv[1:2] == ["meta"] and len(sys.argv) == 5:
        out, version, listing = sys.argv[2:5]
        os.makedirs(out, exist_ok=True)
        with open(listing) as f:
            deps = [l.strip() for l in f if l.strip() and not l.startswith("#")]
        print("packaged", make_pkg(out, "gts7xl-device", version,
                                   "Galaxy Tab S7+ (SM-T970): everything the tablet needs, kept installed and updated",
                                   [], "", depends=deps))
        return
    mode, root, out = sys.argv[1:4]
    os.makedirs(out, exist_ok=True)
    if mode == "modules":
        kernel = kernel_of(root)
        for name, desc, files in packages():
            print("packaged", build(root, out, kernel, name, desc, files))
    elif mode == "kernel":
        kernel_of(root)
        print("packaged", build_kernel(root, out, sys.argv[4], sys.argv[5]))
        write_db(out)
    else:
        sys.exit(main.__doc__)


main()
