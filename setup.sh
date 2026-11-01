#!/bin/bash
# Bridge Burner - Linux setup
# Creates the virtualenv, installs dependencies, and adds Bridge Burner to your app menu.
#   ./setup.sh               full setup
#   ./setup.sh --no-desktop  skip the app menu entry
set -e

APP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$APP_DIR"

echo "========================================"
echo "  Bridge Burner - Setup"
echo "========================================"

# Python 3.10+
PYTHON=""
for p in python3 python; do
    if command -v "$p" >/dev/null && "$p" -c 'import sys; sys.exit(0 if sys.version_info >= (3, 10) else 1)' 2>/dev/null; then
        PYTHON="$p"; break
    fi
done
if [ -z "$PYTHON" ]; then
    echo "ERROR: Python 3.10 or newer not found."
    echo "  Debian/Ubuntu: sudo apt install python3 python3-venv"
    exit 1
fi
echo "Found Python: $($PYTHON --version)"

# Virtual environment (recreate if broken)
if [ -d .venv ] && [ ! -x .venv/bin/pip ]; then
    echo "Removing broken virtual environment..."
    rm -rf .venv
fi
if [ ! -x .venv/bin/python ]; then
    echo "Creating virtual environment..."
    if ! "$PYTHON" -m venv .venv; then
        echo "ERROR: Failed to create virtual environment."
        echo "  Debian/Ubuntu: sudo apt install python3-venv"
        exit 1
    fi
fi

echo "Installing dependencies..."
.venv/bin/pip install -q --upgrade pip
.venv/bin/pip install -q -r requirements.txt

# Optional tools
echo
echo "Optional tools:"
check() {
    if command -v "$1" >/dev/null || { [ -n "$2" ] && flatpak info "$2" >/dev/null 2>&1; }; then
        echo "  [ok] $3"
    else
        echo "  [--] $3 not found - $4"
    fi
}
check ffmpeg "" "ffmpeg" "needed for GoPro/video conversion (sudo apt install ffmpeg)"
check darktable-cli org.darktable.Darktable "darktable" "needed for RAW edits, Quick JPG, Open in darktable"
check gimp org.gimp.GIMP "GIMP" "needed for Open in GIMP (flatpak install flathub org.gimp.GIMP)"
if .venv/bin/python -c 'import tkinter' 2>/dev/null || command -v zenity >/dev/null || command -v kdialog >/dev/null; then
    echo "  [ok] folder picker"
else
    echo "  [--] folder picker - install python3-tk or zenity for the Browse button"
fi

# App menu entry
if [ "$1" != "--no-desktop" ]; then
    echo
    echo "Adding Bridge Burner to your app menu..."
    BIN_DIR="$HOME/.local/bin"
    APPS_DIR="$HOME/.local/share/applications"
    ICON_DIR="$HOME/.local/share/icons/hicolor/scalable/apps"
    mkdir -p "$BIN_DIR" "$APPS_DIR" "$ICON_DIR"
    chmod +x "$APP_DIR/run.sh"
    ln -sf "$APP_DIR/run.sh" "$BIN_DIR/bridgeburner"
    cp "$APP_DIR/frontend/icon.svg" "$ICON_DIR/bridgeburner.svg"
    cat > "$APPS_DIR/bridgeburner.desktop" <<DESKTOP
[Desktop Entry]
Name=BridgeBurner
Comment=Photo culling and organization
Exec="$APP_DIR/run.sh" --app
Icon=bridgeburner
Terminal=false
Type=Application
Categories=Graphics;Photography;
Keywords=photo;raw;cull;import;
StartupWMClass=BridgeBurner
DESKTOP
    command -v update-desktop-database >/dev/null && update-desktop-database "$APPS_DIR" 2>/dev/null || true
    command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -f -t "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
    echo "  Added. Launch 'BridgeBurner' from your app menu, or run: bridgeburner"
fi

echo
echo "========================================"
echo "  Setup complete! Run: ./run.sh"
echo "========================================"
