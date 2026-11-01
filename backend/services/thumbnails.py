"""
Thumbnail generation for Bridge Burner v2
Supports JPEG/PNG and RAW files
"""
import os
import hashlib
from typing import Optional

try:
    from PIL import Image
    HAS_PIL = True
except ImportError:
    HAS_PIL = False

try:
    import rawpy
    HAS_RAWPY = True
except ImportError:
    HAS_RAWPY = False

import sys
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from config import THUMBNAIL_SIZE, THUMBNAIL_QUALITY, RAW_EXTENSIONS
from services.apps import find_darktable_cli

import re
import glob
import shutil
import tempfile
import threading
import subprocess

# darktable-cli renders are serialized - parallel thumbnail requests would otherwise
# launch a darktable-cli per image at once
_darktable_lock = threading.Lock()

# Modules darktable applies automatically on first open - not a user edit
_DT_PIPELINE_OPS = {"rawprepare", "demosaic", "colorin", "colorout", "gamma", "temperature", "highlights"}
_DT_AUTO_NAMES = {"scene-referred default", "auto"}


def _dt_path(path: str) -> str:
    """darktable-cli is picky about backslashes on Windows - use forward slashes"""
    return path.replace("\\", "/")


def get_sidecar_path(raw_path: str) -> str:
    """darktable sidecar path (photo.arw -> photo.arw.xmp)"""
    return raw_path + ".xmp"


def has_darktable_edits(raw_path: str) -> bool:
    """True if the darktable sidecar has history beyond the auto-applied defaults"""
    if os.path.splitext(raw_path)[1].lower() not in RAW_EXTENSIONS:
        return False
    xmp = get_sidecar_path(raw_path)
    if not os.path.exists(xmp):
        return False
    try:
        with open(xmp, "r", encoding="utf-8", errors="ignore") as f:
            data = f.read()
    except Exception:
        return False

    m = re.search(r'darktable:history_end="(\d+)"', data)
    history_end = int(m.group(1)) if m else 0
    entries = re.findall(r"<rdf:li\b[^>]*darktable:operation=[^>]*>", data)
    for entry in entries[:history_end]:
        op = re.search(r'darktable:operation="([^"]*)"', entry)
        name = re.search(r'darktable:multi_name="([^"]*)"', entry)
        op = op.group(1) if op else ""
        name = name.group(1) if name else ""
        if op in _DT_PIPELINE_OPS or name in _DT_AUTO_NAMES or name.startswith("_builtin_"):
            continue
        return True
    return False


def _edit_stamp(filepath: str) -> str:
    """Cache key component: raw mtime plus sidecar mtime when darktable has edited it"""
    try:
        stamp = str(os.stat(filepath).st_mtime)
    except Exception:
        stamp = "0"
    if has_darktable_edits(filepath):
        try:
            stamp += f":dt{os.stat(get_sidecar_path(filepath)).st_mtime}"
        except Exception:
            pass
    return stamp


def export_full_jpeg(src_path: str, out_path: str) -> None:
    """
    Export a full-resolution JPEG. RAWs go through darktable-cli (with the sidecar's
    edits if present); other images are converted with Pillow. Raises RuntimeError on failure.
    """
    out_dir = os.path.dirname(out_path)
    os.makedirs(out_dir, exist_ok=True)
    ext = os.path.splitext(src_path)[1].lower()

    if ext not in RAW_EXTENSIONS:
        if ext in (".jpg", ".jpeg"):
            shutil.copy2(src_path, out_path)
            return
        with Image.open(src_path) as img:
            img.convert("RGB").save(out_path, "JPEG", quality=95)
        return

    darktable_cli = find_darktable_cli()
    with _darktable_lock:
        tmp_dir = tempfile.mkdtemp(prefix="dt_export_", dir=out_dir)
        tmp_out = os.path.join(tmp_dir, "export.jpg")
        cmd = darktable_cli + [_dt_path(src_path)]
        sidecar = get_sidecar_path(src_path)
        if os.path.exists(sidecar):
            cmd.append(_dt_path(sidecar))
        cmd += [_dt_path(tmp_out), "--hq", "true", "--apply-custom-presets", "false",
                "--core", "--conf", "plugins/imageio/format/jpeg/quality=95"]
        print(f"[Darktable] Exporting {os.path.basename(src_path)} -> {out_path}")
        try:
            result = subprocess.run(cmd, capture_output=True, text=True, timeout=300)
            if result.returncode != 0 or not os.path.exists(tmp_out):
                raise RuntimeError(f"darktable-cli export failed: {result.stderr[:200]}")
            os.replace(tmp_out, out_path)
        finally:
            shutil.rmtree(tmp_dir, ignore_errors=True)


