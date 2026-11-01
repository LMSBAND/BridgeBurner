"""
Project management endpoints for Bridge Burner v2
"""
import os
import json
import subprocess
import shutil
from datetime import datetime
from typing import Optional
from fastapi import APIRouter, HTTPException, BackgroundTasks
from fastapi.responses import FileResponse
from pydantic import BaseModel

import sys
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from config import (
    get_library_path,
    set_library_path,
    PROJECT_SUBDIRS,
    IMAGE_EXTENSIONS,
    RAW_EXTENSIONS,
    VIDEO_EXTENSIONS,
)
from services.files import get_project_files, get_file_info
from services.thumbnails import get_or_create_thumbnail, get_or_create_preview, get_or_create_darktable_render, has_darktable_edits, export_full_jpeg
from services.apps import find_darktable_cli, find_darktable, find_gimp

router = APIRouter()




class CullRequest(BaseModel):
    """Request body for culling/keeping files"""
    filename: str


class ProjectStats(BaseModel):
    """Project statistics"""
    name: str
    total_files: int
    culled_count: int
    raw_count: int
    jpeg_count: int
    video_count: int
    other_count: int


def get_metadata_path(project_path: str) -> str:
    """Get path to project metadata file"""
    return os.path.join(project_path, ".metadata.json")


def load_metadata(project_path: str) -> dict:
    """Load project metadata, creating default if missing"""
    metadata_path = get_metadata_path(project_path)

    if os.path.exists(metadata_path):
        try:
            with open(metadata_path, "r") as f:
                return json.load(f)
        except Exception:
            pass

    # Create default metadata
    return {
        "notes": "",
        "created": datetime.now().isoformat(),
        "project_name": os.path.basename(project_path),
        "culled_files": [],
        "session_notes": [],
    }


def save_metadata(project_path: str, metadata: dict) -> None:
    """Save project metadata"""
    metadata_path = get_metadata_path(project_path)
    with open(metadata_path, "w") as f:
        json.dump(metadata, f, indent=2)


def is_valid_project(folder_path: str) -> bool:
    """Check if a folder is a valid project (has required subdirectories)"""
    if not os.path.isdir(folder_path):
        return False

    # Check for project subdirectories
    for subdir in PROJECT_SUBDIRS:
        subdir_path = os.path.join(folder_path, subdir)
        if os.path.exists(subdir_path):
            return True

    return False


def generate_missing_thumbnails(project_path: str, files: list):
    """Background task to generate thumbnails for files that don't have them yet"""
    from services.thumbnails import get_thumbnail_dir, get_thumbnail_filename

    thumb_dir = get_thumbnail_dir(project_path)
    existing_thumbs = set(os.listdir(thumb_dir)) if os.path.exists(thumb_dir) else set()

    for filepath in files:
        thumb_filename = get_thumbnail_filename(filepath)
        if thumb_filename not in existing_thumbs:
            # Generate the thumbnail
            get_or_create_thumbnail(filepath, project_path)


@router.get("")
async def list_projects():
    """List all projects in the library"""
    library_path = get_library_path()

    if not os.path.exists(library_path):
        return {"projects": [], "library_path": library_path}

    projects = []
    for name in os.listdir(library_path):
        project_path = os.path.join(library_path, name)
        if is_valid_project(project_path):
            metadata = load_metadata(project_path)
            files = get_project_files(project_path)

            projects.append({
                "name": name,
                "path": project_path,
                "total_files": len(files),
                "culled_count": len(metadata.get("culled_files", [])),
                "created": metadata.get("created"),
                "notes": metadata.get("notes", ""),
            })

    # Sort by name
    projects.sort(key=lambda p: p["name"].lower())
    return {"projects": projects, "library_path": library_path}


