#!/usr/bin/env python3
"""Make HDRx.app self-contained: copy the non-system libraries it uses into
Contents/Frameworks, point every reference at the copies, drop search paths
that lead outside the bundle, and sign the result (ad hoc).

    bundle_dylibs.py HDRx.app [--also LIB ...]   bundle, rewrite, sign
    bundle_dylibs.py HDRx.app --check-only       report what the bundle loads

The check also compares the oldest macOS each file runs on with the app's
LSMinimumSystemVersion: a library built for a newer macOS than the app claims
would stop the app at launch there.

The Mach-O load commands are read here in Python; the changes are made with
install_name_tool and codesign (override with $INSTALL_NAME_TOOL, $CODESIGN).
Works with the Python 3.9 that comes with the Xcode command line tools.
"""

import argparse
import os
import plistlib
import shutil
import stat
import struct
import subprocess
import sys

LC_REQ_DYLD = 0x80000000
LC_LOAD_DYLIB = 0xC
LC_ID_DYLIB = 0xD
LC_LOAD_WEAK_DYLIB = 0x18 | LC_REQ_DYLD
LC_RPATH = 0x1C | LC_REQ_DYLD
LC_REEXPORT_DYLIB = 0x1F | LC_REQ_DYLD
LC_LAZY_LOAD_DYLIB = 0x20
LC_LOAD_UPWARD_DYLIB = 0x23 | LC_REQ_DYLD
LC_VERSION_MIN_MACOSX = 0x24
LC_BUILD_VERSION = 0x32
PLATFORM_MACOS = 1
DEP_CMDS = (LC_LOAD_DYLIB, LC_LOAD_WEAK_DYLIB, LC_REEXPORT_DYLIB, LC_LAZY_LOAD_DYLIB, LC_LOAD_UPWARD_DYLIB)

MH_MAGIC, MH_MAGIC_64 = 0xFEEDFACE, 0xFEEDFACF
FAT_MAGIC, FAT_MAGIC_64 = 0xCAFEBABE, 0xCAFEBABF

FRAMEWORKS_REF = "@executable_path/../Frameworks/"
SYSTEM_PREFIXES = ("/usr/lib/", "/System/", "/Library/Apple/")


class MachO:
    """The parts of a Mach-O file (thin or universal) that matter here."""

    def __init__(self, path):
        self.path = path
        self.id = None
        self.deps = []      # install names, in load order, without duplicates
        self.rpaths = []    # LC_RPATH entries, duplicates kept (each needs its own delete)
        self.filetype = None
        self.minos = None   # the oldest macOS it runs on, (major, minor, patch); the newest of all slices
        with open(path, "rb") as f:
            data = f.read()
        magic = struct.unpack(">I", data[:4])[0]
        if magic in (FAT_MAGIC, FAT_MAGIC_64):
            n = struct.unpack(">I", data[4:8])[0]
            off = 8
            slices = []
            for _ in range(n):
                if magic == FAT_MAGIC:
                    _, _, o, size, _ = struct.unpack(">iiIII", data[off:off + 20])
                    off += 20
                else:
                    _, _, o, size, _, _ = struct.unpack(">iiQQII", data[off:off + 32])
                    off += 32
                slices.append(data[o:o + size])
            # install_name_tool edits every slice at once: take the id and rpaths from the
            # first slice and the dependencies of all of them
            for i, s in enumerate(slices):
                rpaths, ident = self.rpaths, self.id
                self.rpaths = []
                self._parse_thin(s)
                if i > 0:
                    self.rpaths, self.id = rpaths, ident
        else:
            self._parse_thin(data)

    def _parse_thin(self, d):
        m = struct.unpack("<I", d[:4])[0]
        if m == MH_MAGIC_64:
            hdr = 32
        elif m == MH_MAGIC:
            hdr = 28
        else:
            raise ValueError("%s: not a Mach-O file" % self.path)
        _, _, _, filetype, ncmds, _, _ = struct.unpack("<IiiIIII", d[:28])
        self.filetype = filetype
        off = hdr
        for _ in range(ncmds):
            cmd, size = struct.unpack("<II", d[off:off + 8])
            if cmd in DEP_CMDS or cmd == LC_ID_DYLIB or cmd == LC_RPATH:
                str_off = struct.unpack("<I", d[off + 8:off + 12])[0]
                raw = d[off + str_off:off + size]
                s = raw.split(b"\0", 1)[0].decode("utf-8", "replace")
                if cmd == LC_ID_DYLIB:
                    self.id = s
                elif cmd == LC_RPATH:
                    self.rpaths.append(s)
                elif s not in self.deps:
                    self.deps.append(s)
            elif cmd == LC_BUILD_VERSION:
                platform, minos = struct.unpack("<II", d[off + 8:off + 16])
                if platform == PLATFORM_MACOS:
                    self._needs(minos)
            elif cmd == LC_VERSION_MIN_MACOSX:
                self._needs(struct.unpack("<I", d[off + 8:off + 12])[0])
            off += size

    def _needs(self, packed):
        v = (packed >> 16, (packed >> 8) & 0xFF, packed & 0xFF)
        if self.minos is None or v > self.minos:
            self.minos = v


