"""
Locate external apps (darktable, GIMP) across Windows, native Linux, and Flatpak
"""
import os
import sys
import shutil
import subprocess


def _flatpak_installed(app_id: str) -> bool:
    if not shutil.which("flatpak"):
        return False
    r = subprocess.run(["flatpak", "info", app_id], capture_output=True)
    return r.returncode == 0


def find_darktable_cli() -> list:
    """Return command prefix for darktable-cli, or raise FileNotFoundError"""
    if sys.platform == "win32":
        exe = r"C:\Program Files\darktable\bin\darktable-cli.exe"
        if os.path.exists(exe):
            return [exe]
    else:
        exe = shutil.which("darktable-cli")
        if exe:
            return [exe]
        if _flatpak_installed("org.darktable.Darktable"):
            return ["flatpak", "run", "--command=darktable-cli", "org.darktable.Darktable"]
    raise FileNotFoundError("darktable-cli not found")


def find_darktable() -> list:
    """Return command prefix for the darktable GUI, or raise FileNotFoundError"""
    if sys.platform == "win32":
        exe = r"C:\Program Files\darktable\bin\darktable.exe"
        if os.path.exists(exe):
            return [exe]
    else:
        exe = shutil.which("darktable")
        if exe:
            return [exe]
        if _flatpak_installed("org.darktable.Darktable"):
            return ["flatpak", "run", "org.darktable.Darktable"]
    raise FileNotFoundError("darktable not found")


def find_gimp() -> list:
    """Return command prefix for GIMP (prefers GIMP 3)"""
    if sys.platform == "win32":
        return [os.path.expanduser(r"~\AppData\Local\Microsoft\WindowsApps\gimp-3.exe")]
    if _flatpak_installed("org.gimp.GIMP"):
        return ["flatpak", "run", "org.gimp.GIMP"]
    for name in ("gimp-3", "gimp-3.0", "gimp"):
        exe = shutil.which(name)
        if exe:
            return [exe]
    raise FileNotFoundError("GIMP not found")