@router.get("/{name}")
async def get_project(name: str, background_tasks: BackgroundTasks):
    """Get project details and file list"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not is_valid_project(project_path):
        raise HTTPException(status_code=404, detail=f"Project '{name}' not found")

    metadata = load_metadata(project_path)
    files = get_project_files(project_path)
    culled_files = set(metadata.get("culled_files", []))
    kept_files = set(metadata.get("kept_files", []))

    # Generate missing thumbnails in background
    background_tasks.add_task(generate_missing_thumbnails, project_path, files)

    # Build set of existing GIMP projects and TIFFs for quick lookup
    gimp_temp_dir = os.path.join(project_path, ".gimp_temp")
    existing_xcf = set()
    existing_tif = set()
    if os.path.exists(gimp_temp_dir):
        for f in os.listdir(gimp_temp_dir):
            base = os.path.splitext(f)[0]
            if f.lower().endswith(".xcf"):
                existing_xcf.add(base.lower())
            elif f.lower().endswith((".tif", ".tiff")):
                existing_tif.add(base.lower())

    file_list = []
    for filepath in files:
        info = get_file_info(filepath)
        info["culled"] = info["filename"] in culled_files
        info["kept"] = info["filename"] in kept_files
        # Check if this file has associated GIMP project or TIFF
        base_name = os.path.splitext(info["filename"])[0].lower()
        info["has_xcf"] = base_name in existing_xcf
        info["has_tif"] = base_name in existing_tif
        info["has_darktable"] = has_darktable_edits(filepath)
        file_list.append(info)

    # Sort by filename
    file_list.sort(key=lambda f: f["filename"].lower())

    # Calculate stats
    culled_count = len([f for f in file_list if f["culled"]])
    kept_count = len([f for f in file_list if f["kept"]])
    unassigned_count = len(file_list) - culled_count - kept_count

    return {
        "name": name,
        "path": project_path,
        "files": file_list,
        "exports": list_exports(project_path),
        "metadata": metadata,
        "stats": {
            "total": len(files),
            "culled": culled_count,
            "kept": kept_count,
            "unassigned": unassigned_count,
        },
    }


@router.delete("/{name}")
async def delete_project(name: str):
    """Delete an entire project and all its files"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not is_valid_project(project_path):
        raise HTTPException(status_code=404, detail=f"Project '{name}' not found")

    try:
        shutil.rmtree(project_path)
        return {"success": True, "message": f"Project '{name}' deleted successfully"}
    except Exception as e:
        raise HTTPException(status_code=500, detail=f"Failed to delete project: {str(e)}")


EXPORTS_DIR = "Exports"


def resolve_export_path(project_path: str, filename: str) -> Optional[str]:
    """Resolve an 'Exports/<file>' name to a path inside the project's Exports folder"""
    parts = filename.replace("\\", "/").split("/")
    if len(parts) != 2 or parts[0] != EXPORTS_DIR or parts[1] in ("", ".", ".."):
        return None
    path = os.path.join(project_path, EXPORTS_DIR, parts[1])
    return path if os.path.isfile(path) else None


def list_exports(project_path: str) -> list:
    """Quick JPG exports in the project's Exports folder, newest first"""
    exports_dir = os.path.join(project_path, EXPORTS_DIR)
    if not os.path.isdir(exports_dir):
        return []
    exports = []
    for f in os.listdir(exports_dir):
        if f.startswith(".") or os.path.splitext(f)[1].lower() not in (".jpg", ".jpeg"):
            continue
        info = get_file_info(os.path.join(exports_dir, f))
        info["display_name"] = f
        info["filename"] = f"{EXPORTS_DIR}/{f}"
        info["is_export"] = True
        exports.append(info)
    exports.sort(key=lambda e: e["modified"], reverse=True)
    return exports


@router.get("/{name}/files/{filename:path}")
async def get_file(name: str, filename: str):
    """Serve an image/video file (converts RAW to JPEG for browser display)"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not is_valid_project(project_path):
        raise HTTPException(status_code=404, detail=f"Project '{name}' not found")

    export_path = resolve_export_path(project_path, filename)
    if export_path:
        return FileResponse(export_path, media_type="image/jpeg")

    # Search for file in all subdirectories
    for subdir in PROJECT_SUBDIRS:
        filepath = os.path.join(project_path, subdir, filename)
        if os.path.exists(filepath):
            # Check if it's a RAW file - need to convert for browser
            ext = os.path.splitext(filename)[1].lower()
            if ext in RAW_EXTENSIONS:
                dt_render = get_or_create_darktable_render(filepath, project_path)
                if dt_render:
                    return FileResponse(dt_render, media_type="image/jpeg")
                preview_path = get_or_create_preview(filepath, project_path)
                if preview_path and os.path.exists(preview_path):
                    return FileResponse(preview_path, media_type="image/jpeg")
            # Regular file (JPEG, video, etc) - serve directly
            return FileResponse(filepath)

    raise HTTPException(status_code=404, detail=f"File '{filename}' not found")


@router.get("/{name}/thumbnail/{filename:path}")
async def get_thumbnail(name: str, filename: str):
    """Serve a thumbnail for an image"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not is_valid_project(project_path):
        raise HTTPException(status_code=404, detail=f"Project '{name}' not found")

    export_path = resolve_export_path(project_path, filename)
    if export_path:
        thumbnail_path = get_or_create_thumbnail(export_path, project_path)
        return FileResponse(thumbnail_path if thumbnail_path and os.path.exists(thumbnail_path) else export_path)

    # Search for file in all subdirectories
    for subdir in PROJECT_SUBDIRS:
        filepath = os.path.join(project_path, subdir, filename)
        if os.path.exists(filepath):
            thumbnail_path = get_or_create_thumbnail(filepath, project_path)
            if thumbnail_path and os.path.exists(thumbnail_path):
                return FileResponse(thumbnail_path)
            # Fall back to original file
            return FileResponse(filepath)

    raise HTTPException(status_code=404, detail=f"File '{filename}' not found")