def get_or_create_darktable_render(raw_path: str, project_path: str) -> Optional[str]:
    """
    Render a darktable-edited RAW to a preview JPEG using its sidecar.
    Returns None if the file has no darktable edits or rendering fails.
    """
    if not has_darktable_edits(raw_path):
        return None

    preview_dir = get_preview_dir(project_path)
    basename = os.path.splitext(os.path.basename(raw_path))[0]
    file_hash = hashlib.md5(f"{raw_path}:{_edit_stamp(raw_path)}".encode()).hexdigest()[:12]
    render_path = os.path.join(preview_dir, f"{basename}_{file_hash}_dt.jpg")

    if os.path.exists(render_path):
        return render_path

    try:
        darktable_cli = find_darktable_cli()
    except FileNotFoundError:
        return None

    with _darktable_lock:
        if os.path.exists(render_path):
            return render_path

        # darktable-cli picks its own output name if the target exists, so render to a temp dir
        tmp_dir = tempfile.mkdtemp(prefix="dt_", dir=preview_dir)
        tmp_out = os.path.join(tmp_dir, "render.jpg")
        cmd = darktable_cli + [
            _dt_path(raw_path), _dt_path(get_sidecar_path(raw_path)), _dt_path(tmp_out),
            "--width", str(PREVIEW_MAX_SIZE[0]), "--height", str(PREVIEW_MAX_SIZE[1]),
            "--hq", "false", "--apply-custom-presets", "false",
        ]
        print(f"[Darktable] Rendering edit: {os.path.basename(raw_path)}")
        try:
            result = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
            if result.returncode != 0 or not os.path.exists(tmp_out):
                print(f"[Darktable] Render failed ({result.returncode}): {result.stderr[:300]}")
                return None
            # Drop stale renders of this file before publishing the new one
            for old in glob.glob(os.path.join(glob.escape(preview_dir), f"{glob.escape(basename)}_*_dt.jpg")):
                try:
                    os.remove(old)
                except Exception:
                    pass
            os.replace(tmp_out, render_path)
        except Exception as e:
            print(f"[Darktable] Render error: {e}")
            return None
        finally:
            shutil.rmtree(tmp_dir, ignore_errors=True)

    return render_path


def get_thumbnail_dir(project_path: str) -> str:
    """Get the thumbnail cache directory for a project"""
    thumb_dir = os.path.join(project_path, ".thumbnails")
    if not os.path.exists(thumb_dir):
        os.makedirs(thumb_dir, exist_ok=True)
    return thumb_dir


def get_thumbnail_filename(filepath: str) -> str:
    """Generate a unique thumbnail filename based on file path and mtime"""
    # Hash of path + mtime (+ darktable sidecar mtime) for cache invalidation
    hash_input = f"{filepath}:{_edit_stamp(filepath)}"
    file_hash = hashlib.md5(hash_input.encode()).hexdigest()[:12]

    basename = os.path.splitext(os.path.basename(filepath))[0]
    return f"{basename}_{file_hash}.jpg"


def create_thumbnail_from_image(filepath: str, thumb_path: str) -> bool:
    """Create thumbnail from a standard image file (JPEG, PNG, etc.)"""
    if not HAS_PIL:
        return False

    try:
        with Image.open(filepath) as img:
            # Handle EXIF rotation
            try:
                from PIL import ExifTags
                for orientation in ExifTags.TAGS.keys():
                    if ExifTags.TAGS[orientation] == "Orientation":
                        break

                exif = img._getexif()
                if exif is not None:
                    orientation_value = exif.get(orientation)
                    if orientation_value == 3:
                        img = img.rotate(180, expand=True)
                    elif orientation_value == 6:
                        img = img.rotate(270, expand=True)
                    elif orientation_value == 8:
                        img = img.rotate(90, expand=True)
            except Exception:
                pass

            # Convert to RGB if necessary
            if img.mode in ("RGBA", "P"):
                img = img.convert("RGB")

            # Create thumbnail
            img.thumbnail(THUMBNAIL_SIZE, Image.Resampling.LANCZOS)
            img.save(thumb_path, "JPEG", quality=THUMBNAIL_QUALITY)
            return True

    except Exception as e:
        print(f"Error creating thumbnail for {filepath}: {e}")
        return False


def create_thumbnail_from_raw(filepath: str, thumb_path: str) -> bool:
    """Create thumbnail from a RAW file using rawpy"""
    if not HAS_RAWPY or not HAS_PIL:
        return False

    try:
        with rawpy.imread(filepath) as raw:
            # Try to get embedded thumbnail first (faster)
            try:
                thumb = raw.extract_thumb()
                if thumb.format == rawpy.ThumbFormat.JPEG:
                    with open(thumb_path, "wb") as f:
                        f.write(thumb.data)

                    # Resize if too large
                    with Image.open(thumb_path) as img:
                        if img.size[0] > THUMBNAIL_SIZE[0] or img.size[1] > THUMBNAIL_SIZE[1]:
                            img.thumbnail(THUMBNAIL_SIZE, Image.Resampling.LANCZOS)
                            img.save(thumb_path, "JPEG", quality=THUMBNAIL_QUALITY)
                    return True
                elif thumb.format == rawpy.ThumbFormat.BITMAP:
                    img = Image.fromarray(thumb.data)
                    img.thumbnail(THUMBNAIL_SIZE, Image.Resampling.LANCZOS)
                    img.save(thumb_path, "JPEG", quality=THUMBNAIL_QUALITY)
                    return True
            except Exception:
                pass

            # Fall back to full processing (slower but works for all RAW files)
            rgb = raw.postprocess(
                use_camera_wb=True,
                half_size=True,  # Faster processing
                no_auto_bright=False,
            )
            img = Image.fromarray(rgb)
            img.thumbnail(THUMBNAIL_SIZE, Image.Resampling.LANCZOS)
            img.save(thumb_path, "JPEG", quality=THUMBNAIL_QUALITY)
            return True

    except Exception as e:
        print(f"Error creating RAW thumbnail for {filepath}: {e}")
        return False


