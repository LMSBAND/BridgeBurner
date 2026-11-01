"""
Locate external apps (darktable, GIMP) across Windows, native Linux, and Flatpak.

On Linux, when both a native package and a Flatpak are installed, the newest version
wins. darktable's GUI and CLI always come from the same install, so edits made in the
GUI can be rendered by the CLI (an older darktable-cli can't read newer module versions).
"""
import os
import re
import sys
import time
import shutil
import subprocess

DARKTABLE_FLATPAK = "org.darktable.Darktable"
GIMP_FLATPAK = "org.gimp.GIMP"

# Re-check installs periodically so installing/removing an app doesn't need a restart
_CACHE_TTL = 300
_cache = {}


def _cached(key, fn):
    hit = _cache.get(key)
    if hit and time.time() - hit[0] < _CACHE_TTL:
        return hit[1]
    value = fn()
    _cache[key] = (time.time(), value)
    return value


def _parse_version(text: str) -> tuple:
    m = re.search(r"(\d+)\.(\d+)(?:\.(\d+))?", text or "")
    if not m:
        return ()
    return tuple(int(g or 0) for g in m.groups())


def _run_version(cmd: list) -> tuple:
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=20)
        return _parse_version(r.stdout + r.stderr)
    except Exception:
        return ()


def _flatpak_version(app_id: str) -> tuple:
    """Installed Flatpak version, or () if not installed"""
    if not shutil.which("flatpak"):
        return ()
    try:
        r = subprocess.run(["flatpak", "info", app_id], capture_output=True, text=True, timeout=20)
    except Exception:
        return ()
    if r.returncode != 0:
        return ()
    m = re.search(r"^\s*Version:\s*(\S+)", r.stdout, re.MULTILINE)
    # Installed but no version line - still usable, rank it lowest
    return _parse_version(m.group(1)) if m else (0,)


def _newest(candidates: list):
    """Pick the (version, value) with the highest version; ties go to the first listed"""
    candidates = [c for c in candidates if c[0]]
    if not candidates:
        return None
    best = candidates[0]
    for c in candidates[1:]:
        if c[0] > best[0]:
            best = c
    return best[1]


def _linux_darktable():
    """{'gui': [...], 'cli': [...], 'version': (...)} for the newest darktable install"""
    candidates = []
    native_cli = shutil.which("darktable-cli")
    native_gui = shutil.which("darktable")
    if native_cli or native_gui:
        version = _run_version([native_cli or native_gui, "--version"])
        candidates.append((version or (0,), {
            "gui": [native_gui] if native_gui else None,
            "cli": [native_cli] if native_cli else None,
            "version": version,
            "source": "native",
        }))
    fp_version = _flatpak_version(DARKTABLE_FLATPAK)
    if fp_version:
        candidates.append((fp_version, {
            "gui": ["flatpak", "run", DARKTABLE_FLATPAK],
            "cli": ["flatpak", "run", "--command=darktable-cli", DARKTABLE_FLATPAK],
            "version": fp_version,
            "source": "flatpak",
        }))
    choice = _newest(candidates)
    if choice:
        print(f"[Apps] darktable: {choice['source']} {'.'.join(map(str, choice['version']))}")
    return choice


def _linux_gimp():
    candidates = []
    for name in ("gimp-3", "gimp-3.0", "gimp"):
        exe = shutil.which(name)
        if exe:
            candidates.append((_run_version([exe, "--version"]) or (0,), ([exe], "native")))
    fp_version = _flatpak_version(GIMP_FLATPAK)
    if fp_version:
        candidates.append((fp_version, (["flatpak", "run", GIMP_FLATPAK], "flatpak")))
    choice = _newest(candidates)
    if choice:
        version = max(c[0] for c in candidates if c[1] is choice)
        print(f"[Apps] GIMP: {choice[1]} {'.'.join(map(str, version))}")
        return choice[0]
    return None


def find_darktable_cli() -> list:
    """Return command prefix for darktable-cli, or raise FileNotFoundError"""
    if sys.platform == "win32":
        exe = r"C:\Program Files\darktable\bin\darktable-cli.exe"
        if os.path.exists(exe):
            return [exe]
    else:
        dt = _cached("darktable", _linux_darktable)
        if dt and dt["cli"]:
            return dt["cli"]
    raise FileNotFoundError("darktable-cli not found")


def find_darktable() -> list:
    """Return command prefix for the darktable GUI, or raise FileNotFoundError"""
    if sys.platform == "win32":
        exe = r"C:\Program Files\darktable\bin\darktable.exe"
        if os.path.exists(exe):
            return [exe]
    else:
        dt = _cached("darktable", _linux_darktable)
        if dt and dt["gui"]:
            return dt["gui"]
    raise FileNotFoundError("darktable not found")


def find_gimp() -> list:
    """Return command prefix for GIMP (newest install)"""
    if sys.platform == "win32":
        return [os.path.expanduser(r"~\AppData\Local\Microsoft\WindowsApps\gimp-3.exe")]
    gimp = _cached("gimp", _linux_gimp)
    if gimp:
        return gimp
    raise FileNotFoundError("GIMP not found")