@router.post("/{name}/cull")
async def cull_file(name: str, request: CullRequest):
    """Mark a file as culled"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not is_valid_project(project_path):
        raise HTTPException(status_code=404, detail=f"Project '{name}' not found")

    metadata = load_metadata(project_path)
    culled_files = set(metadata.get("culled_files", []))
    kept_files = set(metadata.get("kept_files", []))

    culled_files.add(request.filename)
    kept_files.discard(request.filename)  # Remove from kept if it was there

    metadata["culled_files"] = list(culled_files)
    metadata["kept_files"] = list(kept_files)
    save_metadata(project_path, metadata)

    return {"status": "culled", "filename": request.filename}


@router.post("/{name}/keep")
async def keep_file(name: str, request: CullRequest):
    """Mark a file as explicitly kept"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not is_valid_project(project_path):
        raise HTTPException(status_code=404, detail=f"Project '{name}' not found")

    metadata = load_metadata(project_path)
    culled_files = set(metadata.get("culled_files", []))
    kept_files = set(metadata.get("kept_files", []))

    kept_files.add(request.filename)
    culled_files.discard(request.filename)  # Remove from culled if it was there

    metadata["culled_files"] = list(culled_files)
    metadata["kept_files"] = list(kept_files)
    save_metadata(project_path, metadata)

    return {"status": "kept", "filename": request.filename}


