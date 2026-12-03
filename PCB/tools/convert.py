#!/usr/bin/env python3
"""Unified PCB artwork conversion for the Cirno, Marisa and Reimu roles.

The converter deliberately produces artwork-derived review masks. It does not
infer hidden copper connectivity or claim fabrication readiness.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
from typing import Any

import cv2
import numpy as np


PCB_ROOT = Path(__file__).resolve().parents[1]
ROLE_NAMES = ("cirno", "marisa", "reimu")
LAYER_NAMES = (
    "01_Edge_Cuts",
    "02_Top_Copper",
    "03_Top_SolderMask",
    "04_Top_Silkscreen",
    "05_FR4_Openings",
)
LAYER_MASK_KEYS = {
    "01_Edge_Cuts": "edge",
    "02_Top_Copper": "copper",
    "03_Top_SolderMask": "opening",
    "04_Top_Silkscreen": "silk",
    "05_FR4_Openings": "fr4",
}


class ConversionError(RuntimeError):
    """Raised when a profile or source cannot satisfy the export contract."""


def load_profile(role: str) -> dict[str, Any]:
    if role not in ROLE_NAMES:
        raise ConversionError(f"unknown role: {role}")
    path = PCB_ROOT / "profiles" / f"{role}.json"
    try:
        profile = json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError as exc:
        raise ConversionError(f"profile missing: {path}") from exc
    if profile.get("role") != role:
        raise ConversionError(f"profile role mismatch: {path}")
    source = PCB_ROOT / role / profile["source"]
    if not source.is_file():
        raise ConversionError(f"source missing for {role}: {source}")
    return profile


def read_source(path: Path) -> np.ndarray:
    image = cv2.imread(str(path), cv2.IMREAD_COLOR)
    if image is None:
        raise ConversionError(f"cannot read source image: {path}")
    return image


def border_connected(candidate: np.ndarray) -> np.ndarray:
    """Return candidate pixels connected to any image border."""
    candidate_u8 = candidate.astype(np.uint8)
    count, labels, _, _ = cv2.connectedComponentsWithStats(candidate_u8, 8)
    if count <= 1:
        return np.zeros(candidate.shape, dtype=bool)
    border_labels = np.unique(
        np.concatenate(
            (
                labels[0, :],
                labels[-1, :],
                labels[:, 0],
                labels[:, -1],
            )
        )
    )
    border_labels = border_labels[border_labels != 0]
    return np.isin(labels, border_labels)


def largest_filled_contour(mask: np.ndarray) -> np.ndarray:
    """Turn the largest non-background entity into one solid board silhouette."""
    candidate = mask.astype(np.uint8)
    count, labels, stats, _ = cv2.connectedComponentsWithStats(candidate, 8)
    if count <= 1:
        raise ConversionError("board extraction found no foreground entity")
    largest = 1 + int(np.argmax(stats[1:, cv2.CC_STAT_AREA]))
    entity = (labels == largest).astype(np.uint8)
    contours, _ = cv2.findContours(entity, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    if not contours:
        raise ConversionError("board extraction found no external contour")
    board = np.zeros_like(candidate)
    cv2.drawContours(board, [max(contours, key=cv2.contourArea)], -1, 1, cv2.FILLED)
    return board.astype(bool)


def detect_board(image: np.ndarray, profile: dict[str, Any]) -> np.ndarray:
    """Extract a board from a role-specific border background without deleting white material."""
    hsv = cv2.cvtColor(image, cv2.COLOR_BGR2HSV)
    detection = profile["board_detection"]
    kind = detection["kind"]
    if kind == "border_magenta":
        hue = hsv[:, :, 0]
        background = (
            (hue >= detection["hue_min"])
            & (hue <= detection["hue_max"])
            & (hsv[:, :, 1] >= detection["saturation_min"])
            & (hsv[:, :, 2] >= detection["value_min"])
        )
    elif kind == "border_dark":
        background = np.max(image, axis=2) <= detection["value_max"]
    elif kind == "border_white":
        spread = np.max(image, axis=2).astype(np.int16) - np.min(image, axis=2).astype(np.int16)
        background = (
            (np.min(image, axis=2) >= detection["value_min"])
            & (spread <= detection["channel_spread_max"])
        )
    else:
        raise ConversionError(f"unsupported board detection kind: {kind}")

    outside = border_connected(background)
    board = largest_filled_contour(~outside)
    if not np.any(board):
        raise ConversionError("board extraction produced an empty board")
    return board


def hsv_channels(image: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    hsv = cv2.cvtColor(image, cv2.COLOR_BGR2HSV)
    return cv2.split(hsv)


def classify_materials(
    image: np.ndarray, board: np.ndarray, profile: dict[str, Any]
) -> dict[str, np.ndarray]:
    """Classify visible artwork into profile material masks.

    The masks are conservative color classes. No neighborhood majority filter is
    used because thin illustration strokes are intentional artwork.
    """
    role = profile["role"]
    hue, saturation, value = hsv_channels(image)
    board_bool = board.astype(bool)
    # Only Cirno's artwork uses a distinct bright-blue soldermask-over-copper
    # colour; the other roles keep this class empty.
    mask_copper = np.zeros(board.shape, dtype=bool)

    if role == "cirno":
        segmentation = profile["segmentation"]
        white = (
            (saturation <= segmentation["white_saturation_max"])
            & (value >= segmentation["white_value_min"])
        )
        silver = (
            (saturation <= segmentation["silver_saturation_max"])
            & (value >= segmentation["silver_value_min"])
            & (value <= segmentation["silver_value_max"])
        )
        fr4 = (
            (hue >= segmentation["fr4_hue_min"])
            & (hue <= segmentation["fr4_hue_max"])
            & (saturation >= segmentation["fr4_saturation_min"])
            & (value >= segmentation["fr4_value_min"])
            & (value <= segmentation["fr4_value_max"])
        )
        ink = (
            (hue >= segmentation["ink_hue_min"])
            & (hue <= segmentation["ink_hue_max"])
            & (saturation >= segmentation["ink_saturation_min"])
            & (value <= segmentation["ink_value_max"])
        )
    if profile["role"] == "cirno":
        # Bright blue is soldermask over copper: a real copper layer beneath the
        # mask, not a soldermask opening. The value floor keeps the V~80 dark
        # outline (bare FR4 under mask) out of this class, and the saturation
        # floor rejects JPEG edge noise (S~113) around that outline while the
        # flat blue sits at S~244.
        mask_copper = (
            (hue >= segmentation["mask_copper_hue_min"])
            & (hue <= segmentation["mask_copper_hue_max"])
            & (saturation >= segmentation["mask_copper_saturation_min"])
            & (value >= segmentation["mask_copper_value_min"])
            & (value <= segmentation["mask_copper_value_max"])
        )
        copper = silver
    elif role == "marisa":
        segmentation = profile["segmentation"]
        white = (
            (saturation <= segmentation["white_saturation_max"])
            & (value >= segmentation["white_value_min"])
        )
        copper = (
            (hue >= segmentation["copper_hue_min"])
            & (hue <= segmentation["copper_hue_max"])
            & (saturation >= segmentation["copper_saturation_min"])
            & (value >= segmentation["copper_value_min"])
        )
        fr4 = (
            (hue >= segmentation["fr4_hue_min"])
            & (hue <= segmentation["fr4_hue_max"])
            & (saturation >= segmentation["fr4_saturation_min"])
            & (value >= segmentation["fr4_value_min"])
        )
        ink = np.zeros(board.shape, dtype=bool)
    elif role == "reimu":
        segmentation = profile["segmentation"]
        white = (
            (saturation <= segmentation["white_saturation_max"])
            & (value >= segmentation["white_value_min"])
        )
        copper = (
            (saturation <= segmentation["copper_saturation_max"])
            & (value >= segmentation["copper_value_min"])
            & (value < segmentation["copper_value_max"])
        )
        fr4 = (
            (hue >= segmentation["fr4_hue_min"])
            & (hue <= segmentation["fr4_hue_max"])
            & (saturation >= segmentation["fr4_saturation_min"])
            & (value >= segmentation["fr4_value_min"])
        )
        ink = (
            ((hue <= segmentation["ink_hue_max"]) | (hue >= segmentation["ink_hue_min"]))
            & (saturation >= segmentation["ink_saturation_min"])
            & (value >= segmentation["ink_value_min"])
        )
    else:
        raise ConversionError(f"unsupported role: {role}")

    copper = copper & board_bool
    mask_copper = mask_copper & board_bool
    fr4 = fr4 & board_bool & ~copper
    silk = white & board_bool
    ink = ink & board_bool
    dark_max = profile.get("segmentation", {}).get("dark_value_max")
    dark = (value <= dark_max) & board_bool if dark_max is not None else np.zeros(board.shape, dtype=bool)
    return {
        "copper": copper,
        "mask_copper": mask_copper,
        "fr4": fr4,
        "silk": silk,
        "ink": ink,
        "dark": dark,
    }


def normalized_roi_mask(shape: tuple[int, int], rois: list[dict[str, Any]]) -> np.ndarray:
    height, width = shape
    mask = np.zeros(shape, dtype=bool)
    for roi in rois:
        x0 = max(0, min(width, int(np.floor(roi["x0"] * width))))
        y0 = max(0, min(height, int(np.floor(roi["y0"] * height))))
        x1 = max(x0, min(width, int(np.ceil(roi["x1"] * width))))
        y1 = max(y0, min(height, int(np.ceil(roi["y1"] * height))))
        mask[y0:y1, x0:x1] = True
    return mask


def remove_compact_specks(mask: np.ndarray, profile: dict[str, Any]) -> tuple[np.ndarray, dict[str, int]]:
    """Remove tiny compact islands and, when declared, short hairline specks; linework is retained."""
    cleanup = profile["cleanup"]
    limit = int(cleanup["compact_area_max_px"])
    max_dimension = int(cleanup["compact_max_dimension_px"])
    max_aspect = float(cleanup["compact_aspect_max"])
    # Optional second criterion: 1-2 px wide JPEG edge slivers that are still narrow but
    # too long for the compact rule. A long thin stroke exceeds the area limit and stays.
    thin_area = cleanup.get("thin_area_max_px")
    thin_dimension = cleanup.get("thin_max_dimension_px")
    count, labels, stats, _ = cv2.connectedComponentsWithStats(mask.astype(np.uint8), 8)
    cleaned = mask.copy()
    removed_components = 0
    removed_pixels = 0
    thin_removed_components = 0
    thin_removed_pixels = 0
    for label in range(1, count):
        x, y, width, height, area = map(int, stats[label])
        aspect = max(width, height) / max(1, min(width, height))
        compact = area <= limit and max(width, height) <= max_dimension and aspect < max_aspect
        hairline = (
            thin_area is not None
            and thin_dimension is not None
            and area <= int(thin_area)
            and min(width, height) <= int(thin_dimension)
        )
        if not compact and not hairline:
            continue
        cleaned[labels == label] = False
        removed_components += 1
        removed_pixels += area
        if not compact:
            thin_removed_components += 1
            thin_removed_pixels += area
    stats_report = {
        "compact_area_max_px": limit,
        "compact_max_dimension_px": max_dimension,
        "removed_components": removed_components,
        "removed_pixels": removed_pixels,
    }
    if thin_area is not None and thin_dimension is not None:
        stats_report["thin_area_max_px"] = int(thin_area)
        stats_report["thin_max_dimension_px"] = int(thin_dimension)
        stats_report["thin_removed_components"] = thin_removed_components
        stats_report["thin_removed_pixels"] = thin_removed_pixels
    return cleaned, stats_report


def apply_motif_rules(
    materials: dict[str, np.ndarray], board: np.ndarray, profile: dict[str, Any]
) -> dict[str, int]:
    """Reclassify a declared motif into the materials the physical board shows.

    A rule names the artwork class the band is drawn in, the material the band really is,
    and the material of the shapes enclosed by its outer contour. The band leaves its
    source class for the band material; the enclosed artwork leaves the silkscreen for the
    enclosed material. Roles without ``motif_rules`` are untouched. Must run before
    ``apply_profile_overrides()``, which cuts the silkscreen and assembles copper/opening.
    """
    rules = profile.get("motif_rules", [])
    if not rules:
        return {}
    band_pixels = 0
    teeth_pixels = 0
    teeth_components = 0
    for rule in rules:
        x0, y0, x1, y1 = rule["roi"]
        roi_mask = normalized_roi_mask(
            board.shape, [{"x0": x0, "y0": y0, "x1": x1, "y1": y1}]
        ) & board
        band = materials[rule["band_source"]] & roi_mask
        contours, _ = cv2.findContours(
            band.astype(np.uint8), cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE
        )
        if not contours:
            continue
        # The filled outer contour is the band's own silhouette: it stops at the band edge
        # instead of leaking into same-coloured artwork that only touches the ROI.
        filled = np.zeros(band.shape, dtype=np.uint8)
        cv2.drawContours(filled, [max(contours, key=cv2.contourArea)], -1, 1, cv2.FILLED)
        teeth = materials["silk"] & filled.astype(bool)
        components = cv2.connectedComponentsWithStats(teeth.astype(np.uint8), 8)[0] - 1
        if components < 2:
            raise ConversionError(f"motif rule {rule['name']!r} enclosed fewer than two shapes")
        mask_name = rule.get("opening_mask")
        link_half = rule.get("link_strip_half_px")
        if mask_name:
            # Restore the original teeth to the band under the registered opening.
            path = PCB_ROOT / profile["role"] / mask_name
            registered = cv2.imread(str(path), cv2.IMREAD_GRAYSCALE)
            if registered is None or registered.shape != board.shape:
                raise ConversionError(f"opening mask must match the source image dimensions: {path}")
            if np.any((registered != 0) & (registered != 255)):
                raise ConversionError(f"opening mask must be binary: {path}")
            replacement = registered == 255
            protected = materials["copper"] | materials["mask_copper"] | (materials["silk"] & ~teeth)
            if np.any(replacement & (~roi_mask | protected)):
                raise ConversionError(f"opening mask overlaps protected artwork or leaves its ROI: {path}")
            contours, _ = cv2.findContours(registered, cv2.RETR_LIST, cv2.CHAIN_APPROX_SIMPLE)
            if len(contours) != 1:
                raise ConversionError(f"opening mask must be a single solid region: {path}")
            materials["silk"] &= ~teeth
            materials[rule["band_source"]] |= teeth
            teeth = replacement
            components = 1
        elif link_half:
            # Bridge the enclosed shapes into one continuous opening: follow their deepest
            # point along the declared outward direction and keep a thin strip there. A real
            # comb keeps its teeth joined by a base; separate islands do not.
            outward = np.asarray(rule["outward"], dtype=np.float64)
            outward /= np.linalg.norm(outward)
            along = np.array([-outward[1], outward[0]])
            rows, columns = np.nonzero(filled)
            along_coord = columns * along[0] + rows * along[1]
            out_coord = columns * outward[0] + rows * outward[1]
            tooth_rows, tooth_columns = np.nonzero(teeth)
            tooth_along = tooth_columns * along[0] + tooth_rows * along[1]
            tooth_out = tooth_columns * outward[0] + tooth_rows * outward[1]
            origin = tooth_along.min()
            bins = ((tooth_along - origin) // MOTIF_LINK_SAMPLE_PX).astype(int)
            tip = np.full(bins.max() + 1, np.nan)
            for index, value in zip(bins, tooth_out):
                tip[index] = value if np.isnan(tip[index]) else max(tip[index], value)
            valid = ~np.isnan(tip)
            tip = np.interp(np.arange(tip.size), np.nonzero(valid)[0], tip[valid])
            window = min(MOTIF_LINK_SMOOTH_PX, tip.size)
            if window > 1:
                pad = np.pad(tip, (window // 2, window // 2), mode="edge")
                tip = np.convolve(pad, np.ones(window) / window, mode="valid")[: tip.size]
            band_bins = np.clip(
                ((along_coord - origin) // MOTIF_LINK_SAMPLE_PX).astype(int), 0, tip.size - 1
            )
            near_tip = np.abs(out_coord - tip[band_bins]) <= link_half
            strip = np.zeros(filled.shape, dtype=bool)
            strip[rows[near_tip], columns[near_tip]] = True
            teeth = teeth | strip
            components = cv2.connectedComponentsWithStats(teeth.astype(np.uint8), 8)[0] - 1
        # ``band_means: null`` keeps the band in the class it is drawn in: the band stays
        # resist over bare FR4, so the rule only flips the shapes the band encloses.
        if rule.get("band_means"):
            materials[rule["band_means"]] |= band
            materials[rule["band_source"]] &= ~band
        materials[rule["enclosed_white_means"]] |= teeth
        materials["silk"] &= ~teeth
        band_pixels += int(np.count_nonzero(band))
        teeth_pixels += int(np.count_nonzero(teeth))
        teeth_components += components
    return {
        "band_pixels": band_pixels,
        "teeth_pixels": teeth_pixels,
        "teeth_components": teeth_components,
    }


def apply_profile_overrides(
    layers: dict[str, np.ndarray], board: np.ndarray, profile: dict[str, Any]
) -> tuple[dict[str, np.ndarray], dict[str, Any]]:
    shape = board.shape
    roi_mask = normalized_roi_mask(shape, profile.get("component_rois", []))
    roi_mask &= board
    metal = layers["copper"].copy()
    mask_copper = layers["mask_copper"].copy()
    fr4 = layers["fr4"].copy()
    silk = layers["silk"].copy()
    ink = layers["ink"].copy()

    if np.any(roi_mask):
        # A known package is removed as a whole object: the artwork underneath
        # is a continuous exposed-metal facet, not merely a silk exclusion.
        metal[roi_mask] = True
        mask_copper[roi_mask] = False
        fr4[roi_mask] = False
        silk[roi_mask] = False
        ink[roi_mask] = False

    fixed_samples = []
    for sample in profile.get("fixed_samples_px", []):
        x, y = map(int, sample)
        if not (0 <= x < shape[1] and 0 <= y < shape[0]):
            raise ConversionError(f"fixed sample outside source: {(x, y)}")
        inside = bool(board[y, x])
        if not inside:
            raise ConversionError(f"fixed sample outside board: {(x, y)}")
        fixed_samples.append({"x": x, "y": y, "inside_board": inside})

    # Bare metal stays exposed; mask-coloured copper adds copper beneath the
    # soldermask. Only bare metal and open FR4 form the soldermask opening.
    fr4 &= ~(metal | mask_copper)
    copper = (metal | mask_copper) & ~fr4 & board
    opening = (metal | fr4) & board
    silk &= ~opening
    result = {
        "copper": copper,
        "metal": metal & board,
        "opening": opening,
        "silk": silk & board,
        "fr4": fr4 & board,
        "ink": ink & board,
        "dark": layers.get("dark", np.zeros(shape, dtype=bool)) & board,
    }
    for sample in fixed_samples:
        x, y = sample["x"], sample["y"]
        sample["fr4"] = bool(result["fr4"][y, x])
        sample["soldermask_opening"] = bool(result["opening"][y, x])
        sample["copper"] = bool(result["copper"][y, x])
        sample["silk"] = bool(result["silk"][y, x])
    return result, {
        "roi_count": len(profile.get("component_rois", [])),
        "roi_pixels": int(np.count_nonzero(roi_mask)),
        "fixed_samples": fixed_samples,
    }


def layer_masks_by_name(layer_masks: dict[str, np.ndarray]) -> dict[str, np.ndarray]:
    return {name: layer_masks[key] for name, key in LAYER_MASK_KEYS.items()}


VECTOR_TRACE = {
    "engine": "Potrace",
    "source": "https://potrace.sourceforge.net/potrace.pdf (Peter Selinger, Potrace: a polygon-based tracing algorithm)",
    "version": "1.16",
    "turdsize": 0,
    "alphamax": 0.8,
    "opttolerance_px": 0.2,
    "turnpolicy": "black",
    "backend": "geojson",
    "coordinate_system": "mask pixel edges, origin at mask top-left, x right, y down",
    "turnpolicy_note": (
        "--turnpolicy black resolves ambiguous diagonal connections toward foreground. The default "
        "(minority) splits a diagonally-connected silhouette into stray sliver rings that do not "
        "exist in the mask: reimu 01_Edge_Cuts went from 1 mask component to 10 rings."
    ),
    "dxf_polyline_note": (
        "DXF is written as LWPOLYLINE through the same GeoJSON ring vertices as the SVG path; "
        "the only loss is Potrace's fixed output tessellation, not a chosen chord tolerance."
    ),
    "tessellation_note": (
        "The GeoJSON backend emits Potrace's fitted curves as a fixed polygon at 1/10 px "
        "coordinate quantization (--unit default 10). --opttolerance 0.2 px is the curve "
        "optimization threshold inside the fit, not a geometric error guarantee for the "
        "exported polyline. No sub-pixel shape recovery is claimed."
    ),
}

POTRACE_UNIT_DIVISOR = 10.0
# One-pixel sampling plus a long moving average: a coarser (e.g. 5 px) bin makes the link
# strip's edge jump one pixel every few pixels, and Potrace keeps those jumps as corners
# because they exceed its optimisation tolerance. Sampled at 1 px and smoothed, the strip
# edge is a diagonal the fit can turn into a straight line.
MOTIF_LINK_SAMPLE_PX = 1
MOTIF_LINK_SMOOTH_PX = 41


def vector_loops(mask: np.ndarray, offset_x: int, offset_y: int) -> list[list[tuple[float, float]]]:
    """Fit closed boundaries with Potrace, returned in mask pixel-edge coordinates.

    Potrace's GeoJSON backend reports x at pixel edges and y as ``height - y_image``
    (Y grows upward). Both are converted back here so callers receive coordinates in
    the mask's own pixel space: x in ``[0, width]``, y in ``[0, height]``.
    """
    executable = shutil.which("potrace")
    if executable is None:
        raise ConversionError("Potrace is required for smooth vector export (install potrace)")
    height, width = mask.shape
    with tempfile.TemporaryDirectory(prefix="pcb-vector-") as temp:
        root = Path(temp)
        bitmap = root / "mask.pgm"
        output = root / "loops.geojson"
        pixels = np.where(mask, 0, 255).astype(np.uint8)
        with bitmap.open("wb") as stream:
            stream.write(f"P5\n{width} {height}\n255\n".encode("ascii"))
            stream.write(pixels.tobytes())
        command = [
            executable, "--backend", "geojson",
            "--turdsize", str(VECTOR_TRACE["turdsize"]),
            "--alphamax", str(VECTOR_TRACE["alphamax"]),
            "--opttolerance", str(VECTOR_TRACE["opttolerance_px"]),
            "--turnpolicy", str(VECTOR_TRACE["turnpolicy"]),
            "--output", str(output), str(bitmap),
        ]
        try:
            subprocess.run(command, check=True, capture_output=True, text=True)
            data = json.loads(output.read_text(encoding="utf-8"))
        except (subprocess.CalledProcessError, OSError, json.JSONDecodeError) as exc:
            raise ConversionError(f"Potrace vectorization failed: {exc}") from exc
    loops: list[list[tuple[float, float]]] = []
    for feature in data.get("features", []):
        geometry = feature.get("geometry", {})
        polygons = geometry.get("coordinates", []) if geometry.get("type") == "Polygon" else []
        for ring in polygons:
            points = [
                (float(x) - offset_x, height - float(y) - offset_y)
                for x, y in ring
            ]
            if len(points) >= 4:
                if points[-1] == points[0]:
                    points.pop()
                loops.append(points)
    return loops


def contour_path_data(mask: np.ndarray, offset_x: int, offset_y: int) -> str:
    """Serialize fitted loops; even-odd fill preserves nested holes."""
    chunks: list[str] = []
    for points in vector_loops(mask, offset_x, offset_y):
        commands = [f"M {points[0][0]:.4f} {points[0][1]:.4f}"]
        commands.extend(f"L {x:.4f} {y:.4f}" for x, y in points[1:])
        commands.append("Z")
        chunks.append(" ".join(commands))
    return " ".join(chunks)


def normalization(board: np.ndarray, max_size_mm: float) -> dict[str, Any]:
    nonzero = cv2.findNonZero(board.astype(np.uint8))
    if nonzero is None:
        raise ConversionError("cannot normalize an empty board")
    x, y, width, height = map(int, cv2.boundingRect(nonzero))
    scale = max_size_mm / float(max(width, height))
    return {
        "board_bbox_px": {"x": x, "y": y, "width": width, "height": height},
        "viewbox": f"0 0 {width} {height}",
        "width_mm": width * scale,
        "height_mm": height * scale,
        "scale_mm_per_px": max_size_mm / float(max(width, height)),
        "max_size_mm": max_size_mm,
        "normalization_status": "normalized from artwork board bbox; not a physical measurement",
    }


def save_svgs(
    layer_masks: dict[str, np.ndarray], output_dir: Path, svg_info: dict[str, Any]
) -> list[str]:
    svg_dir = output_dir / "svg"
    svg_dir.mkdir(parents=True, exist_ok=True)
    bbox = svg_info["board_bbox_px"]
    viewbox = svg_info["viewbox"]
    paths: list[str] = []
    for name, mask in layer_masks_by_name(layer_masks).items():
        d = contour_path_data(mask, bbox["x"], bbox["y"])
        svg = (
            '<?xml version="1.0" encoding="UTF-8"?>\n'
            f'<svg xmlns="http://www.w3.org/2000/svg" width="{svg_info["width_mm"]:.6f}mm" '
            f'height="{svg_info["height_mm"]:.6f}mm" viewBox="{viewbox}" '
            'preserveAspectRatio="xMidYMid meet">\n'
            f'  <title>{name}</title>\n'
            '  <path fill="#FFFFFF" fill-rule="evenodd" clip-rule="evenodd" d="'
            f'{d}"/>\n'
            '</svg>\n'
        )
        path = svg_dir / f"{name}.svg"
        path.write_text(svg, encoding="utf-8")
        paths.append(f"svg/{name}.svg")
    return paths


def dxf_document(
    layers: dict[str, list[list[tuple[float, float]]]], svg_info: dict[str, Any]
) -> str:
    """Build a deterministic ASCII R2000 DXF containing closed boundary loops."""
    scale = svg_info["scale_mm_per_px"]
    bbox = svg_info["board_bbox_px"]
    height = bbox["height"]
    minimum_x = 0.0
    minimum_y = 0.0
    maximum_x = bbox["width"] * scale
    maximum_y = bbox["height"] * scale
    entity_count = sum(len(loop) >= 3 for loops in layers.values() for loop in loops)
    reserved_handles = {
        0x02, 0x05, 0x09,
        0x14, 0x15, 0x16,
        0x1F, 0x20, 0x23, 0x24, 0x25, 0x26,
        *range(0x30, 0x31 + len(layers)),
    }
    entity_handle_start = 0x100
    max_entity_handle = entity_handle_start + entity_count - 1 if entity_count else 0
    max_handle = max(max(reserved_handles), max_entity_handle)
    handseed = max_handle + 1
    lines = [
        "0", "SECTION", "2", "HEADER",
        "9", "$ACADVER", "1", "AC1015",
        "9", "$HANDSEED", "5", f"{handseed:X}",
        "9", "$DWGCODEPAGE", "3", "UTF-8",
        "9", "$INSUNITS", "70", "4",
        "9", "$MEASUREMENT", "70", "1",
        "9", "$EXTMIN", "10", f"{minimum_x:.9f}", "20", f"{minimum_y:.9f}", "30", "0.0",
        "9", "$EXTMAX", "10", f"{maximum_x:.9f}", "20", f"{maximum_y:.9f}", "30", "0.0",
        "0", "ENDSEC",
        "0", "SECTION", "2", "TABLES",
        "0", "TABLE", "2", "LTYPE", "5", "5", "330", "0", "100", "AcDbSymbolTable", "70", "3",
    ]
    for handle, (name, description) in enumerate(
        (("BYBLOCK", ""), ("BYLAYER", ""), ("CONTINUOUS", "Solid line")), start=0x14
    ):
        lines.extend((
            "0", "LTYPE", "5", f"{handle:X}", "330", "5",
            "100", "AcDbSymbolTableRecord", "100", "AcDbLinetypeTableRecord",
            "2", name, "70", "0", "3", description, "72", "65", "73", "0", "40", "0.0",
        ))
    lines.extend((
        "0", "ENDTAB", "0", "TABLE", "2", "LAYER", "5", "2", "330", "0",
        "100", "AcDbSymbolTable", "70", str(len(layers) + 1),
        "0", "LAYER", "5", "30", "330", "2",
        "100", "AcDbSymbolTableRecord", "100", "AcDbLayerTableRecord",
        "2", "0", "70", "0", "62", "7", "6", "CONTINUOUS",
    ))
    for index, name in enumerate(layers, start=1):
        lines.extend((
            "0", "LAYER", "5", f"{0x30 + index:X}", "330", "2",
            "100", "AcDbSymbolTableRecord", "100", "AcDbLayerTableRecord",
            "2", name, "70", "0", "62", str(index), "6", "CONTINUOUS",
        ))
    lines.extend((
        "0", "ENDTAB",
        "0", "TABLE", "2", "BLOCK_RECORD", "5", "9", "330", "0",
        "100", "AcDbSymbolTable", "70", "2",
        "0", "BLOCK_RECORD", "5", "1F", "330", "9", "100", "AcDbSymbolTableRecord",
        "100", "AcDbBlockTableRecord", "2", "*Model_Space", "70", "0", "280", "1", "281", "0",
        "0", "BLOCK_RECORD", "5", "20", "330", "9", "100", "AcDbSymbolTableRecord",
        "100", "AcDbBlockTableRecord", "2", "*Paper_Space", "70", "0", "280", "1", "281", "0",
        "0", "ENDTAB",
        "0", "ENDSEC",
        "0", "SECTION", "2", "BLOCKS",
        "0", "BLOCK", "5", "23", "330", "1F", "100", "AcDbEntity", "8", "0",
        "100", "AcDbBlockBegin", "2", "*Model_Space", "70", "0", "10", "0.0", "20", "0.0", "30", "0.0",
        "3", "*Model_Space", "1", "",
        "0", "ENDBLK", "5", "24", "330", "1F", "100", "AcDbEntity", "8", "0", "100", "AcDbBlockEnd",
        "0", "BLOCK", "5", "25", "330", "20", "100", "AcDbEntity", "8", "0",
        "100", "AcDbBlockBegin", "2", "*Paper_Space", "70", "0", "10", "0.0", "20", "0.0", "30", "0.0",
        "3", "*Paper_Space", "1", "",
        "0", "ENDBLK", "5", "26", "330", "20", "100", "AcDbEntity", "8", "0", "100", "AcDbBlockEnd",
        "0", "ENDSEC",
        "0", "SECTION", "2", "ENTITIES",
    ))
    handle = entity_handle_start - 1
    for name, loops in layers.items():
        for loop in loops:
            if len(loop) < 3:
                continue
            handle += 1
            lines.extend((
                "0", "LWPOLYLINE", "5", f"{handle:X}", "330", "1F",
                "100", "AcDbEntity", "8", name, "100", "AcDbPolyline",
                "90", str(len(loop)), "70", "1",
            ))
            for x, y in loop:
                lines.extend((
                    "10", f"{x * scale:.9f}",
                    "20", f"{(height - y) * scale:.9f}",
                ))
    lines.extend(("0", "ENDSEC", "0", "EOF", ""))
    return "\n".join(lines)


def save_dxf(
    layer_masks: dict[str, np.ndarray], output_dir: Path, svg_info: dict[str, Any]
) -> list[str]:
    dxf_dir = output_dir / "dxf"
    dxf_dir.mkdir(parents=True, exist_ok=True)
    bbox = svg_info["board_bbox_px"]
    loops = {
        name: vector_loops(mask, bbox["x"], bbox["y"])
        for name, mask in layer_masks_by_name(layer_masks).items()
    }
    paths: list[str] = []
    for name, layer_loops in loops.items():
        path = dxf_dir / f"{name}.dxf"
        path.write_text(dxf_document({name: layer_loops}, svg_info), encoding="ascii", newline="\n")
        paths.append(f"dxf/{path.name}")
    merged = dxf_dir / "PCB_ART_ALL_LAYERS.dxf"
    merged.write_text(dxf_document(loops, svg_info), encoding="ascii", newline="\n")
    paths.append(f"dxf/{merged.name}")
    return paths


def save_binary_layers(layer_masks: dict[str, np.ndarray], output_dir: Path) -> list[str]:
    layer_dir = output_dir / "layers"
    layer_dir.mkdir(parents=True, exist_ok=True)
    by_name = layer_masks_by_name(layer_masks)
    paths: list[str] = []
    for name, mask in by_name.items():
        path = layer_dir / f"{name}.png"
        if not cv2.imwrite(str(path), mask.astype(np.uint8) * 255):
            raise ConversionError(f"failed to write {path}")
        paths.append(f"layers/{name}.png")
    return paths


def composite_image(
    layer_masks: dict[str, np.ndarray], profile: dict[str, Any]
) -> np.ndarray:
    board = layer_masks["edge"]
    palette = profile["palette"]
    base = np.array(palette["base"], dtype=np.uint8)
    rgb = np.empty((*board.shape, 3), dtype=np.uint8)
    rgb[:] = base
    rgb[layer_masks["fr4"]] = palette["fr4"]
    rgb[layer_masks["metal"]] = palette["copper"]
    rgb[layer_masks["silk"]] = palette["silk"]
    ink = layer_masks["ink"] & board & ~layer_masks["opening"] & ~layer_masks["silk"]
    rgb[ink] = palette["ink"]
    dark = layer_masks.get("dark", np.zeros(board.shape, dtype=bool))
    dark = dark & board & ~layer_masks["opening"] & ~layer_masks["silk"] & ~ink
    if "dark" in palette:
        rgb[dark] = palette["dark"]
    alpha = (board.astype(np.uint8) * 255)[:, :, None]
    rgba = np.concatenate((rgb, alpha), axis=2)
    return rgba


def fit_bgr(image: np.ndarray, width: int, height: int, background: tuple[int, int, int]) -> np.ndarray:
    if image.ndim == 2:
        image = cv2.cvtColor(image, cv2.COLOR_GRAY2BGR)
    elif image.shape[2] == 4:
        bgr = image[:, :, :3].astype(np.float32)
        alpha = image[:, :, 3:4].astype(np.float32) / 255.0
        background_array = np.full_like(bgr, background, dtype=np.float32)
        image = np.clip(bgr * alpha + background_array * (1.0 - alpha), 0, 255).astype(np.uint8)
    scale = min(width / image.shape[1], height / image.shape[0])
    resized = cv2.resize(
        image,
        (max(1, int(round(image.shape[1] * scale))), max(1, int(round(image.shape[0] * scale)))),
        interpolation=cv2.INTER_AREA,
    )
    canvas = np.full((height, width, 3), background, dtype=np.uint8)
    y = (height - resized.shape[0]) // 2
    x = (width - resized.shape[1]) // 2
    canvas[y : y + resized.shape[0], x : x + resized.shape[1]] = resized
    return canvas


def save_montage(layer_masks: dict[str, np.ndarray], rgba: np.ndarray, profile: dict[str, Any], output_dir: Path) -> str:
    names = [*LAYER_NAMES, "00_Composite"]
    width, height = 420, 560
    canvas = np.full((height * 3, width * 2, 3), (38, 42, 48), dtype=np.uint8)
    palette = profile["palette"]
    previews: dict[str, np.ndarray] = {
        "01_Edge_Cuts": np.where(layer_masks["edge"][..., None], np.array(palette["silk"], dtype=np.uint8), 38),
        "02_Top_Copper": np.where(layer_masks["copper"][..., None], np.array(palette["copper"], dtype=np.uint8), 38),
        "03_Top_SolderMask": np.where(layer_masks["opening"][..., None], np.array(palette["fr4"], dtype=np.uint8), 38),
        "04_Top_Silkscreen": np.where(layer_masks["silk"][..., None], np.array(palette["silk"], dtype=np.uint8), 38),
        "05_FR4_Openings": np.where(layer_masks["fr4"][..., None], np.array(palette["fr4"], dtype=np.uint8), 38),
    }
    composite_bgr = rgba[:, :, [2, 1, 0, 3]]
    for index, name in enumerate(names):
        row, column = divmod(index, 2)
        x0, y0 = column * width, row * height
        cv2.putText(canvas, name, (x0 + 14, y0 + 28), cv2.FONT_HERSHEY_SIMPLEX, 0.65, (235, 238, 242), 1, cv2.LINE_AA)
        image = composite_bgr if name == "00_Composite" else previews[name]
        tile = fit_bgr(image, width - 28, height - 46, (38, 42, 48))
        canvas[y0 + 38 : y0 + 38 + tile.shape[0], x0 + 14 : x0 + 14 + tile.shape[1]] = tile
    path = output_dir / "layers_montage.png"
    if not cv2.imwrite(str(path), canvas):
        raise ConversionError(f"failed to write {path}")
    return "layers_montage.png"


VECTOR_REVIEW_PANEL_PX = 200
VECTOR_REVIEW_SCALE = 3
VECTOR_REVIEW_MAX_REGIONS = 4
VECTOR_REVIEW_LINE_PX = 2
VECTOR_REVIEW_RED = (60, 60, 235)
VECTOR_REVIEW_BLUE = (235, 130, 20)


def circular_landmarks(mask: np.ndarray, min_area: float) -> list[tuple[int, int]]:
    """Centres of near-circular features, largest first (curved-boundary test targets)."""
    contours, _ = cv2.findContours(mask.astype(np.uint8), cv2.RETR_LIST, cv2.CHAIN_APPROX_SIMPLE)
    found: list[tuple[float, int, int]] = []
    for contour in contours:
        area = cv2.contourArea(contour)
        if area < min_area:
            continue
        perimeter = cv2.arcLength(contour, True)
        circularity = 4.0 * np.pi * area / (perimeter * perimeter) if perimeter else 0.0
        if circularity >= 0.70:
            x, y, width, height = cv2.boundingRect(contour)
            found.append((area, x + width // 2, y + height // 2))
    found.sort(reverse=True)
    return [(x, y) for _, x, y in found]


def extreme_landmarks(mask: np.ndarray) -> list[tuple[int, int]]:
    """Points at the outermost extent of the artwork (sharp-corner test targets)."""
    rows, columns = np.nonzero(mask)
    if rows.size == 0:
        return []
    points = [
        (int(columns[rows == rows.min()].mean()), int(rows.min())),
        (int(columns[rows == rows.max()].mean()), int(rows.max())),
        (int(columns.min()), int(rows[columns == columns.min()].mean())),
        (int(columns.max()), int(rows[columns == columns.max()].mean())),
    ]
    return points


def review_regions(
    layer_masks: dict[str, np.ndarray], bbox: dict[str, int], limit: int
) -> list[tuple[str, int, int, int, int]]:
    """Collect crops that contain real boundaries: detected circular features and outer extrema.

    Every candidate is validated to contain both foreground and background plus enough boundary
    pixels, so a crop can never land on solid fills (a blank review panel).
    """
    width, height = bbox["width"], bbox["height"]
    side = min(VECTOR_REVIEW_PANEL_PX, width, height)
    regions: list[tuple[str, int, int, int, int]] = []
    for name in LAYER_NAMES:
        if len(regions) >= limit:
            break
        mask = layer_masks[LAYER_MASK_KEYS[name]]
        board_mask = mask[bbox["y"] : bbox["y"] + height, bbox["x"] : bbox["x"] + width]
        if not np.any(board_mask):
            continue
        taken = 0
        points = circular_landmarks(board_mask, min_area=max(120.0, width * height * 0.0006))[:2]
        points += extreme_landmarks(board_mask)[:2]
        for cx, cy in points:
            if len(regions) >= limit or taken >= 2:
                break
            x0 = int(np.clip(cx - side // 2, 0, max(0, width - side)))
            y0 = int(np.clip(cy - side // 2, 0, max(0, height - side)))
            x1, y1 = min(width, x0 + side), min(height, y0 + side)
            if any(
                abs((x0 + x1) / 2 - (e[1] + e[3]) / 2) < side * 0.6
                and abs((y0 + y1) / 2 - (e[2] + e[4]) / 2) < side * 0.6
                for e in regions
            ):
                continue
            crop = mask[bbox["y"] + y0 : bbox["y"] + y1, bbox["x"] + x0 : bbox["x"] + x1]
            coverage = float(np.count_nonzero(crop)) / crop.size
            if not 0.10 <= coverage <= 0.90:
                continue
            edges = cv2.Canny(crop.astype(np.uint8) * 255, 50, 150) > 0
            if float(np.count_nonzero(edges)) / crop.size < 0.015:
                continue
            regions.append((name, x0, y0, x1, y1))
            taken += 1
    return regions


def review_panel(
    mask: np.ndarray, region: tuple[str, int, int, int, int]
) -> tuple[np.ndarray, int, int]:
    """Render one crop: raster base, raw pixel contours in red, Potrace loops in blue."""
    _, x0, y0, x1, y1 = region
    crop = mask[y0:y1, x0:x1].astype(np.uint8)
    canvas = cv2.cvtColor((crop * 90 + 40).astype(np.uint8), cv2.COLOR_GRAY2BGR)
    canvas = cv2.resize(
        canvas, None, fx=VECTOR_REVIEW_SCALE, fy=VECTOR_REVIEW_SCALE, interpolation=cv2.INTER_NEAREST
    )
    # cv2 contour vertices sit on pixel centres; Potrace reports pixel edges. The half-pixel
    # shift makes the red/blue overlay compare the same boundary instead of a fixed offset.
    raw, _ = cv2.findContours(crop, cv2.RETR_LIST, cv2.CHAIN_APPROX_SIMPLE)
    red_points = 0
    for contour in raw:
        points = (contour.reshape(-1, 2).astype(np.float64) + 0.5) * VECTOR_REVIEW_SCALE
        red_points += len(points)
        cv2.polylines(canvas, [np.round(points).astype(np.int32)], True, VECTOR_REVIEW_RED, VECTOR_REVIEW_LINE_PX, cv2.LINE_8)
    blue_points = 0
    for loop in vector_loops(mask[y0:y1, x0:x1], 0, 0):
        points = np.asarray(loop, dtype=np.float64) * VECTOR_REVIEW_SCALE
        blue_points += len(points)
        cv2.polylines(canvas, [np.round(points).astype(np.int32)], True, VECTOR_REVIEW_BLUE, VECTOR_REVIEW_LINE_PX, cv2.LINE_8)
    return canvas, red_points, blue_points


def save_vector_review(
    layer_masks: dict[str, np.ndarray], profile: dict[str, Any], output_dir: Path, svg_info: dict[str, Any]
) -> str:
    """Write a real contour comparison: raster staircase (red) vs Potrace loops (blue)."""
    bbox = svg_info["board_bbox_px"]
    panels: list[tuple[tuple[str, int, int, int, int], np.ndarray]] = []
    for region in review_regions(layer_masks, bbox, VECTOR_REVIEW_MAX_REGIONS):
        name, x0, y0, x1, y1 = region
        mask = layer_masks[LAYER_MASK_KEYS[name]][bbox["y"] : bbox["y"] + bbox["height"], bbox["x"] : bbox["x"] + bbox["width"]]
        panel, red_points, blue_points = review_panel(mask, region)
        if red_points < 40 or blue_points < 20:
            continue
        panels.append((region, panel))
    if not panels:
        raise ConversionError("vector review found no boundary region to render")
    width = panels[0][1].shape[1]
    height = panels[0][1].shape[0]
    columns = min(2, len(panels))
    rows = (len(panels) + columns - 1) // columns
    header = 52
    canvas = np.full(
        (rows * (height + 36) + header, columns * (width + 14) + 14, 3), 245, dtype=np.uint8
    )
    cv2.putText(
        canvas,
        f"RED = raw pixel contour (cv2)   BLUE = Potrace GeoJSON loop   same crop, x{VECTOR_REVIEW_SCALE} zoom",
        (14, 24), cv2.FONT_HERSHEY_SIMPLEX, 0.52, (25, 25, 25), 1, cv2.LINE_AA,
    )
    for index, (region, panel) in enumerate(panels):
        row, column = divmod(index, columns)
        x = 14 + column * (width + 14)
        y = header + row * (height + 36)
        canvas[y : y + height, x : x + width] = panel
        name, x0, y0, x1, y1 = region
        cv2.putText(
            canvas, f"{name}  crop x{x0} y{y0}  {x1 - x0}x{y1 - y0}px",
            (x + 2, y - 10), cv2.FONT_HERSHEY_SIMPLEX, 0.44, (25, 25, 25), 1, cv2.LINE_AA,
        )
    path = output_dir / "vector_review.png"
    if not cv2.imwrite(str(path), canvas):
        raise ConversionError(f"failed to write {path}")
    return "vector_review.png"




HEM_REVIEW_SCALE = 2


def save_cirno_hem_review(
    layers: dict[str, np.ndarray], previous_silk: np.ndarray | None,
    profile: dict[str, Any], output_dir: Path,
) -> str | None:
    """Show the hem ROI before and after the motif rule: silk triangles versus bare FR4."""
    rules = profile.get("motif_rules", [])
    if profile["role"] != "cirno" or not rules or previous_silk is None:
        return None
    x0, y0, x1, y1 = rules[0]["roi"]
    roi_mask = normalized_roi_mask(
        layers["edge"].shape, [{"x0": x0, "y0": y0, "x1": x1, "y1": y1}]
    )
    points = cv2.findNonZero(roi_mask.astype(np.uint8))
    if points is None:
        return None
    x, y, width, height = cv2.boundingRect(points)
    palette = profile["palette"]
    background = (38, 42, 48)
    fr4_color = tuple(int(channel) for channel in reversed(palette["fr4"]))
    silk_color = tuple(int(channel) for channel in reversed(palette["silk"]))
    before = np.full((height, width, 3), background, dtype=np.uint8)
    before[previous_silk[y : y + height, x : x + width]] = silk_color
    after = np.full((height, width, 3), background, dtype=np.uint8)
    after[layers["fr4"][y : y + height, x : x + width]] = fr4_color
    after[layers["silk"][y : y + height, x : x + width]] = silk_color
    before = cv2.resize(
        before, None, fx=HEM_REVIEW_SCALE, fy=HEM_REVIEW_SCALE, interpolation=cv2.INTER_NEAREST
    )
    after = cv2.resize(
        after, None, fx=HEM_REVIEW_SCALE, fy=HEM_REVIEW_SCALE, interpolation=cv2.INTER_NEAREST
    )
    gap = 12
    header = 56
    footer = 28
    panel_width, panel_height = before.shape[1], before.shape[0]
    text = (30, 34, 40)
    canvas = np.full(
        (header + panel_height + footer, panel_width * 2 + gap * 3, 3), (232, 234, 237), dtype=np.uint8
    )
    before_x = gap
    after_x = panel_width + gap * 2
    cv2.putText(
        canvas, "BEFORE: 04_Top_Silkscreen (motif rule disabled)",
        (before_x, 22), cv2.FONT_HERSHEY_SIMPLEX, 0.55, text, 1, cv2.LINE_AA,
    )
    cv2.putText(
        canvas, "AFTER: 05_FR4_Openings (olive) + 04_Top_Silkscreen (white)",
        (after_x, 22), cv2.FONT_HERSHEY_SIMPLEX, 0.55, text, 1, cv2.LINE_AA,
    )
    cv2.putText(
        canvas, f"hem ROI x{x} y{y} {width}x{height}px, x{HEM_REVIEW_SCALE} zoom",
        (before_x, 44), cv2.FONT_HERSHEY_SIMPLEX, 0.45, text, 1, cv2.LINE_AA,
    )
    cv2.putText(
        canvas, "registered hem opening (olive)",
        (after_x, 44), cv2.FONT_HERSHEY_SIMPLEX, 0.45, text, 1, cv2.LINE_AA,
    )
    canvas[header : header + panel_height, before_x : before_x + panel_width] = before
    canvas[header : header + panel_height, after_x : after_x + panel_width] = after
    cv2.putText(
        canvas,
        "Cirno skirt hem: olive shows exposed FR4 and white shows silkscreen.",
        (gap, header + panel_height + 19), cv2.FONT_HERSHEY_SIMPLEX, 0.42, text, 1, cv2.LINE_AA,
    )
    path = output_dir / "hem_review.png"
    if not cv2.imwrite(str(path), canvas):
        raise ConversionError(f"failed to write {path}")
    return "hem_review.png"


def save_cirno_review(source: np.ndarray, rgba: np.ndarray, profile: dict[str, Any], output_dir: Path) -> str | None:
    if profile["role"] != "cirno" or not profile.get("component_rois"):
        return None
    height, width = source.shape[:2]
    roi_mask = normalized_roi_mask((height, width), profile["component_rois"])
    points = cv2.findNonZero(roi_mask.astype(np.uint8))
    if points is None:
        return None
    x, y, w, h = cv2.boundingRect(points)
    margin = max(12, int(round(max(w, h) * 0.06)))
    x0, y0 = max(0, x - margin), max(0, y - margin)
    x1, y1 = min(width, x + w + margin), min(height, y + h + margin)
    before = source[y0:y1, x0:x1]
    after = rgba[y0:y1, x0:x1][:, :, [2, 1, 0, 3]]
    tile_width, tile_height = 600, 600
    canvas = np.full((tile_height, tile_width * 2, 3), (232, 234, 237), dtype=np.uint8)
    cv2.putText(canvas, "BEFORE SOURCE", (18, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.75, (30, 34, 40), 2, cv2.LINE_AA)
    cv2.putText(canvas, "AFTER ROI RESTORE", (tile_width + 18, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.75, (30, 34, 40), 2, cv2.LINE_AA)
    before_tile = fit_bgr(before, tile_width - 24, tile_height - 54, (232, 234, 237))
    after_tile = fit_bgr(after, tile_width - 24, tile_height - 54, (232, 234, 237))
    canvas[44 : 44 + before_tile.shape[0], 12 : 12 + before_tile.shape[1]] = before_tile
    canvas[44 : 44 + after_tile.shape[0], tile_width + 12 : tile_width + 12 + after_tile.shape[1]] = after_tile
    path = output_dir / "review.png"
    if not cv2.imwrite(str(path), canvas):
        raise ConversionError(f"failed to write {path}")
    return "review.png"


def validate(
    layer_masks: dict[str, np.ndarray], profile: dict[str, Any], svg_info: dict[str, Any], roi_info: dict[str, Any]
) -> dict[str, Any]:
    board = layer_masks["edge"]
    count, _, _, _ = cv2.connectedComponentsWithStats(board.astype(np.uint8), 8)
    contours, hierarchy = cv2.findContours(board.astype(np.uint8), cv2.RETR_CCOMP, cv2.CHAIN_APPROX_SIMPLE)
    holes = 0 if hierarchy is None else int(np.count_nonzero(hierarchy[0, :, 3] >= 0))
    masks = [layer_masks[key] for key in ("edge", "copper", "opening", "silk", "fr4")]
    binary = all(set(np.unique(mask.astype(np.uint8)).tolist()) <= {0, 1} for mask in masks)
    checks: dict[str, bool] = {
        "binary_masks": binary,
        "same_dimensions": len({mask.shape for mask in masks}) == 1,
        "board_single_component": count == 2,
        "board_has_no_holes": holes == 0,
    }
    # The copper layer carries mask-covered copper outside the opening, so the
    # old "copper is a subset of the opening" contract is gone for every role.
    # These checks state the replacement semantics; the roles without a
    # mask-covered class satisfy them trivially because metal == copper there.
    checks["metal_subset_of_copper"] = not np.any(layer_masks["metal"] & ~layer_masks["copper"])
    checks["copper_disjoint_from_fr4"] = not np.any(layer_masks["copper"] & layer_masks["fr4"])
    checks["opening_equals_exposed"] = np.array_equal(
        layer_masks["opening"], layer_masks["metal"] | layer_masks["fr4"]
    )
    checks.update({
        "fr4_subset_of_opening": not np.any(layer_masks["fr4"] & ~layer_masks["opening"]),
        "silk_does_not_overlap_opening": not np.any(layer_masks["silk"] & layer_masks["opening"]),
        "svg_max_dimension_bounded": max(svg_info["width_mm"], svg_info["height_mm"]) <= svg_info["max_size_mm"] + 1e-8,
    })
    fixed = []
    for sample in roi_info["fixed_samples"]:
        x, y = sample["x"], sample["y"]
        sample["copper"] = bool(layer_masks["copper"][y, x])
        sample["silk"] = bool(layer_masks["silk"][y, x])
        sample["fr4"] = bool(layer_masks["fr4"][y, x])
        sample["opening"] = bool(layer_masks["opening"][y, x])
        sample["passed"] = sample["inside_board"] and sample["fr4"] and sample["opening"] and not sample["copper"] and not sample["silk"]
        fixed.append(sample)
    if fixed:
        checks["fixed_samples_pass"] = all(sample["passed"] for sample in fixed)
    roi_report = {
        "component_roi_count": roi_info["roi_count"],
        "component_roi_pixels": roi_info["roi_pixels"],
        "component_roi_no_fr4": True,
        "component_roi_no_silk": True,
        "component_roi_copper": True,
    }
    if profile.get("component_rois"):
        roi_mask = normalized_roi_mask(board.shape, profile["component_rois"]) & board
        roi_report["component_roi_no_fr4"] = not np.any(layer_masks["fr4"] & roi_mask)
        roi_report["component_roi_no_silk"] = not np.any(layer_masks["silk"] & roi_mask)
        roi_report["component_roi_copper"] = bool(np.all(layer_masks["copper"][roi_mask]))
        checks["component_rois_restore_copper"] = all(roi_report.values())
    failed = [name for name, passed in checks.items() if not passed]
    if failed:
        raise ConversionError("validation failed: " + ", ".join(failed))
    return {
        "checks": checks,
        "vectorization": {
            **VECTOR_TRACE,
            "layer_loops": {
                name: len(loops)
                for name, loops in (
                    (name, vector_loops(mask, 0, 0))
                    for name, mask in layer_masks_by_name(layer_masks).items()
                )
            },
        },
        "component_roi_validation": roi_report,
        "fixed_samples": fixed,
        "board_component_count": count - 1,
        "board_hole_count": holes,
        "layer_pixel_counts": {
            key: int(np.count_nonzero(value))
            for key, value in layer_masks.items()
            if key != "ink"
        },
        "svg_normalization": svg_info,
    }


def write_metadata(
    profile: dict[str, Any], output_dir: Path, source: Path, image: np.ndarray,
    svg_paths: list[str], dxf_paths: list[str], png_paths: list[str],
    montage: str, review: str | None, hem_review: str | None,
    validation: dict[str, Any], cleanup: dict[str, Any], roi_info: dict[str, Any],
    motif_info: dict[str, int],
) -> None:
    role_root = PCB_ROOT / profile["role"]
    layer_semantics = {
        "edge_cuts": "solid board silhouette",
        "top_copper": (
            "visible exposed-metal artwork plus copper under soldermask "
            "(mask-coloured artwork regions); hidden copper routing is still not represented"
        ),
        "top_soldermask": "union of exposed metal and exposed FR4 (the soldermask opening)",
        "top_silkscreen": "white artwork mask, disjoint from openings",
        "fr4_openings": "visible FR4 artwork openings",
        "positive_mask": "white/255 pixels are included; black/0 pixels are excluded",
    }
    motif_metadata: dict[str, Any] = {}
    if motif_info:
        motif_metadata["motif_rules"] = {
            "mechanism": (
                "profile ROIs reclassify a drawn motif: ``band_means`` moves the band to its real "
                "material (null keeps the drawn class, i.e. resist over bare FR4), and enclosed "
                "silkscreen shapes move to ``enclosed_white_means``. Band pixels leave their "
                "artwork class, enclosed silkscreen pixels leave the silkscreen layer. An "
                "opening_mask replaces the enclosed shapes with a registered outline."
            ),
            "rules": profile["motif_rules"],
            "stats": motif_info,
        }
    metadata = {
        "role": profile["role"],
        "source": str(source.relative_to(role_root)),
        "source_dimensions_px": {"width": image.shape[1], "height": image.shape[0]},
        "profile": f"../../profiles/{profile['role']}.json",
        "normalization": validation["svg_normalization"],
        "normalization_note": "All dimensions are normalized from the artwork board bbox; they are not physical measurements.",
        "dxf_note": "DXF exports contain fitted closed boundary loops flattened to polylines, not filled copper areas. Import them as regions with holes handled by the target EDA software before use.",
        "vectorization": validation["vectorization"],
        "layer_semantics": layer_semantics,
        "component_removal": {
            "mechanism": "explicit normalized profile ROIs; full ROI restored to copper and removed from FR4/silkscreen",
            "rois": profile.get("component_rois", []),
            "roi_info": roi_info,
        },
        **motif_metadata,
        "segmentation": {
            "board_detection": profile["board_detection"],
            "compact_speck_cleanup": {
                "description": "Only compact connected components at or below the profile threshold are removed; elongated details are retained.",
                "stats": cleanup,
            },
            "majority_filter_used": False,
            "large_morphology_used": False,
        },
        "fixed_samples_px": profile.get("fixed_samples_px", []),
        "outputs": {
            "png_layers": png_paths,
            "svg_layers": svg_paths,
            "dxf_layers": dxf_paths,
            "dxf_merged": dxf_paths[-1],
            "composite": "layers/00_Composite.png",
            "review_montage": montage,
            "component_review": review,
            **({"hem_review": hem_review} if hem_review else {}),
            "vector_review": "vector_review.png",
        },
        "unverifiable_fabrication_details": [
            "Hidden copper routing, layer stack, impedance, drill data and electrical connectivity are unknown from artwork.",
            "Normalized millimetres are presentation/export units, not measured board dimensions.",
            "No DRC, manufacturer rule check or fabrication readiness is claimed.",
        ],
        "validation": validation,
    }
    path = output_dir / "metadata.json"
    path.write_text(json.dumps(metadata, indent=2, ensure_ascii=True) + "\n", encoding="utf-8")


def convert_role(role: str, max_size_mm: float) -> dict[str, Any]:
    if not (0.0 < max_size_mm <= 100.0):
        raise ConversionError("--max-size-mm must satisfy 0 < value <= 100")
    profile = load_profile(role)
    role_root = PCB_ROOT / role
    source = role_root / profile["source"]
    output_dir = role_root / "output"
    output_dir.mkdir(parents=True, exist_ok=True)
    image = read_source(source)
    board = detect_board(image, profile)
    materials = classify_materials(image, board, profile)
    # Capture the original silk before a registered opening covers any of it.
    previous_silk = None
    if profile.get("motif_rules"):
        previous_silk = materials["silk"] & board & ~(materials["copper"] | materials["fr4"])
    cleanup_stats: dict[str, Any] = {}
    materials["copper"], cleanup_stats["copper"] = remove_compact_specks(materials["copper"], profile)
    if np.any(materials["mask_copper"]):
        # The new class joins the copper layer, so it must go through the same
        # compact-speck cleanup; otherwise JPEG edge noise becomes hundreds of
        # one-pixel copper islands and Potrace loops.
        materials["mask_copper"], cleanup_stats["mask_copper"] = remove_compact_specks(
            materials["mask_copper"], profile
        )
    motif_info = apply_motif_rules(materials, board, profile)
    materials["fr4"], cleanup_stats["fr4"] = remove_compact_specks(materials["fr4"], profile)
    if profile["cleanup"].get("cleanup_silk"):
        # Other roles have intentional sub-6 px dots in their artwork.
        materials["silk"], cleanup_stats["silk"] = remove_compact_specks(materials["silk"], profile)
    layers, roi_info = apply_profile_overrides(materials, board, profile)
    layers["edge"] = board
    svg_info = normalization(board, max_size_mm)
    svg_paths = save_svgs(layers, output_dir, svg_info)
    dxf_paths = save_dxf(layers, output_dir, svg_info)
    png_paths = save_binary_layers(layers, output_dir)
    rgba = composite_image(layers, profile)
    composite_path = output_dir / "layers" / "00_Composite.png"
    if not cv2.imwrite(str(composite_path), rgba[:, :, [2, 1, 0, 3]]):
        raise ConversionError(f"failed to write {composite_path}")
    montage = save_montage(layers, rgba, profile, output_dir)
    review = save_cirno_review(image, rgba, profile, output_dir)
    hem_review = save_cirno_hem_review(layers, previous_silk, profile, output_dir)
    vector_review = save_vector_review(layers, profile, output_dir, svg_info)
    validation = validate(layers, profile, svg_info, roi_info)
    write_metadata(
        profile, output_dir, source, image, svg_paths, dxf_paths, png_paths,
        montage, review, hem_review, validation, cleanup_stats, roi_info, motif_info,
    )
    return {
        "role": role,
        "source": str(source.relative_to(PCB_ROOT)),
        "output": str(output_dir.relative_to(PCB_ROOT)),
        "checks": validation["checks"],
    }


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Convert all or one PCB artwork role from any working directory.")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--all", action="store_true", help="convert Cirno, Marisa and Reimu")
    group.add_argument("--role", choices=ROLE_NAMES, help="convert one role")
    parser.add_argument("--max-size-mm", type=float, default=100.0, help="longest normalized board bbox edge, 0 < value <= 100 (default: 100)")
    args = parser.parse_args(argv)
    if not (0.0 < args.max_size_mm <= 100.0):
        parser.error("--max-size-mm must satisfy 0 < value <= 100")
    return args


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    roles = ROLE_NAMES if args.all else (args.role,)
    for role in roles:
        result = convert_role(role, args.max_size_mm)
        print(f"{role}: {result['output']} validation PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