def version_str(v):
    return "%d.%d" % v[:2] if v[2] == 0 else "%d.%d.%d" % v


def parse_version(s):
    try:
        parts = [int(p) for p in str(s).strip().split(".")[:3]]
    except ValueError:
        return None
    return tuple(parts + [0] * (3 - len(parts))) if parts else None


def is_macho(path):
    try:
        with open(path, "rb") as f:
            head = f.read(4)
    except OSError:
        return False
    if len(head) < 4:
        return False
    return struct.unpack("<I", head)[0] in (MH_MAGIC, MH_MAGIC_64) or \
        struct.unpack(">I", head)[0] in (FAT_MAGIC, FAT_MAGIC_64)


def is_system(name):
    return name.startswith(SYSTEM_PREFIXES)


def tool(env, default):
    return os.environ.get(env) or default


def run(cmd, quiet=False):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
    out = r.stdout.strip()
    # install_name_tool warns that it invalidates signatures; everything is signed again at the end
    lines = [l for l in out.splitlines() if "invalidate the code signature" not in l]
    if r.returncode != 0:
        sys.exit("bundle_dylibs: %s failed:\n%s" % (" ".join(cmd), "\n".join(lines)))
    if lines and not quiet:
        print("\n".join("    " + l for l in lines))


def expand(path, loader_dir, exec_dir):
    if path.startswith("@loader_path/"):
        return os.path.normpath(os.path.join(loader_dir, path[len("@loader_path/"):]))
    if path.startswith("@executable_path/"):
        return os.path.normpath(os.path.join(exec_dir, path[len("@executable_path/"):]))
    return path


def resolve(name, loader_path, rpath_chain, exec_dir):
    """Where dyld would find `name` when it is loaded by the file at loader_path.
    loader_path is the library's original location, so its relative paths still work."""
    loader_dir = os.path.dirname(loader_path)
    candidates = []
    if name.startswith("@rpath/"):
        rest = name[len("@rpath/"):]
        for (rp, rp_loader_dir) in rpath_chain:
            candidates.append(os.path.join(expand(rp, rp_loader_dir, exec_dir), rest))
    else:
        candidates.append(expand(name, loader_dir, exec_dir))
    for c in candidates:
        if os.path.isfile(c):
            return c
    return None