@router.delete("/{name}/culled")
async def delete_culled(name: str):
    """Delete all culled files from a project"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not is_valid_project(project_path):
        raise HTTPException(status_code=404, detail=f"Project '{name}' not found")

    metadata = load_metadata(project_path)
    culled_files = metadata.get("culled_files", [])

    deleted = []
    errors = []

    for filename in culled_files:
        # Search in all subdirectories
        found = False
        for subdir in PROJECT_SUBDIRS:
            filepath = os.path.join(project_path, subdir, filename)
            if os.path.exists(filepath):
                try:
                    os.remove(filepath)
                    deleted.append(filename)
                    found = True
                    break
                except Exception as e:
                    errors.append({"filename": filename, "error": str(e)})
                    found = True
                    break

        if not found:
            # File already gone, just remove from list
            deleted.append(filename)

    # Clear culled files list
    metadata["culled_files"] = []
    save_metadata(project_path, metadata)

    return {
        "deleted": deleted,
        "errors": errors,
        "total_deleted": len(deleted),
    }


class OpenInAppRequest(BaseModel):
    """Request to open a file in an external app"""
    filepath: str


def convert_raw_for_gimp(raw_path: str, project_path: str) -> str:
    """Convert RAW file to TIFF using darktable-cli for GIMP editing"""
    darktable_cli = find_darktable_cli()

    # Output to a temp folder in the project
    temp_dir = os.path.join(project_path, ".gimp_temp")
    os.makedirs(temp_dir, exist_ok=True)

    # Create output filename (same name but .tif - darktable uses .tif not .tiff)
    base_name = os.path.splitext(os.path.basename(raw_path))[0]
    output_path = os.path.join(temp_dir, f"{base_name}.tif")

    # Skip if already converted (use cached version)
    if os.path.exists(output_path):
        raw_mtime = os.path.getmtime(raw_path)
        tif_mtime = os.path.getmtime(output_path)
        if tif_mtime >= raw_mtime:
            print(f"[Darktable] Using cached TIFF: {output_path}")
            return output_path
        # RAW is newer, reconvert
        print(f"[Darktable] RAW updated, reconverting...")

    # Run darktable-cli to convert RAW to TIFF
    # Use forward slashes - darktable is picky about paths
    raw_path_unix = raw_path.replace("\\", "/")
    output_path_unix = output_path.replace("\\", "/")

    cmd = darktable_cli + [
        raw_path_unix,
        output_path_unix,
        "--hq", "true"
    ]

    print(f"[Darktable] Converting {os.path.basename(raw_path)} to TIFF...")
    print(f"[Darktable] cmd: {cmd}")
    result = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    print(f"[Darktable] returncode: {result.returncode}")
    print(f"[Darktable] stdout: {result.stdout}")
    print(f"[Darktable] stderr: {result.stderr}")

    if result.returncode != 0:
        raise RuntimeError(f"darktable-cli failed: {result.stderr[:200]}")

    # Check for output - darktable creates .tif
    if not os.path.exists(output_path):
        # Check what files exist
        files = [f for f in os.listdir(temp_dir) if base_name in f]
        if files:
            # Use whatever darktable created
            output_path = os.path.join(temp_dir, files[0])
            print(f"[Darktable] Found output: {output_path}")
        else:
            raise RuntimeError(f"Conversion failed - no output file created")

    print(f"[Darktable] Ready: {output_path}")
    return output_path


@router.post("/{name}/open-in-gimp")
async def open_in_gimp(name: str, request: OpenInAppRequest):
    """Open an image file in GIMP. RAW files are converted via darktable first."""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not os.path.exists(project_path):
        raise HTTPException(status_code=404, detail=f"Project not found: {name}")

    # Build full path and validate it's within project
    filepath = request.filepath
    if not os.path.isabs(filepath):
        filepath = os.path.join(project_path, filepath)

    filepath = os.path.normpath(filepath)

    # Security check - must be within project
    if not filepath.startswith(os.path.normpath(project_path)):
        raise HTTPException(status_code=403, detail="Access denied - file outside project")

    if not os.path.exists(filepath):
        raise HTTPException(status_code=404, detail=f"File not found: {filepath}")

    # Check if it's a RAW file that needs conversion
    ext = os.path.splitext(filepath)[1].lower()
    file_to_open = filepath
    filename = os.path.basename(filepath)

    if ext in RAW_EXTENSIONS:
        # Check for existing GIMP edits (.xcf or .tif)
        metadata = load_metadata(project_path)
        gimp_edits = metadata.get("gimp_edits", {})

        base_name = os.path.splitext(filename)[0]
        temp_dir = os.path.join(project_path, ".gimp_temp")

        xcf_path = os.path.join(temp_dir, f"{base_name}.xcf")
        tif_path = os.path.join(temp_dir, f"{base_name}.tif")

        xcf_exists = os.path.exists(xcf_path)
        tif_exists = os.path.exists(tif_path)

        print(f"[GIMP] Checking for existing edits: xcf={xcf_exists}, tif={tif_exists}")

        from datetime import datetime

        if xcf_exists and tif_exists:
            # Both exist - offer all choices
            xcf_mtime = os.path.getmtime(xcf_path)
            tif_mtime = os.path.getmtime(tif_path)
            xcf_date = datetime.fromtimestamp(xcf_mtime).strftime("%Y-%m-%d %H:%M")
            tif_date = datetime.fromtimestamp(tif_mtime).strftime("%Y-%m-%d %H:%M")

            return {
                "success": True,
                "needs_choice": True,
                "message": "Previous edits found",
                "choices": [
                    {"type": "xcf", "path": xcf_path, "date": xcf_date, "label": f"GIMP Project (.xcf) - {xcf_date}"},
                    {"type": "tif", "path": tif_path, "date": tif_date, "label": f"TIFF (.tif) - {tif_date}"},
                    {"type": "rebuild", "path": filepath, "date": None, "label": "Rebuild TIFF from RAW"}
                ]
            }
        elif xcf_exists:
            # XCF exists - offer XCF or rebuild
            xcf_mtime = os.path.getmtime(xcf_path)
            xcf_date = datetime.fromtimestamp(xcf_mtime).strftime("%Y-%m-%d %H:%M")

            return {
                "success": True,
                "needs_choice": True,
                "message": "Previous edit found",
                "choices": [
                    {"type": "xcf", "path": xcf_path, "date": xcf_date, "label": f"GIMP Project (.xcf) - {xcf_date}"},
                    {"type": "rebuild", "path": filepath, "date": None, "label": "Rebuild TIFF from RAW"}
                ]
            }
        elif tif_exists:
            # TIF exists - offer TIF or rebuild (in case TIF is corrupted)
            tif_mtime = os.path.getmtime(tif_path)
            tif_date = datetime.fromtimestamp(tif_mtime).strftime("%Y-%m-%d %H:%M")

            return {
                "success": True,
                "needs_choice": True,
                "message": "Previous conversion found",
                "choices": [
                    {"type": "tif", "path": tif_path, "date": tif_date, "label": f"Open existing TIFF - {tif_date}"},
                    {"type": "rebuild", "path": filepath, "date": None, "label": "Rebuild TIFF from RAW (if corrupted)"}
                ]
            }
        else:
            # No existing edits - show dialog to convert
            # (Don't convert synchronously - let frontend handle it via rebuild-tiff endpoint)
            return {
                "success": True,
                "needs_choice": True,
                "needs_conversion": True,
                "message": "RAW file needs conversion",
                "choices": [
                    {"type": "convert", "path": filepath, "date": None, "label": "Convert RAW to TIFF and open in GIMP"}
                ]
            }

    try:
        # GIMP 3 from Windows Store - use the app execution alias
        gimp_cmd = find_gimp()
        subprocess.Popen(gimp_cmd + [file_to_open])
        return {"success": True, "message": f"Opening in GIMP: {os.path.basename(file_to_open)}"}
    except Exception as e:
        raise HTTPException(status_code=500, detail=f"Failed to open GIMP: {str(e)}")


@router.post("/{name}/open-in-darktable")
async def open_in_darktable(name: str, request: OpenInAppRequest):
    """Open an image file in darktable"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not os.path.exists(project_path):
        raise HTTPException(status_code=404, detail=f"Project not found: {name}")

    filepath = request.filepath
    if not os.path.isabs(filepath):
        filepath = os.path.join(project_path, filepath)
    filepath = os.path.normpath(filepath)

    # Security check - must be within project
    if not filepath.startswith(os.path.normpath(project_path)):
        raise HTTPException(status_code=403, detail="Access denied - file outside project")

    if not os.path.exists(filepath):
        raise HTTPException(status_code=404, detail=f"File not found: {filepath}")

    try:
        darktable_cmd = find_darktable()
    except FileNotFoundError:
        raise HTTPException(status_code=500, detail="darktable not installed")

    try:
        subprocess.Popen(darktable_cmd + [filepath])
        return {"success": True, "message": f"Opening in darktable: {os.path.basename(filepath)}"}
    except Exception as e:
        raise HTTPException(status_code=500, detail=f"Failed to open darktable: {str(e)}")


