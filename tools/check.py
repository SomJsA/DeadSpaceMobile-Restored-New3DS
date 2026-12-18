"""Compile the research components in a temporary directory. No game data required."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
INCLUDES = [ROOT / "src" / sub for sub in ("graphics", "font", "storage")]
GRAPHICS, FONT, STORAGE = INCLUDES
DRAW = [GRAPHICS / n for n in ("glesbridge.c", "gb_pixels.c", "gb_arm.c")]
FILES = [STORAGE / "n3ds_vfs.c"]
FONTS = [FONT / "font.c", FONT / "font_seq.c"]


def run(cmd, folder):
    subprocess.run([str(s) for s in cmd], cwd=folder, check=True)


def arm_check(out, cc, includes):
    flags = ["-std=gnu11", "-O2", "-Wall", "-march=armv6k", "-mtune=mpcore",
             "-mfloat-abi=hard", "-mtp=soft", "-mword-relocations", "-D__3DS__"]
    for src in [*DRAW, *FONTS, *FILES, ROOT / "probes" / "arm_link.c"]:
        run([cc, *flags, *includes, "-c", src, "-o", out / (src.stem + ".o")], out)
        print("ARM compile OK", src.name)


def host_check(out, cc, includes):
    msvc = Path(cc).stem.lower() in ("cl", "clang-cl")
    tests = {
        "test_glesbridge": DRAW[:1],
        "test_pixels": DRAW[:2],
        "test_arm": DRAW,
        "test_font": FONTS[:1],
        "test_font_seq": FONTS[1:],
        "test_vfs": FILES,
        "vfs_f1_tests": FILES,
    }
    for name, units in tests.items():
        exe = out / (name + (".exe" if os.name == "nt" else ""))
        files = [*units, ROOT / "tests" / (name + ".c")]
        defines = ["-DGB_ARM_SYNTHETIC"] if name == "test_arm" else []
        if msvc:
            run([cc, "/nologo", "/std:c11", "/O2", "/D_CRT_SECURE_NO_WARNINGS",
                 *includes, *defines, *files, "/Fe:" + str(exe), "/link", "/STACK:8388608"], out)
        else:
            run([cc, "-std=gnu11", "-O2", "-Wall", *includes, *defines, *files,
                 "-o", exe, "-lm"], out)
        if name == "test_vfs":
            root = out / "storage"
            root.mkdir()
            run([exe, root], out)
            cold = out / "reopen"
            cold.mkdir()
            for case in ("cold-create", "cold-verify1", "cold-verify2"):
                run([exe, cold, case], out)
        elif name == "vfs_f1_tests":
            run([exe, out / "transactions"], out)
        else:
            run([exe], out)
        print("PASS", name, flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cc", help="C compiler name or absolute path")
    p.add_argument("--arm", action="store_true", help="Compile ARM objects only")
    p.add_argument("--libctru", type=Path, help="Directory containing include/3ds.h")
    args = p.parse_args()
    includes = ["-I" + str(d) for d in INCLUDES]
    if args.arm:
        cc = args.cc or "arm-none-eabi-gcc"
        lib = args.libctru or Path(os.getenv("DEVKITPRO", "")) / "libctru"
        if not (lib / "include" / "3ds.h").is_file():
            p.error("Provide --libctru or set DEVKITPRO.")
        includes.append("-I" + str((lib / "include").resolve()))
    else:
        cc = args.cc or os.getenv("CC") or ("cl" if os.name == "nt" else "cc")
    compiler = shutil.which(cc)
    if compiler is None:
        p.error("Compiler not found. Set --cc to a compiler on PATH or an absolute path.")
    with tempfile.TemporaryDirectory(prefix="n3-check-") as folder:
        (arm_check if args.arm else host_check)(Path(folder), str(Path(compiler).resolve()), includes)


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as exc:
        sys.exit(f"Check failed with exit code {exc.returncode}")
