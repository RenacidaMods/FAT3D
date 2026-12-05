"""Build a FAT3D release and pack it into a zip for Windows.

Like ROLLER's own Windows download, the zip is the whole program: unzip it
anywhere and start FAT3D-HD.exe; on the first start it asks for the player's
Fatal Racing CD image and copies the game files from it into FATDATA beside
the program. No game files are in the zip.

What goes in:
  FAT3D-HD.exe          the game (named so it can't overwrite the original
                        game's own FAT3D.EXE if unzipped into its folder)
  midi/                 the MIDI instruments, as in ROLLER's download
  hd_textures/gentex/   the five CC0 cloud tiles and their credit (fat3d-release/)
  README-FAT3D.txt      the release notes, as plain text
  README.md, LICENSE.md, FAT3D-changes.md, roller.ico

Usage (from src):
  python tools/package_fat3d.py 0.1 <zig.exe> <output folder>

It writes PROJECTS/ROLLER/build_info.h for the version (a release version
also turns the crash handler off, as in ROLLER's releases), builds into a
temporary folder, and deletes build_info.h again so local builds stay
"local". The release notes are read from fat3d-release/README-FAT3D.txt.
"""
import datetime
import os
import shutil
import subprocess
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
INFO = os.path.join(SRC, "PROJECTS", "ROLLER", "build_info.h")


def git(*args):
    return subprocess.run(["git", *args], cwd=SRC, check=True,
                          capture_output=True, text=True).stdout.strip()


def main(version, zig, out_dir):
    if git("status", "--porcelain", "--untracked-files=no"):
        sys.exit("The source has uncommitted changes: commit them first, so the "
                 "zip matches a commit.")
    if os.path.exists(INFO):
        sys.exit("%s already exists: remove it first." % INFO)
    tag = "fat3d-" + version
    build = os.path.join(out_dir, "build")
    dist = os.path.join(out_dir, "FAT3D-%s" % version)
    for d in (build, dist):
        shutil.rmtree(d, ignore_errors=True)

    with open(INFO, "w", newline="\n") as fh:
        fh.write('#ifndef _ROLLER_BUILD_INFO_H\n#define _ROLLER_BUILD_INFO_H\n'
                 '#define BUILD_VERSION  "%s"\n#define BUILD_GIT_HASH "%s"\n'
                 '#define BUILD_DATE     "%s"\n#define BUILD_TARGET   "x86_64-windows"\n#endif\n'
                 % (tag, git("rev-parse", "HEAD"), datetime.date.today().isoformat()))
    try:
        # A fresh cache: build_info.h is found with __has_include, and a
        # cached build doesn't notice it appear, so the zip would get a
        # "local" build (found 5/12/2026: the exe matched the local one).
        cache = os.path.join(out_dir, "zig-cache")
        shutil.rmtree(cache, ignore_errors=True)
        subprocess.run([zig, "build", "-Doptimize=ReleaseFast", "--prefix", build,
                        "--cache-dir", cache], cwd=SRC, check=True)
        shutil.rmtree(cache, ignore_errors=True)
    finally:
        os.remove(INFO)

    os.makedirs(dist)
    shutil.copy2(os.path.join(build, "bin", "roller.exe"), os.path.join(dist, "FAT3D-HD.exe"))
    shutil.copytree(os.path.join(SRC, "midi"), os.path.join(dist, "midi"),
                    ignore=shutil.ignore_patterns("desktop.ini"))
    shutil.copytree(os.path.join(SRC, "fat3d-release", "hd_textures"), os.path.join(dist, "hd_textures"),
                    ignore=shutil.ignore_patterns("desktop.ini"))
    for name, dst in (("README.md", None), ("LICENSE.md", None), ("FAT3D-changes.md", None),
                      (os.path.join("images", "roller.ico"), "roller.ico"),
                      (os.path.join("fat3d-release", "README-FAT3D.txt"), "README-FAT3D.txt")):
        shutil.copy2(os.path.join(SRC, name), os.path.join(dist, dst or name))

    zip_path = os.path.join(out_dir, "FAT3D-%s-windows-x86_64.zip" % version)
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as z:
        for root, _dirs, files in os.walk(dist):
            for f in sorted(files):
                p = os.path.join(root, f)
                z.write(p, os.path.relpath(p, out_dir))   # inside a FAT3D-<version> folder
    print("%s (%d bytes)" % (zip_path, os.path.getsize(zip_path)))


if __name__ == "__main__":
    main(*sys.argv[1:4])