@router.post("/{name}/quick-jpg")
def quick_jpg(name: str, request: OpenInAppRequest):
    """Export a full-res JPEG (with darktable edits if any) to the project's Exports folder"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not os.path.exists(project_path):
        raise HTTPException(status_code=404, detail=f"Project not found: {name}")

    filepath = request.filepath
    if not os.path.isabs(filepath):
        filepath = os.path.join(project_path, filepath)
    filepath = os.path.normpath(filepath)

    # Security check - must be within project
    if not filepath.startswith(os.path.normpath(project_path)):
        raise HTTPException(status_code=403, detail="Access denied - file outside project")

    if not os.path.exists(filepath):
        raise HTTPException(status_code=404, detail=f"File not found: {filepath}")

    base_name = os.path.splitext(os.path.basename(filepath))[0]
    out_path = os.path.join(project_path, EXPORTS_DIR, f"{base_name}.jpg")

    try:
        export_full_jpeg(filepath, out_path)
    except FileNotFoundError:
        raise HTTPException(status_code=500, detail="darktable not installed - needed for RAW export")
    except Exception as e:
        raise HTTPException(status_code=500, detail=str(e))

    return {"success": True, "path": out_path, "message": f"Exported {os.path.basename(out_path)} to Exports/"}


@router.post("/{name}/open-in-gimp-direct")
async def open_in_gimp_direct(name: str, request: OpenInAppRequest):
    """Open a specific file in GIMP (used after user chooses from multiple edits)"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not os.path.exists(project_path):
        raise HTTPException(status_code=404, detail=f"Project not found: {name}")

    filepath = request.filepath
    filepath = os.path.normpath(filepath)

    # Security check - must be within project
    if not filepath.startswith(os.path.normpath(project_path)):
        raise HTTPException(status_code=403, detail="Access denied - file outside project")

    if not os.path.exists(filepath):
        raise HTTPException(status_code=404, detail=f"File not found: {filepath}")

    try:
        gimp_cmd = find_gimp()
        subprocess.Popen(gimp_cmd + [filepath])
        return {"success": True, "message": f"Opening in GIMP: {os.path.basename(filepath)}"}
    except Exception as e:
        raise HTTPException(status_code=500, detail=f"Failed to open GIMP: {str(e)}")