def get_or_create_thumbnail(filepath: str, project_path: str) -> Optional[str]:
    """
    Get or create a thumbnail for a file.
    Returns the thumbnail path, or None if thumbnail cannot be created.
    """
    ext = os.path.splitext(filepath)[1].lower()

    # Check if we can handle this file type
    is_raw = ext in RAW_EXTENSIONS
    if not is_raw and not HAS_PIL:
        return None

    # Get thumbnail path
    thumb_dir = get_thumbnail_dir(project_path)
    thumb_filename = get_thumbnail_filename(filepath)
    thumb_path = os.path.join(thumb_dir, thumb_filename)

    # Return existing thumbnail if it exists
    if os.path.exists(thumb_path):
        return thumb_path

    # Create new thumbnail
    if is_raw:
        dt_render = get_or_create_darktable_render(filepath, project_path)
        if dt_render and create_thumbnail_from_image(dt_render, thumb_path):
            return thumb_path
        if create_thumbnail_from_raw(filepath, thumb_path):
            return thumb_path
    else:
        if create_thumbnail_from_image(filepath, thumb_path):
            return thumb_path

    return None


# Preview settings (larger than thumbnails, for lightbox view)
PREVIEW_MAX_SIZE = (2000, 2000)
PREVIEW_QUALITY = 90


def get_preview_dir(project_path: str) -> str:
    """Get the preview cache directory for a project"""
    preview_dir = os.path.join(project_path, ".previews")
    if not os.path.exists(preview_dir):
        os.makedirs(preview_dir, exist_ok=True)
    return preview_dir


def get_preview_filename(filepath: str) -> str:
    """Generate a unique preview filename based on file path and mtime"""
    try:
        mtime = os.stat(filepath).st_mtime
    except Exception:
        mtime = 0

    hash_input = f"{filepath}:{mtime}"
    file_hash = hashlib.md5(hash_input.encode()).hexdigest()[:12]

    basename = os.path.splitext(os.path.basename(filepath))[0]
    return f"{basename}_{file_hash}_preview.jpg"


def create_preview_from_raw(filepath: str, preview_path: str) -> bool:
    """Create a full-size preview JPEG from a RAW file"""
    if not HAS_RAWPY or not HAS_PIL:
        return False

    try:
        with rawpy.imread(filepath) as raw:
            # Try embedded preview first (much faster, usually full resolution)
            try:
                thumb = raw.extract_thumb()
                if thumb.format == rawpy.ThumbFormat.JPEG:
                    # Embedded JPEG - often full size or close to it
                    with open(preview_path, "wb") as f:
                        f.write(thumb.data)
                    return True
                elif thumb.format == rawpy.ThumbFormat.BITMAP:
                    img = Image.fromarray(thumb.data)
                    if img.mode != "RGB":
                        img = img.convert("RGB")
                    img.save(preview_path, "JPEG", quality=PREVIEW_QUALITY)
                    return True
            except Exception:
                pass

            # Fall back to full RAW processing
            rgb = raw.postprocess(
                use_camera_wb=True,
                half_size=False,  # Full resolution
                no_auto_bright=False,
            )
            img = Image.fromarray(rgb)
            # Resize if massive (some RAWs are 50+ megapixels)
            if img.size[0] > PREVIEW_MAX_SIZE[0] or img.size[1] > PREVIEW_MAX_SIZE[1]:
                img.thumbnail(PREVIEW_MAX_SIZE, Image.Resampling.LANCZOS)
            img.save(preview_path, "JPEG", quality=PREVIEW_QUALITY)
            return True

    except Exception as e:
        print(f"Error creating RAW preview for {filepath}: {e}")
        return False


def get_or_create_preview(filepath: str, project_path: str) -> Optional[str]:
    """
    Get or create a full-size preview for a RAW file.
    Returns the preview path, or None if preview cannot be created.
    """
    ext = os.path.splitext(filepath)[1].lower()

    if ext not in RAW_EXTENSIONS:
        return None

    if not HAS_RAWPY:
        return None

    # Get preview path
    preview_dir = get_preview_dir(project_path)
    preview_filename = get_preview_filename(filepath)
    preview_path = os.path.join(preview_dir, preview_filename)

    # Return existing preview if it exists
    if os.path.exists(preview_path):
        return preview_path

    # Create new preview
    if create_preview_from_raw(filepath, preview_path):
        return preview_path

    return None
