#!/usr/bin/env python3
"""Export flat, reviewable Cirno PCB artwork layers from the generated reference.

The exporter deliberately works from the non-magenta board silhouette. It does
not infer hidden copper, fabricate a border, or modify the legacy converter.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import cv2
import numpy as np


SCRIPT_DIR = Path(__file__).resolve().parent
DEFAULT_SOURCE = SCRIPT_DIR / "generated_sunburst.png"
DEFAULT_OUTDIR = SCRIPT_DIR / "exported_layers"

# This is an unmeasured SVG normalization target copied from the legacy converter.
TARGET_HEIGHT_MM = 88.0
BORDER_MARGIN_MM = 0.0

# Fixed coordinates were chosen from the normalized six-wing layout before the
# export run. They are deliberately not generated from any output mask.
WING_GAP_SAMPLES = (
    {"name": "left_upper_middle_gap", "x": 245, "y": 605},
    {"name": "left_middle_lower_gap", "x": 220, "y": 730},
    {"name": "right_upper_middle_gap", "x": 780, "y": 605},
    {"name": "right_middle_lower_gap", "x": 800, "y": 735},
)

# The six package rectangles are manual review ROIs. They are excluded from
# Top Silkscreen only; the installed packages remain visible in the composite.
LED_PACKAGE_ROIS = (
    {"name": "left_upper_led", "x0": 250, "y0": 525, "x1": 292, "y1": 588},
    {"name": "left_middle_led", "x0": 205, "y0": 642, "x1": 243, "y1": 704},
    {"name": "left_lower_led", "x0": 225, "y0": 758, "x1": 263, "y1": 819},
    {"name": "right_upper_led", "x0": 730, "y0": 525, "x1": 772, "y1": 588},
    {"name": "right_middle_led", "x0": 765, "y0": 642, "x1": 805, "y1": 704},
    {"name": "right_lower_led", "x0": 744, "y0": 758, "x1": 785, "y1": 819},
)

PALETTE_RGB = {
    "blue": (7, 90, 160),
    "white": (255, 255, 255),
    "silver": (153, 153, 153),
    "olive_green": (167, 170, 99),
    "dark_navy": (3, 43, 80),
}

LAYER_NAMES = (
    "01_Edge_Cuts",
    "02_Top_Copper",
    "03_Top_SolderMask",
    "04_Top_Silkscreen",
    "05_FR4_Openings",
)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Export Cirno's generated flat artwork into binary PCB review layers."
    )
    parser.add_argument("source_arg", nargs="?", type=Path, help="source image")
    parser.add_argument("outdir_arg", nargs="?", type=Path, help="output directory")
    parser.add_argument("--source", dest="source_opt", type=Path, help="source image")
    parser.add_argument("--outdir", dest="outdir_opt", type=Path, help="output directory")
    args = parser.parse_args()
    if args.source_arg is not None and args.source_opt is not None:
        parser.error("source was supplied both positionally and with --source")
    if args.outdir_arg is not None and args.outdir_opt is not None:
        parser.error("outdir was supplied both positionally and with --outdir")
    args.source = (args.source_opt or args.source_arg or DEFAULT_SOURCE).expanduser().resolve()
    args.outdir = (args.outdir_opt or args.outdir_arg or DEFAULT_OUTDIR).expanduser().resolve()
    return args


def read_source(source: Path) -> tuple[np.ndarray, np.ndarray]:
    image = cv2.imread(str(source), cv2.IMREAD_COLOR)
    if image is None:
        raise FileNotFoundError(f"cannot read source image: {source}")
    return image, cv2.cvtColor(image, cv2.COLOR_BGR2HSV)


def magenta_background(hsv: np.ndarray) -> np.ndarray:
    """Return the robust magenta-background classification used for the board."""
    hue, saturation, value = cv2.split(hsv)
    return (
        (hue >= 145)
        & (hue <= 155)
        & (saturation >= 140)
        & (value >= 120)
    )


def largest_nonmagenta_board(hsv: np.ndarray) -> tuple[np.ndarray, int, int]:
    """Use the largest non-magenta entity, then fill its internal holes."""
    foreground = (~magenta_background(hsv)).astype(np.uint8)
    component_count, labels, stats, _ = cv2.connectedComponentsWithStats(
        foreground, connectivity=8
    )
    if component_count <= 1:
        raise ValueError("the source has no non-magenta connected board entity")
    largest_label = 1 + int(np.argmax(stats[1:, cv2.CC_STAT_AREA]))
    largest_component = (labels == largest_label).astype(np.uint8)
    contours, _ = cv2.findContours(
        largest_component, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE
    )
    if not contours:
        raise ValueError("failed to trace the non-magenta board entity")
    contour = max(contours, key=cv2.contourArea)
    board = np.zeros_like(foreground)
    cv2.drawContours(board, [contour], contourIdx=-1, color=1, thickness=cv2.FILLED)
    return board, int(stats[largest_label, cv2.CC_STAT_AREA]), component_count - 1


def roi_mask(shape: tuple[int, int]) -> np.ndarray:
    mask = np.zeros(shape, dtype=np.uint8)
    for roi in LED_PACKAGE_ROIS:
        cv2.rectangle(
            mask,
            (roi["x0"], roi["y0"]),
            (roi["x1"] - 1, roi["y1"] - 1),
            color=1,
            thickness=cv2.FILLED,
        )
    return mask.astype(bool)


def remove_isolated_specks(mask: np.ndarray) -> tuple[np.ndarray, dict[str, int]]:
    """Drop tiny compact components while preserving elongated and protected details."""
    component_count, labels, stats, _ = cv2.connectedComponentsWithStats(
        mask.astype(np.uint8), connectivity=8
    )
    cleaned = mask.copy()
    before_small = 0
    after_small = 0
    removed_components = 0
    removed_pixels = 0
    for label in range(1, component_count):
        x, y, width, height, area = map(int, stats[label])
        if area <= 6:
            before_small += 1
        aspect_ratio = max(width, height) / min(width, height)
        if area > 6 or aspect_ratio >= 3:
            if area <= 6:
                after_small += 1
            continue
        cleaned[labels == label] = False
        removed_components += 1
        removed_pixels += area
    return cleaned, {
        "small_components_before": before_small,
        "small_components_after": after_small,
        "removed_compact_components": removed_components,
        "removed_pixels": removed_pixels,
    }


def classify_layers(
    image: np.ndarray, hsv: np.ndarray, board: np.ndarray
) -> dict[str, np.ndarray]:
    hue, saturation, value = cv2.split(hsv)
    board_bool = board.astype(bool)

    # Generated green webbing is olive/yellow-green, unlike the low-saturation
    # gray metal and the blue mask. The thresholds retain thin green corridors.
    green = (
        board_bool
        & (hue >= 22)
        & (hue <= 52)
        & (saturation >= 45)
        & (value >= 35)
        & (value <= 220)
    )

    # Gray exposed metal covers the six facets and the silver artwork named by
    # the source prompt. White silk is separated by value before ROI removal.
    silver = (
        board_bool
        & (saturation <= 45)
        & (value >= 70)
        & (value <= 218)
    )
    white_all = board_bool & (saturation <= 45) & (value >= 220)
    led_rois = roi_mask(board.shape)
    silk = white_all & ~led_rois

    silver, silver_cleanup = remove_isolated_specks(silver)
    green, green_cleanup = remove_isolated_specks(green)
    opening = silver | green

    # Dark blue linework is kept in the composite as the requested navy palette.
    navy = (
        board_bool
        & (hue >= 95)
        & (hue <= 125)
        & (saturation >= 110)
        & (value <= 130)
    )

    return {
        "01_Edge_Cuts": board_bool,
        "02_Top_Copper": silver,
        "03_Top_SolderMask": opening,
        "04_Top_Silkscreen": silk,
        "05_FR4_Openings": green,
        "_white_all": white_all,
        "_navy": navy,
        "_led_rois": led_rois,
        "_cleanup_stats": {"silver": silver_cleanup, "green": green_cleanup},
    }


def binary_image(mask: np.ndarray) -> np.ndarray:
    return (mask.astype(np.uint8) * 255).astype(np.uint8)


def rgb_color_image(rgb: tuple[int, int, int], shape: tuple[int, int]) -> np.ndarray:
    return np.full((*shape, 3), rgb, dtype=np.uint8)


def make_composite(
    layers: dict[str, np.ndarray], source_shape: tuple[int, int]
) -> np.ndarray:
    h, w = source_shape
    board = layers["01_Edge_Cuts"]
    rgb = rgb_color_image(PALETTE_RGB["blue"], (h, w))
    rgb[layers["_navy"]] = PALETTE_RGB["dark_navy"]
    rgb[layers["05_FR4_Openings"]] = PALETTE_RGB["olive_green"]
    rgb[layers["02_Top_Copper"]] = PALETTE_RGB["silver"]
    # Keep installed LED packages visible in the composite, while their ROI is
    # removed from the silk mask above.
    rgb[layers["_white_all"]] = PALETTE_RGB["white"]
    alpha = binary_image(board)
    return np.dstack((rgb[:, :, ::-1], alpha))


def save_binary_layers(layers: dict[str, np.ndarray], outdir: Path) -> None:
    layer_dir = outdir / "layers"
    layer_dir.mkdir(parents=True, exist_ok=True)
    for name in LAYER_NAMES:
        path = layer_dir / f"{name}.png"
        if not cv2.imwrite(str(path), binary_image(layers[name])):
            raise OSError(f"failed to write {path}")
    composite = make_composite(layers, layers["01_Edge_Cuts"].shape)
    if not cv2.imwrite(str(layer_dir / "00_Composite.png"), composite):
        raise OSError(f"failed to write {layer_dir / '00_Composite.png'}")


def contour_path_data(mask: np.ndarray, offset_x: int, offset_y: int) -> str:
    """Create an evenodd SVG path, retaining contour holes."""
    contours, _ = cv2.findContours(
        binary_image(mask), cv2.RETR_CCOMP, cv2.CHAIN_APPROX_SIMPLE
    )
    chunks: list[str] = []
    for contour in contours:
        points = contour.reshape(-1, 2)
        if len(points) < 3:
            continue
        x0, y0 = points[0] - (offset_x, offset_y)
        coords = [f"M {int(x0)} {int(y0)}"]
        coords.extend(
            f"L {int(x - offset_x)} {int(y - offset_y)}" for x, y in points[1:]
        )
        coords.append("Z")
        chunks.append(" ".join(coords))
    return " ".join(chunks)


def save_svgs(layers: dict[str, np.ndarray], outdir: Path) -> dict[str, object]:
    svg_dir = outdir / "svg"
    svg_dir.mkdir(parents=True, exist_ok=True)
    board = layers["01_Edge_Cuts"].astype(np.uint8)
    x0, y0, width_px, height_px = map(
        int, cv2.boundingRect(cv2.findNonZero(board))
    )
    mm_per_px = TARGET_HEIGHT_MM / height_px
    width_mm = width_px * mm_per_px
    height_mm = height_px * mm_per_px
    for name in LAYER_NAMES:
        path_data = contour_path_data(layers[name], x0, y0)
        svg = (
            '<?xml version="1.0" encoding="UTF-8"?>\n'
            f'<svg xmlns="http://www.w3.org/2000/svg" width="{width_mm:.6f}mm" '
            f'height="{height_mm:.6f}mm" viewBox="0 0 {width_px} {height_px}">\n'
            f'  <title>{name}</title>\n'
            '  <path fill="#FFFFFF" fill-rule="evenodd" clip-rule="evenodd" '
            'd="'
            f"{path_data}"
            '"/>\n'
            '</svg>\n'
        )
        (svg_dir / f"{name}.svg").write_text(svg, encoding="utf-8")
    return {
        "board_bbox_px": {"x": x0, "y": y0, "width": width_px, "height": height_px},
        "target_height_mm": TARGET_HEIGHT_MM,
        "target_height_status": "normalized, not measured",
        "scale_mm_per_px": mm_per_px,
        "width_mm": width_mm,
        "height_mm": height_mm,
    }


def to_bgr(image: np.ndarray, background: tuple[int, int, int]) -> np.ndarray:
    if image.ndim == 2:
        return cv2.cvtColor(image, cv2.COLOR_GRAY2BGR)
    if image.shape[2] == 4:
        bgr = image[:, :, :3].astype(np.float32)
        alpha = image[:, :, 3:4].astype(np.float32) / 255.0
        bg = np.full_like(bgr, background, dtype=np.float32)
        return np.clip(bgr * alpha + bg * (1.0 - alpha), 0, 255).astype(np.uint8)
    return image[:, :, :3].copy()


def fit_image(image: np.ndarray, width: int, height: int, background: tuple[int, int, int]) -> np.ndarray:
    image = to_bgr(image, background)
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


def mask_preview(name: str, layers: dict[str, np.ndarray]) -> np.ndarray:
    shape = layers["01_Edge_Cuts"].shape
    preview = np.full((*shape, 3), (38, 42, 48), dtype=np.uint8)
    if name == "01_Edge_Cuts":
        preview[layers[name]] = PALETTE_RGB["white"][::-1]
    elif name == "02_Top_Copper":
        preview[layers[name]] = PALETTE_RGB["silver"][::-1]
    elif name == "03_Top_SolderMask":
        preview[layers["02_Top_Copper"]] = PALETTE_RGB["silver"][::-1]
        preview[layers["05_FR4_Openings"]] = PALETTE_RGB["olive_green"][::-1]
    elif name == "04_Top_Silkscreen":
        preview[layers[name]] = PALETTE_RGB["white"][::-1]
    elif name == "05_FR4_Openings":
        preview[layers[name]] = PALETTE_RGB["olive_green"][::-1]
    return preview


def save_layers_montage(layers: dict[str, np.ndarray], outdir: Path) -> None:
    names = [*LAYER_NAMES, "00_Composite"]
    tile_width, tile_height = 360, 510
    columns, rows = 2, 3
    canvas = np.full(
        (rows * tile_height, columns * tile_width, 3), (38, 42, 48), dtype=np.uint8
    )
    composite = make_composite(layers, layers["01_Edge_Cuts"].shape)
    for index, name in enumerate(names):
        row, column = divmod(index, columns)
        x0, y0 = column * tile_width, row * tile_height
        cv2.putText(
            canvas,
            name,
            (x0 + 12, y0 + 25),
            cv2.FONT_HERSHEY_SIMPLEX,
            0.55,
            (235, 238, 242),
            1,
            cv2.LINE_AA,
        )
        image = composite if name == "00_Composite" else mask_preview(name, layers)
        tile = fit_image(image, tile_width - 24, tile_height - 42, (38, 42, 48))
        canvas[y0 + 34 : y0 + 34 + tile.shape[0], x0 + 12 : x0 + 12 + tile.shape[1]] = tile
    if not cv2.imwrite(str(outdir / "layers_montage.png"), canvas):
        raise OSError(f"failed to write {outdir / 'layers_montage.png'}")


def save_comparison(source: np.ndarray, composite: np.ndarray, outdir: Path) -> None:
    reference_dir = SCRIPT_DIR.parent.parent
    references = [
        ("SOURCE GENERATED", source),
        ("COMPOSITE", composite),
        (
            "REFERENCE PHOTO",
            cv2.imread(
                str(reference_dir / "8c8464a8-fa9b-4c3d-be03-894adfdfcbf8.jpg"),
                cv2.IMREAD_COLOR,
            ),
        ),
        (
            "REFERENCE DIAGRAM",
            cv2.imread(
                str(reference_dir / "e25591a2-d4d9-4c09-9f8d-4692706a9ec3.jpg"),
                cv2.IMREAD_COLOR,
            ),
        ),
    ]
    for label, image in references:
        if image is None:
            raise FileNotFoundError(f"comparison input missing: {label}")
    tile_width, tile_height = 600, 720
    canvas = np.full((tile_height * 2, tile_width * 2, 3), (232, 234, 237), dtype=np.uint8)
    for index, (label, image) in enumerate(references):
        row, column = divmod(index, 2)
        x0, y0 = column * tile_width, row * tile_height
        cv2.putText(
            canvas,
            label,
            (x0 + 18, y0 + 32),
            cv2.FONT_HERSHEY_SIMPLEX,
            0.8,
            (30, 34, 40),
            2,
            cv2.LINE_AA,
        )
        tile = fit_image(image, tile_width - 36, tile_height - 52, (232, 234, 237))
        canvas[y0 + 42 : y0 + 42 + tile.shape[0], x0 + 18 : x0 + 18 + tile.shape[1]] = tile
    if not cv2.imwrite(str(outdir / "comparison.png"), canvas):
        raise OSError(f"failed to write {outdir / 'comparison.png'}")


def read_binary(path: Path) -> np.ndarray:
    image = cv2.imread(str(path), cv2.IMREAD_UNCHANGED)
    if image is None or image.ndim != 2:
        raise ValueError(f"expected a grayscale binary layer: {path}")
    return image


def validate_outputs(
    outdir: Path,
    layers: dict[str, np.ndarray],
    source_shape: tuple[int, int],
    svg_info: dict[str, object],
) -> dict[str, object]:
    layer_dir = outdir / "layers"
    loaded = {name: read_binary(layer_dir / f"{name}.png") for name in LAYER_NAMES}
    dimensions_equal = all(image.shape == source_shape for image in loaded.values())
    binary_layers = all(set(np.unique(image).tolist()) <= {0, 255} for image in loaded.values())
    board = loaded["01_Edge_Cuts"]
    component_count, _, _, _ = cv2.connectedComponentsWithStats((board > 0).astype(np.uint8), 8)
    contours, hierarchy = cv2.findContours(board, cv2.RETR_CCOMP, cv2.CHAIN_APPROX_SIMPLE)
    hole_count = 0 if hierarchy is None else int(np.count_nonzero(hierarchy[0, :, 3] >= 0))
    copper = loaded["02_Top_Copper"] > 0
    opening = loaded["03_Top_SolderMask"] > 0
    silk = loaded["04_Top_Silkscreen"] > 0
    fr4 = loaded["05_FR4_Openings"] > 0

    sample_results = []
    for sample in WING_GAP_SAMPLES:
        x, y = sample["x"], sample["y"]
        result = {
            **sample,
            "inside_board": bool(board[y, x]),
            "in_fr4": bool(fr4[y, x]),
            "in_soldermask_opening": bool(opening[y, x]),
        }
        result["passed"] = all(
            result[key] for key in ("inside_board", "in_fr4", "in_soldermask_opening")
        )
        sample_results.append(result)

    composite = cv2.imread(
        str(layer_dir / "00_Composite.png"), cv2.IMREAD_UNCHANGED
    )
    if composite is None or composite.ndim != 3 or composite.shape[2] != 4:
        raise ValueError("composite must be an RGBA PNG")
    alpha = composite[:, :, 3]
    composite_rgb = composite[:, :, :3][:, :, ::-1]
    palette = np.array(list(PALETTE_RGB.values()), dtype=np.uint8)
    visible_rgb = composite_rgb[alpha > 0]
    composite_palette = bool(
        visible_rgb.size
        and np.all(np.any(np.all(visible_rgb[:, None, :] == palette[None, :, :], axis=2), axis=1))
    )

    svg_paths = [
        (outdir / "svg" / f"{name}.svg").read_text(encoding="utf-8")
        for name in LAYER_NAMES
    ]
    svg_units_and_holes = all(
        f'width="{svg_info["width_mm"]:.6f}mm"' in svg
        and f'height="{svg_info["height_mm"]:.6f}mm"' in svg
        and f'viewBox="0 0 {svg_info["board_bbox_px"]["width"]} {svg_info["board_bbox_px"]["height"]}"' in svg
        and 'fill-rule="evenodd"' in svg
        for svg in svg_paths
    )

    checks = {
        "dimensions_equal": dimensions_equal,
        "binary_layer_pngs": binary_layers,
        "board_single_component": component_count == 2,
        "board_has_no_holes": hole_count == 0,
        "copper_subset_of_soldermask_opening": not np.any(copper & ~opening),
        "silkscreen_does_not_overlap_opening": not np.any(silk & opening),
        "fr4_subset_of_soldermask_opening": not np.any(fr4 & ~opening),
        "fixed_wing_gap_samples_pass": all(item["passed"] for item in sample_results),
        "composite_alpha_binary": set(np.unique(alpha).tolist()) <= {0, 255},
        "composite_flat_palette": composite_palette,
        "svg_mm_dimensions_and_evenodd_bbox": svg_units_and_holes,
    }
    failed = [name for name, passed in checks.items() if not passed]
    if failed:
        raise RuntimeError("validation failed: " + ", ".join(failed))
    return {
        "checks": checks,
        "fixed_wing_gap_samples": sample_results,
        "layer_pixel_counts": {
            name: int(np.count_nonzero(image)) for name, image in loaded.items()
        },
        "board_component_count": int(component_count - 1),
        "board_hole_count": hole_count,
        "composite_visible_colors": int(len(np.unique(visible_rgb, axis=0))),
        "speck_cleanup": layers["_cleanup_stats"],
        "svg_normalization": svg_info,
    }


def write_metadata(
    outdir: Path,
    source: Path,
    source_shape: tuple[int, int],
    nonmagenta_area: int,
    nonmagenta_components: int,
    validation: dict[str, object],
    svg_info: dict[str, object],
) -> None:
    metadata = {
        "source": str(source),
        "source_dimensions_px": {"width": source_shape[1], "height": source_shape[0]},
        "target_height_mm": TARGET_HEIGHT_MM,
        "target_height_status": "normalization target copied from pcb_art_converter.py; not measured",
        "svg_normalization": svg_info,
        "border_margin_mm": BORDER_MARGIN_MM,
        "board_extraction": {
            "method": "largest connected non-magenta entity, then external-contour fill",
            "magenta_hsv": {"hue_min": 145, "hue_max": 155, "saturation_min": 140, "value_min": 120},
            "nonmagenta_largest_component_area_px": nonmagenta_area,
            "nonmagenta_component_count": nonmagenta_components,
            "internal_holes_filled": True,
            "wing_gaps_are_not_cutouts": True,
        },
        "segmentation": {
            "green_hsv": {"hue_min": 22, "hue_max": 52, "saturation_min": 45, "value_min": 35, "value_max": 220},
            "silver_hsv": {"saturation_max": 45, "value_min": 70, "value_max": 218},
            "white_hsv": {"saturation_max": 45, "value_min": 220},
            "dark_navy_hsv": {"hue_min": 95, "hue_max": 125, "saturation_min": 110, "value_max": 130},
            "no_majority_filter": True,
            "no_large_morphological_bridge": True,
            "compact_speck_cleanup": "remove connected components <=6 px when aspect ratio is below 3; elongated components and larger details are preserved",
        },
        "manual_led_silkscreen_exclusion_rois": list(LED_PACKAGE_ROIS),
        "fixed_wing_gap_samples": list(WING_GAP_SAMPLES),
        "palette_rgb": {name: list(color) for name, color in PALETTE_RGB.items()},
        "outputs": {
            "binary_layers": [f"layers/{name}.png" for name in LAYER_NAMES],
            "composite": "layers/00_Composite.png",
            "svg_layers": [f"svg/{name}.svg" for name in LAYER_NAMES],
            "dxf_exported": False,
            "dxf_status": "not exported; ezdxf is unavailable in this environment",
            "review_montage": "layers_montage.png",
            "comparison": "comparison.png",
        },
        "known_limitations": [
            "Top copper is the visible silver-gray art proxy; hidden copper connectivity is unknown.",
            "88 mm is a requested normalization target, not a measured board dimension.",
            "No 2.5 mm border was added.",
            "The six LED exclusion rectangles are manual review ROIs and should be checked against fabrication footprints.",
            "SVG files are filled boundary-loop paths with evenodd holes; no DXF filled entities are claimed.",
            "This is an artwork-derived review export, not a fabrication-ready DRC-checked PCB design.",
        ],
        "validation": validation,
    }
    (outdir / "metadata.json").write_text(
        json.dumps(metadata, indent=2, ensure_ascii=True) + "\n", encoding="utf-8"
    )


def main() -> int:
    args = parse_args()
    if not args.source.is_file():
        raise FileNotFoundError(f"source does not exist: {args.source}")
    image, hsv = read_source(args.source)
    board, nonmagenta_area, nonmagenta_components = largest_nonmagenta_board(hsv)
    layers = classify_layers(image, hsv, board)
    args.outdir.mkdir(parents=True, exist_ok=True)
    save_binary_layers(layers, args.outdir)
    svg_info = save_svgs(layers, args.outdir)
    save_layers_montage(layers, args.outdir)
    save_comparison(image, make_composite(layers, image.shape[:2]), args.outdir)
    validation = validate_outputs(args.outdir, layers, image.shape[:2], svg_info)
    write_metadata(
        args.outdir,
        args.source,
        image.shape[:2],
        nonmagenta_area,
        nonmagenta_components,
        validation,
        svg_info,
    )
    print(f"source: {args.source}")
    print(f"outdir: {args.outdir}")
    print(f"dimensions: {image.shape[1]}x{image.shape[0]}")
    print(f"board non-magenta component area: {nonmagenta_area}px")
    print("validation: PASS")
    for name, passed in validation["checks"].items():
        print(f"  {name}: {'PASS' if passed else 'FAIL'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