@router.post("/{name}/rebuild-tiff")
async def rebuild_tiff_for_gimp(name: str, request: OpenInAppRequest):
    """Rebuild TIFF from RAW and open in GIMP (deletes existing TIF first)"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not os.path.exists(project_path):
        raise HTTPException(status_code=404, detail=f"Project not found: {name}")

    # filepath should be the RAW file path
    filepath = request.filepath
    if not os.path.isabs(filepath):
        filepath = os.path.join(project_path, filepath)
    filepath = os.path.normpath(filepath)

    # Security check - must be within project
    if not filepath.startswith(os.path.normpath(project_path)):
        raise HTTPException(status_code=403, detail="Access denied - file outside project")

    if not os.path.exists(filepath):
        raise HTTPException(status_code=404, detail=f"RAW file not found: {filepath}")

    # Delete existing TIF if present
    base_name = os.path.splitext(os.path.basename(filepath))[0]
    temp_dir = os.path.join(project_path, ".gimp_temp")
    tif_path = os.path.join(temp_dir, f"{base_name}.tif")

    if os.path.exists(tif_path):
        try:
            os.remove(tif_path)
            print(f"[GIMP] Deleted existing TIF: {tif_path}")
        except Exception as e:
            raise HTTPException(status_code=500, detail=f"Failed to delete old TIF: {str(e)}")

    # Convert from RAW
    try:
        new_tif = convert_raw_for_gimp(filepath, project_path)
        print(f"[GIMP] Rebuilt TIF: {new_tif}")
    except FileNotFoundError:
        raise HTTPException(status_code=500, detail="darktable not installed - needed for RAW files")
    except RuntimeError as e:
        raise HTTPException(status_code=500, detail=str(e))

    # Open in GIMP
    try:
        gimp_cmd = find_gimp()
        subprocess.Popen(gimp_cmd + [new_tif])
        return {"success": True, "message": f"Rebuilt and opening in GIMP: {os.path.basename(new_tif)}"}
    except Exception as e:
        raise HTTPException(status_code=500, detail=f"Failed to open GIMP: {str(e)}")


class SetLibraryRequest(BaseModel):
    """Request to set the library path"""
    path: str


class UpdateNotesRequest(BaseModel):
    """Request to update project notes"""
    notes: str


@router.post("/{name}/notes")
async def update_project_notes(name: str, request: UpdateNotesRequest):
    """Update project notes"""
    library_path = get_library_path()
    project_path = os.path.join(library_path, name)

    if not is_valid_project(project_path):
        raise HTTPException(status_code=404, detail=f"Project '{name}' not found")

    metadata = load_metadata(project_path)
    metadata["notes"] = request.notes
    save_metadata(project_path, metadata)

    return {"success": True, "notes": request.notes}


@router.post("/settings/library")
async def update_library_path(request: SetLibraryRequest):
    """Update the library path setting"""
    path = request.path

    # Validate path exists or can be created
    if not os.path.exists(path):
        try:
            os.makedirs(path, exist_ok=True)
        except Exception as e:
            raise HTTPException(status_code=400, detail=f"Cannot create directory: {str(e)}")

    if not os.path.isdir(path):
        raise HTTPException(status_code=400, detail="Path is not a directory")

    set_library_path(path)
    return {"success": True, "path": path}


@router.get("/settings/library")
async def get_library_setting():
    """Get the current library path"""
    return {"path": get_library_path()}