class Bundler:
    def __init__(self, app, verbose=False):
        self.app = os.path.abspath(app.rstrip("/"))
        self.macos = os.path.join(self.app, "Contents", "MacOS")
        self.fw = os.path.join(self.app, "Contents", "Frameworks")
        self.verbose = verbose
        self.int = tool("INSTALL_NAME_TOOL", "install_name_tool")
        self.codesign = tool("CODESIGN", "codesign")
        # bundle name -> original path it was copied from
        self.copied = {}
        # file in the bundle -> {old reference: new reference}
        self.changes = {}
        self.problems = []

    def executables(self):
        out = []
        for n in sorted(os.listdir(self.macos)):
            p = os.path.join(self.macos, n)
            if os.path.isfile(p) and not os.path.islink(p) and is_macho(p):
                out.append(p)
        return out

    def main_executable(self):
        plist = os.path.join(self.app, "Contents", "Info.plist")
        name = None
        if os.path.exists(plist):
            import plistlib
            with open(plist, "rb") as f:
                try:
                    name = plistlib.load(f).get("CFBundleExecutable")
                except Exception:
                    name = None
        if not name:
            name = os.path.splitext(os.path.basename(self.app))[0]
        return os.path.join(self.macos, name)

    def copy_in(self, src, name):
        """Copy a library into Contents/Frameworks under `name` (once)."""
        dst = os.path.join(self.fw, name)
        if name in self.copied:
            if os.path.realpath(self.copied[name]) != os.path.realpath(src):
                sys.exit("bundle_dylibs: two different libraries are both called %s:\n  %s\n  %s"
                         % (name, self.copied[name], src))
            return dst, False
        os.makedirs(self.fw, exist_ok=True)
        if os.path.lexists(dst):
            os.remove(dst)
        shutil.copy2(os.path.realpath(src), dst)
        os.chmod(dst, os.stat(dst).st_mode | stat.S_IWUSR)
        self.copied[name] = src
        print("  + Frameworks/%s  (from %s)" % (name, src))
        return dst, True

    def walk(self, bundle_file, original_path, exec_dir, parent_rpaths):
        """Bundle what bundle_file needs. original_path is where the file came from:
        @loader_path and the file's own rpaths are resolved against it."""
        m = MachO(bundle_file)
        orig_dir = os.path.dirname(original_path)
        chain = [(rp, orig_dir) for rp in m.rpaths] + parent_rpaths
        ch = self.changes.setdefault(bundle_file, {})
        for dep in m.deps:
            if is_system(dep):
                continue
            if dep.startswith(FRAMEWORKS_REF) and os.path.exists(os.path.join(self.fw, dep[len(FRAMEWORKS_REF):])):
                continue   # already bundled by an earlier run
            src = resolve(dep, original_path, chain, exec_dir)
            if src is None:
                self.problems.append("%s needs %s, which was not found" % (os.path.relpath(bundle_file, self.app), dep))
                continue
            name = os.path.basename(dep)
            dst, new = self.copy_in(src, name)
            ch[dep] = FRAMEWORKS_REF + name
            if new:
                # dyld resolves @loader_path from the library's real location (Homebrew's
                # opt/ and lib/ paths are symlinks into the Cellar)
                self.walk(dst, os.path.realpath(src), exec_dir, chain)

    def bundle(self, also):
        if not os.path.isdir(self.macos):
            sys.exit("bundle_dylibs: %s is not an app bundle" % self.app)
        exes = self.executables()
        main = self.main_executable()
        if main not in exes:
            sys.exit("bundle_dylibs: main executable %s not found" % main)
        exec_dir = os.path.dirname(main)
        print("Bundling libraries into %s" % os.path.relpath(self.fw, os.path.dirname(self.app)))
        for exe in exes:
            self.walk(exe, exe, exec_dir, [])
        for lib in also:
            # copied under the name given: sdl2-compat looks for libSDL3.dylib by that exact name
            if not os.path.isfile(lib):
                sys.exit("bundle_dylibs: --also %s: no such file" % lib)
            name = os.path.basename(lib)
            real = os.path.realpath(lib)
            dst, new = self.copy_in(lib, name)
            if new:
                self.walk(dst, real, exec_dir, [])
            # and under its real file name too (libSDL3.0.dylib), as a link, for a loader that asks for that
            real_name = os.path.basename(real)
            link = os.path.join(self.fw, real_name)
            if real_name != name and real_name not in self.copied and not os.path.lexists(link):
                os.symlink(name, link)
                print("  + Frameworks/%s -> %s" % (real_name, name))
        if self.problems:
            sys.exit("bundle_dylibs: missing libraries:\n  " + "\n  ".join(self.problems))
        self.rewrite()
        self.sign(exes, main)

    def rewrite(self):
        print("Rewriting library references")
        for f in sorted(set(list(self.changes) + [os.path.join(self.fw, n) for n in self.copied])):
            m = MachO(f)
            args = []
            in_fw = os.path.dirname(f) == self.fw
            if in_fw and m.id is not None:
                new_id = FRAMEWORKS_REF + os.path.basename(f)
                if m.id != new_id:
                    args += ["-id", new_id]
            for old, new in sorted(self.changes.get(f, {}).items()):
                if old != new and old in m.deps:
                    args += ["-change", old, new]
            # a path can be listed twice; each -delete_rpath removes one, so go round until none is left
            for _ in range(8):
                outside = []
                for rp in m.rpaths:
                    if not self.rpath_inside(rp, f) and rp not in outside:
                        outside.append(rp)
                for rp in outside:
                    args += ["-delete_rpath", rp]
                if not args:
                    break
                if self.verbose:
                    print("  %s: %s" % (os.path.relpath(f, self.app), " ".join(args)))
                run([self.int] + args + [f])
                if not outside:
                    break
                m = MachO(f)
                args = []

    def rpath_inside(self, rp, f):
        """Keep system rpaths (/usr/lib/swift) and ones that stay inside the bundle."""
        if is_system(rp):
            return True
        if rp.startswith("@executable_path/"):
            p = expand(rp, None, self.macos)
        elif rp.startswith("@loader_path/"):
            p = expand(rp, os.path.dirname(f), self.macos)
        else:
            return False
        p = os.path.normpath(p)
        return p == self.app or p.startswith(self.app + os.sep)

    def sign(self, exes, main):
        if self.codesign in ("", "none", "true", ":"):
            print("Signing skipped (CODESIGN=%s)" % self.codesign)
            return
        print("Signing (ad hoc)")
        for n in sorted(self.copied):
            run([self.codesign, "--force", "--sign", "-", "--timestamp=none", os.path.join(self.fw, n)], quiet=True)
        plist_id = "org.n8hm.hdrx"
        for exe in exes:
            if exe != main:
                run([self.codesign, "--force", "--sign", "-", "--timestamp=none",
                     "--identifier", plist_id + "." + os.path.basename(exe), exe], quiet=True)
        run([self.codesign, "--force", "--sign", "-", "--timestamp=none", self.app], quiet=True)
        run([self.codesign, "--verify", "--deep", "--strict", self.app], quiet=True)

    def min_macos(self):
        """The app's LSMinimumSystemVersion, or None."""
        plist = os.path.join(self.app, "Contents", "Info.plist")
        if not os.path.isfile(plist):
            return None
        with open(plist, "rb") as f:
            return parse_version(plistlib.load(f).get("LSMinimumSystemVersion", ""))

    def check(self):
        """Every file in the bundle must load only system libraries or bundled copies,
        and run on the macOS that the app's Info.plist names."""
        bad = []
        files = self.executables()
        if os.path.isdir(self.fw):
            files += [os.path.join(self.fw, n) for n in sorted(os.listdir(self.fw))
                      if not os.path.islink(os.path.join(self.fw, n)) and is_macho(os.path.join(self.fw, n))]
        names = set(os.listdir(self.fw)) if os.path.isdir(self.fw) else set()
        claimed = self.min_macos()
        newest = None
        print("%-46s %-6s %s" % ("file", "macOS", "loads"))
        for f in files:
            m = MachO(f)
            rel = os.path.relpath(f, self.app)
            if m.minos is not None:
                newest = m.minos if newest is None else max(newest, m.minos)
                if claimed is not None and m.minos > claimed:
                    bad.append("%s needs macOS %s, but the app's Info.plist says it runs on %s"
                               % (rel, version_str(m.minos), version_str(claimed)))
            ok = []
            for d in m.deps:
                if is_system(d):
                    continue
                if d.startswith(FRAMEWORKS_REF) and d[len(FRAMEWORKS_REF):] in names:
                    ok.append(d[len(FRAMEWORKS_REF):])
                    continue
                if d.startswith("@loader_path/") and os.path.isfile(expand(d, os.path.dirname(f), self.macos)):
                    ok.append(d)
                    continue
                bad.append("%s loads %s" % (rel, d))
            for rp in m.rpaths:
                if not self.rpath_inside(rp, f):
                    bad.append("%s searches %s" % (rel, rp))
            if m.id is not None and os.path.dirname(f) == self.fw and not m.id.startswith(FRAMEWORKS_REF):
                bad.append("%s has the install name %s" % (rel, m.id))
            print("%-46s %-6s %s" % (rel, version_str(m.minos) if m.minos else "?",
                                     ", ".join(ok) if ok else "(system libraries only)"))
        # dlopen()ed, so no load command says so: sdl2-compat needs SDL3 next to it
        if "libSDL2-2.0.0.dylib" in names and "libSDL3.dylib" not in names:
            with open(os.path.join(self.fw, "libSDL2-2.0.0.dylib"), "rb") as f:
                if b"libSDL3" in f.read():
                    bad.append("Frameworks has sdl2-compat (libSDL2-2.0.0.dylib) but not libSDL3.dylib, "
                               "which it loads at run time (bundle it with --also)")
        if newest is not None:
            print("\nThe newest macOS any file needs: %s. Info.plist: %s."
                  % (version_str(newest), version_str(claimed) if claimed else "no LSMinimumSystemVersion"))
        if bad:
            print("\nProblems:\n  " + "\n  ".join(bad))
            return 1
        print("\nThe bundle is self-contained.")
        return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("app", help="path to HDRx.app")
    ap.add_argument("--also", action="append", default=[], metavar="LIB",
                    help="also bundle this library (one that is loaded with dlopen), under its own file name")
    ap.add_argument("--check-only", action="store_true", help="only report; change nothing")
    ap.add_argument("-v", "--verbose", action="store_true")
    a = ap.parse_args()
    b = Bundler(a.app, a.verbose)
    if a.check_only:
        return b.check()
    b.bundle(a.also)
    return b.check()


if __name__ == "__main__":
    sys.exit(main())
