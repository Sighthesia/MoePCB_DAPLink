"""Regression tests for the shared PCB art converter."""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

import cv2
import numpy as np

PCB_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PCB_ROOT / "tools"))
import convert


def read_dxf_pairs(path: Path) -> list[tuple[str, str]]:
    lines = path.read_text(encoding="ascii").splitlines()
    if len(lines) % 2:
        raise AssertionError(f"odd DXF group-code count: {path}")
    return list(zip(lines[::2], lines[1::2]))


def dxf_handle_report(path: Path) -> tuple[list[str], list[str], int]:
    pairs = read_dxf_pairs(path)
    definitions: list[str] = []
    references: list[str] = []
    handseed = 0
    for index, (code, value) in enumerate(pairs):
        if code == "5":
            if index and pairs[index - 1] == ("9", "$HANDSEED"):
                handseed = int(value, 16)
            else:
                definitions.append(value.upper())
        elif code == "330":
            references.append(value.upper())
    return definitions, references, handseed


def read_lwpolylines(path: Path) -> tuple[list[str], list[dict[str, object]]]:
    pairs = read_dxf_pairs(path)
    entities: list[dict[str, object]] = []
    index = 0
    while index < len(pairs):
        code, value = pairs[index]
        if code != "0" or value != "LWPOLYLINE":
            index += 1
            continue
        entity: dict[str, object] = {"layer": None, "closed": False, "points": []}
        points: list[tuple[float, float]] = []
        index += 1
        while index < len(pairs) and pairs[index][0] != "0":
            code, value = pairs[index]
            if code == "8":
                entity["layer"] = value
            elif code == "70":
                entity["closed"] = bool(int(value) & 1)
            elif code == "10":
                if index + 1 >= len(pairs) or pairs[index + 1][0] != "20":
                    raise AssertionError(f"LWPOLYLINE missing Y coordinate: {path}")
                points.append((float(value), float(pairs[index + 1][1])))
                index += 1
            index += 1
        entity["points"] = points
        entities.append(entity)
    return [value for code, value in pairs if code == "9"], entities


class ConverterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.results = {role: convert.convert_role(role, 100.0) for role in convert.ROLE_NAMES}

    def output(self, role: str) -> Path:
        return PCB_ROOT / role / "output"

    def layer(self, role: str, name: str) -> np.ndarray:
        path = self.output(role) / "layers" / f"{name}.png"
        return cv2.imread(str(path), cv2.IMREAD_GRAYSCALE) > 0

    def test_portrait_and_landscape_normalize_longest_edge(self) -> None:
        portrait = np.zeros((120, 80), dtype=np.uint8)
        portrait[5:115, 20:60] = 1
        landscape = np.zeros((80, 120), dtype=np.uint8)
        landscape[20:60, 5:115] = 1
        portrait_info = convert.normalization(portrait, 100.0)
        landscape_info = convert.normalization(landscape, 100.0)
        self.assertAlmostEqual(max(portrait_info["width_mm"], portrait_info["height_mm"]), 100.0)
        self.assertAlmostEqual(max(landscape_info["width_mm"], landscape_info["height_mm"]), 100.0)
        self.assertLessEqual(portrait_info["width_mm"], 100.0)
        self.assertLessEqual(landscape_info["height_mm"], 100.0)

    def test_potrace_smooths_curves_and_preserves_thin_nested_details(self) -> None:
        circle = np.zeros((120, 120), dtype=bool)
        cv2.circle(circle.view(np.uint8), (60, 60), 42, 1, thickness=-1)
        smooth = convert.vector_loops(circle, 0, 0)
        raw, _ = cv2.findContours(circle.astype(np.uint8), cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
        self.assertEqual(len(smooth), 1)
        self.assertLess(len(smooth[0]), len(raw[0]) // 2)

        # Smoothing must reduce direction changes, not merely shed vertices: the raw pixel
        # contour turns up to 90 deg at every stair step, the fitted loop stays near-tangent.
        def deflections(points: np.ndarray) -> np.ndarray:
            incoming = points - np.roll(points, 1, axis=0)
            outgoing = np.roll(points, -1, axis=0) - points
            norms = np.linalg.norm(incoming, axis=1) * np.linalg.norm(outgoing, axis=1)
            keep = norms > 1e-12
            cosine = np.einsum("ij,ij->i", incoming, outgoing)[keep] / norms[keep]
            return np.degrees(np.arccos(np.clip(cosine, -1.0, 1.0)))

        raw_points = raw[0].reshape(-1, 2).astype(np.float64)
        smooth_turns = deflections(np.asarray(smooth[0], dtype=np.float64))
        raw_turns = deflections(raw_points)
        self.assertLess(float(smooth_turns.max()), 0.5 * float(raw_turns.max()))
        self.assertLess(float(np.percentile(smooth_turns, 95)), 0.5 * float(np.percentile(raw_turns, 95)))

        # A 2 px diagonal must come out as a smooth polyline, without single-pixel stair steps.
        diagonal = np.zeros((80, 80), dtype=bool)
        for step in range(70):
            diagonal[5 + step, 5 + step] = True
            diagonal[5 + step, 6 + step] = True
        traced = convert.vector_loops(diagonal, 0, 0)[0]
        steps = np.abs(np.diff(np.asarray(traced, dtype=np.float64), axis=0))
        single_pixel_axis_steps = int(np.count_nonzero((steps < 1e-6).sum(axis=1) == 1))
        self.assertEqual(single_pixel_axis_steps, 0)

        # Sharp corners must survive: a filled triangle keeps vertices within 1 px of its apex.
        triangle = np.zeros((60, 60), dtype=bool)
        cv2.fillPoly(triangle.view(np.uint8), [np.array([[30, 5], [55, 52], [5, 52]], np.int32)], 1)
        corner_loop = np.asarray(convert.vector_loops(triangle, 0, 0)[0], dtype=np.float64)
        for corner in ((30.0, 5.0), (55.0, 52.5), (5.0, 52.5)):
            distance = np.min(np.linalg.norm(corner_loop - np.array(corner), axis=1))
            self.assertLess(distance, 1.5, corner)

        # turdsize 0 must keep every tiny ring: nested island plus a 2 px slot hole.
        nested = np.zeros((80, 80), dtype=bool)
        nested[5:75, 5:75] = True
        nested[15:65, 15:65] = False
        nested[25:55, 25:55] = True
        nested[39:41, 30:50] = False
        loops = convert.vector_loops(nested, 0, 0)
        self.assertEqual(len(loops), 4)
        self.assertTrue(all(len(loop) >= 4 for loop in loops))
        areas = sorted(abs(cv2.contourArea(np.asarray(loop, dtype=np.float32))) for loop in loops)
        self.assertLess(areas[0], 60.0)
        self.assertGreater(areas[-1], 3000.0)

    def test_vector_loops_use_pixel_edges_and_flip_potrace_y(self) -> None:
        mask = np.zeros((40, 40), dtype=bool)
        mask[5:26, 5:12] = True
        loop = np.asarray(convert.vector_loops(mask, 0, 0)[0], dtype=np.float64)
        # Potrace reports y as height - y_image; the converter must hand back image coordinates.
        self.assertAlmostEqual(loop[:, 0].min(), 5.0, places=3)
        self.assertAlmostEqual(loop[:, 0].max(), 12.0, places=3)
        self.assertAlmostEqual(loop[:, 1].min(), 5.0, places=3)
        self.assertAlmostEqual(loop[:, 1].max(), 26.0, places=3)
        # Offsets shift the loop; coordinates stay in the mask's pixel-edge space.
        shifted = np.asarray(convert.vector_loops(mask, 3, 7)[0], dtype=np.float64)
        self.assertAlmostEqual(shifted[:, 0].min(), 2.0, places=3)
        self.assertAlmostEqual(shifted[:, 1].min(), -2.0, places=3)

    def test_svg_layers_share_viewbox_and_evenodd_holes(self) -> None:
        mask = np.zeros((40, 60), dtype=bool)
        mask[4:36, 5:55] = True
        mask[12:28, 18:42] = False
        info = convert.normalization(mask, 100.0)
        layers = {"edge": mask, "copper": mask, "opening": mask, "silk": np.zeros_like(mask), "fr4": np.zeros_like(mask)}
        with tempfile.TemporaryDirectory() as temp:
            paths = convert.save_svgs(layers, Path(temp), info)
            texts = [(Path(temp) / path).read_text(encoding="utf-8") for path in paths]
        self.assertEqual(len({re.search(r'viewBox="([^"]+)"', text).group(1) for text in texts}), 1)
        self.assertTrue(all('fill-rule="evenodd"' in text for text in texts))
        edge_path = texts[0].split(' d="', 1)[1].split('"/>', 1)[0]
        self.assertGreaterEqual(edge_path.count("M "), 2)
        self.assertTrue(all(re.search(r'width="[0-9.]+mm"', text) for text in texts))
        self.assertLessEqual(max(info["width_mm"], info["height_mm"]), 100.0)

    def test_dxf_preserves_nested_closed_loops_and_mm_coordinates(self) -> None:
        mask = np.zeros((36, 48), dtype=bool)
        mask[3:33, 4:44] = True
        mask[8:28, 10:38] = False
        mask[12:24, 15:33] = True
        mask[16:20, 20:28] = False
        bbox_info = convert.normalization(mask, 100.0)
        layers = {
            "edge": mask,
            "copper": mask,
            "opening": np.zeros_like(mask),
            "silk": np.zeros_like(mask),
            "fr4": np.zeros_like(mask),
        }
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            paths = convert.save_dxf(layers, root, bbox_info)
            edge_path = root / "dxf" / "01_Edge_Cuts.dxf"
            merged_path = root / paths[-1]
            headers, edge_entities = read_lwpolylines(edge_path)
            _, merged_entities = read_lwpolylines(merged_path)
            text = edge_path.read_text(encoding="ascii")
            self.assertIn("$INSUNITS\n70\n4", text)
            self.assertIn("$MEASUREMENT\n70\n1", text)
            self.assertTrue(
                {
                    "$ACADVER", "$DWGCODEPAGE", "$INSUNITS", "$MEASUREMENT",
                    "$EXTMIN", "$EXTMAX",
                }.issubset(headers)
            )
            self.assertRegex(text, r"\$ACADVER\n1\nAC1015")
            self.assertRegex(text, r"\$INSUNITS\n70\n4")
            self.assertRegex(text, r"\$MEASUREMENT\n70\n1")
            self.assertEqual(len(edge_entities), 4)
            self.assertEqual(len(merged_entities), 8)
            self.assertTrue(all(entity["closed"] for entity in merged_entities))
            self.assertTrue(all(entity["layer"] in convert.LAYER_NAMES for entity in merged_entities))

            points = [point for entity in edge_entities for point in entity["points"]]
            xs = [point[0] for point in points]
            ys = [point[1] for point in points]
            bbox = bbox_info["board_bbox_px"]
            scale = bbox_info["scale_mm_per_px"]
            # Pixel-edge coordinates: the mask spans [0, width] x [0, height], and DXF flips Y.
            # Potrace's fitted corners land within 1 px of the exact rectangle edges.
            self.assertAlmostEqual(min(xs), 0.0, delta=scale)
            self.assertAlmostEqual(max(xs), bbox["width"] * scale, delta=scale)
            self.assertAlmostEqual(min(ys), 0.0, delta=scale)
            self.assertAlmostEqual(max(ys), bbox["height"] * scale, delta=scale)
            self.assertTrue(any(abs(x) < scale for x, _ in points))
            self.assertTrue(any(abs(y - max(ys)) < scale for _, y in points))
            self.assertLessEqual(max(max(xs), max(ys)), 100.0)

    def test_dxf_handles_are_unique_and_references_resolve(self) -> None:
        empty_board = np.zeros((24, 24), dtype=bool)
        empty_board[2:22, 2:22] = True
        few = np.zeros((24, 24), dtype=bool)
        few[4:20, 4:20] = True
        many = np.zeros((88, 88), dtype=bool)
        for y in range(2, 82, 8):
            for x in range(2, 82, 8):
                many[y : y + 3, x : x + 3] = True
        cases = (
            ("empty", empty_board, {key: np.zeros_like(empty_board) for key in convert.LAYER_MASK_KEYS.values()}, 0),
            ("few", few, {"edge": few, "copper": np.zeros_like(few), "opening": np.zeros_like(few), "silk": np.zeros_like(few), "fr4": np.zeros_like(few)}, 1),
            ("many", many, {"edge": many, "copper": np.zeros_like(many), "opening": np.zeros_like(many), "silk": np.zeros_like(many), "fr4": np.zeros_like(many)}, 100),
        )
        for case, board, layers, expected_entities in cases:
            with self.subTest(case=case):
                with tempfile.TemporaryDirectory() as temp:
                    root = Path(temp)
                    convert.save_dxf(layers, root, convert.normalization(board, 100.0))
                    path = root / "dxf" / "PCB_ART_ALL_LAYERS.dxf"
                    definitions, references, handseed = dxf_handle_report(path)
                    self.assertEqual(len(definitions), len(set(definitions)))
                    self.assertTrue(all(reference == "0" or reference in definitions for reference in references))
                    self.assertGreater(handseed, max(int(handle, 16) for handle in definitions))
                    self.assertEqual(len(read_lwpolylines(path)[1]), expected_entities)

    def test_dxf_imports_in_independent_freecad_parser(self) -> None:
        freecadcmd = shutil.which("freecadcmd")
        if not freecadcmd:
            self.skipTest("FreeCAD CLI is not installed")
        mask = np.zeros((30, 36), dtype=bool)
        mask[2:28, 3:33] = True
        mask[7:23, 8:28] = False
        mask[11:19, 13:23] = True
        layers = {
            "edge": mask,
            "copper": np.zeros_like(mask),
            "opening": np.zeros_like(mask),
            "silk": np.zeros_like(mask),
            "fr4": np.zeros_like(mask),
        }
        info = convert.normalization(mask, 100.0)
        with tempfile.TemporaryDirectory() as temp:
            convert.save_dxf(layers, Path(temp), info)
            dxf_path = Path(temp) / "dxf" / "01_Edge_Cuts.dxf"
            draft_path = Path(freecadcmd).resolve().parents[1] / "Mod" / "Draft"
            script = (
                "import sys; sys.path.append(" + repr(str(draft_path)) + "); "
                "import importDXF; doc = importDXF.open(" + repr(str(dxf_path)) + "); "
                "print('DXF_TEST_OBJECTS', len(doc.Objects))"
            )
            result = subprocess.run(
                [freecadcmd, "-c", script],
                cwd=temp,
                text=True,
                capture_output=True,
                check=True,
                timeout=60,
            )
        self.assertIn("File units: Millimeters", result.stdout)
        # This synthetic mask has three nested rings (outer, hole, island); Potrace keeps all three.
        self.assertIn("LWPOLYLINE: 3", result.stdout)
        self.assertIn("DXF_TEST_OBJECTS 3", result.stdout)
        self.assertIn("Unsupported features:\n  (none)", result.stdout)

    def test_cirno_fixed_wing_gaps_and_led_rois(self) -> None:
        board = self.layer("cirno", "01_Edge_Cuts")
        copper = self.layer("cirno", "02_Top_Copper")
        opening = self.layer("cirno", "03_Top_SolderMask")
        silk = self.layer("cirno", "04_Top_Silkscreen")
        fr4 = self.layer("cirno", "05_FR4_Openings")
        profile = convert.load_profile("cirno")
        for x, y in profile["fixed_samples_px"]:
            self.assertTrue(board[y, x], (x, y))
            self.assertTrue(fr4[y, x], (x, y))
            self.assertTrue(opening[y, x], (x, y))
        image = convert.read_source(PCB_ROOT / "cirno" / profile["source"])
        source_board = convert.detect_board(image, profile)
        source_layers = convert.classify_materials(image, source_board, profile)
        for name in ("copper", "fr4"):
            source_layers[name], _ = convert.remove_compact_specks(source_layers[name], profile)
        source_before = {name: mask.copy() for name, mask in source_layers.items()}
        classified, sample_info = convert.apply_profile_overrides(source_layers, source_board, profile)
        for name, mask in source_before.items():
            np.testing.assert_array_equal(mask, source_layers[name])
        for sample in sample_info["fixed_samples"]:
            x, y = sample["x"], sample["y"]
            self.assertTrue(classified["fr4"][y, x], (x, y))
            self.assertTrue(classified["opening"][y, x], (x, y))
        rois = convert.normalized_roi_mask(board.shape, profile["component_rois"]) & board
        self.assertTrue(np.any(rois))
        self.assertTrue(np.all(copper[rois]))
        self.assertFalse(np.any(fr4[rois]))
        self.assertFalse(np.any(silk[rois]))

    def test_marisa_component_boxes_are_tight_and_restore_material(self) -> None:
        profile = convert.load_profile("marisa")
        self.assertEqual(len(profile["component_rois"]), 13)
        board = self.layer("marisa", "01_Edge_Cuts")
        copper = self.layer("marisa", "02_Top_Copper")
        opening = self.layer("marisa", "03_Top_SolderMask")
        silk = self.layer("marisa", "04_Top_Silkscreen")
        fr4 = self.layer("marisa", "05_FR4_Openings")
        for roi in profile["component_rois"]:
            x = int(round((roi["x0"] + roi["x1"]) * 0.5 * board.shape[1]))
            y = int(round((roi["y0"] + roi["y1"]) * 0.5 * board.shape[0]))
            self.assertTrue(board[y, x], roi["name"])
            self.assertTrue(copper[y, x], roi["name"])
            self.assertTrue(opening[y, x], roi["name"])
            self.assertFalse(fr4[y, x], roi["name"])
            self.assertFalse(silk[y, x], roi["name"])
            width = (roi["x1"] - roi["x0"]) * board.shape[1]
            height = (roi["y1"] - roi["y0"]) * board.shape[0]
            self.assertLessEqual(width, 36.0)
            self.assertLessEqual(height, 52.0)

    def test_marisa_broom_correction_and_gold_stars_are_preserved(self) -> None:
        image = cv2.imread(str(self.output("marisa") / "layers" / "00_Composite.png"), cv2.IMREAD_UNCHANGED)
        rgb = image[:, :, :3][:, :, ::-1]
        alpha = image[:, :, 3] > 0
        broom_boxes = (
            (0.8375, 0.665, 0.8725, 0.700),
            (0.8500, 0.7025, 0.8850, 0.7375),
            (0.8125, 0.7400, 0.8475, 0.7750),
            (0.7750, 0.7600, 0.8100, 0.7950),
            (0.8450, 0.6275, 0.8800, 0.6625),
        )
        for x0, y0, x1, y1 in broom_boxes:
            crop = rgb[int(y0 * 1254):int(y1 * 1254), int(x0 * 1254):int(x1 * 1254)]
            visible = alpha[int(y0 * 1254):int(y1 * 1254), int(x0 * 1254):int(x1 * 1254)]
            colors = crop[visible]
            copper = (colors[:, 0] > 170) & (colors[:, 1] > 120) & (colors[:, 2] < 150)
            green = (colors[:, 1] > colors[:, 0] + 15) & (colors[:, 1] > colors[:, 2] + 15)
            black = np.max(colors, axis=1) < 50
            self.assertLess(float(copper.mean()), 0.02)
            self.assertGreater(float((green | black).mean()), 0.85)
        star_boxes = ((0.725, 0.590, 0.760, 0.625), (0.681, 0.762, 0.695, 0.776))
        for x0, y0, x1, y1 in star_boxes:
            crop = rgb[int(y0 * 1254):int(y1 * 1254), int(x0 * 1254):int(x1 * 1254)]
            visible = alpha[int(y0 * 1254):int(y1 * 1254), int(x0 * 1254):int(x1 * 1254)]
            colors = crop[visible]
            copper = (colors[:, 0] > 170) & (colors[:, 1] > 120) & (colors[:, 2] < 150)
            self.assertGreater(float(copper.mean()), 0.75)

    def test_cirno_mask_colour_is_copper_not_opening(self) -> None:
        profile = convert.load_profile("cirno")
        image = convert.read_source(PCB_ROOT / "cirno" / profile["source"])
        board = convert.detect_board(image, profile)
        materials = convert.classify_materials(image, board, profile)
        self.assertGreater(int(np.count_nonzero(materials["mask_copper"])), 100_000)
        for name in ("copper", "fr4", "mask_copper"):
            materials[name], _ = convert.remove_compact_specks(materials[name], profile)
        layers, _ = convert.apply_profile_overrides(materials, board, profile)
        mask_copper = materials["mask_copper"]
        self.assertFalse(np.any(mask_copper & ~layers["copper"]))
        self.assertFalse(np.any(mask_copper & layers["opening"]))
        self.assertFalse(np.any(layers["ink"] & layers["copper"]))
        # Coordinates verified against cirno/generated/artwork.png at HEAD:
        # (669, 146) right butterfly bow, RGB (0, 100, 185);
        # (540, 909) skirt face, RGB (1, 100, 185);
        # (424, 1310) left shoe upper, RGB (3, 100, 183).
        for x, y in ((669, 146), (540, 909), (424, 1310)):
            self.assertTrue(mask_copper[y, x], (x, y))
            self.assertTrue(layers["copper"][y, x], (x, y))
            self.assertFalse(layers["opening"][y, x], (x, y))
        # (481, 274) hair strand outline, RGB (1, 38, 94) ~= #032B50: bare FR4
        # under soldermask, so it must stay out of the copper layer.
        x, y = 481, 274
        self.assertTrue(layers["ink"][y, x], (x, y))
        self.assertFalse(layers["copper"][y, x], (x, y))

    def test_marisa_and_reimu_outputs_unaffected_by_cirno_copper_change(self) -> None:
        for role in ("marisa", "reimu"):
            profile = convert.load_profile(role)
            image = convert.read_source(PCB_ROOT / role / profile["source"])
            board = convert.detect_board(image, profile)
            materials = convert.classify_materials(image, board, profile)
            self.assertFalse(np.any(materials["mask_copper"]), role)
            for name in ("copper", "fr4", "mask_copper"):
                materials[name], _ = convert.remove_compact_specks(materials[name], profile)
            layers, _ = convert.apply_profile_overrides(materials, board, profile)
            np.testing.assert_array_equal(layers["metal"], layers["copper"], err_msg=role)
            np.testing.assert_array_equal(self.layer(role, "02_Top_Copper"), layers["copper"], err_msg=role)
            # With an empty mask-covered class the copper layer stays inside the opening.
            self.assertFalse(np.any(layers["copper"] & ~layers["opening"]), role)

    def test_silk_is_only_despeckled_where_the_profile_asks(self) -> None:
        # Reimu's artwork carries hundreds of intentional sub-6 px silk dots; the compact
        # rule would delete 694 of its 923 components if silk were cleaned unconditionally.
        self.assertFalse(convert.load_profile("reimu")["cleanup"].get("cleanup_silk"))
        self.assertFalse(convert.load_profile("marisa")["cleanup"].get("cleanup_silk"))
        self.assertTrue(convert.load_profile("cirno")["cleanup"].get("cleanup_silk"))
        for role, minimum in (("marisa", 80), ("reimu", 900)):
            silk = self.layer(role, "04_Top_Silkscreen")
            count, _, _, _ = cv2.connectedComponentsWithStats(silk.astype(np.uint8), 8)
            self.assertGreater(count - 1, minimum, role)

    def test_cirno_hem_motif_band_and_teeth(self) -> None:
        profile = convert.load_profile("cirno")
        image = convert.read_source(PCB_ROOT / "cirno" / profile["source"])
        board = convert.detect_board(image, profile)
        materials = convert.classify_materials(image, board, profile)
        stats = convert.apply_motif_rules(materials, board, profile)
        # The nine enclosed triangles plus the link strip are one continuous opening: a real
        # comb keeps its teeth joined by a base, so the exported region must be a single piece.
        self.assertEqual(stats["teeth_components"], 1)
        self.assertAlmostEqual(stats["band_pixels"], 15078, delta=300)
        self.assertAlmostEqual(stats["teeth_pixels"], 4594, delta=150)
        copper = self.layer("cirno", "02_Top_Copper")
        opening = self.layer("cirno", "03_Top_SolderMask")
        silk = self.layer("cirno", "04_Top_Silkscreen")
        fr4 = self.layer("cirno", "05_FR4_Openings")
        # Requested polarity: the band is resist over bare FR4 (no copper, not opened) and the
        # triangles it encloses plus their link strip are bare-FR4 openings.
        for point in ((700, 1010), (820, 960), (760, 1000), (800, 975), (730, 1005)):
            x, y = point
            self.assertFalse(copper[y, x], point)
            self.assertFalse(opening[y, x], point)
            self.assertFalse(fr4[y, x], point)
            self.assertFalse(silk[y, x], point)
        for point in ((801, 943), (755, 963), (701, 992), (648, 1025), (621, 1039), (646, 1026)):
            x, y = point
            self.assertFalse(copper[y, x], point)
            self.assertTrue(opening[y, x], point)
            self.assertTrue(fr4[y, x], point)
            self.assertFalse(silk[y, x], point)
        roi = np.zeros_like(copper)
        roi[900:1130, 560:910] = True
        hem = fr4 & roi
        self.assertEqual(cv2.connectedComponentsWithStats(hem.astype(np.uint8), 8)[0] - 1, 1)
        self.assertFalse(np.any(hem & ~opening))
        self.assertFalse(np.any(hem & copper))

    def test_cirno_hairline_specks_are_removed_without_eating_linework(self) -> None:
        for name, expected_small in (("02_Top_Copper", 5), ("04_Top_Silkscreen", 4)):
            mask = self.layer("cirno", name)
            count, _, stats, _ = cv2.connectedComponentsWithStats(mask.astype(np.uint8), 8)
            areas = stats[1:, cv2.CC_STAT_AREA]
            widths = stats[1:, cv2.CC_STAT_WIDTH]
            heights = stats[1:, cv2.CC_STAT_HEIGHT]
            hairlines = (areas <= 40) & (np.minimum(widths, heights) <= 2)
            self.assertEqual(int(hairlines.sum()), 0, name)
            # What is left below 20 px is deliberate artwork, not 1-2 px slivers: every
            # survivor is at least 3 px in both directions.
            small = areas < 20
            self.assertLessEqual(int(small.sum()), expected_small, name)
            self.assertGreaterEqual(int(np.minimum(widths, heights)[small].min()), 3, name)
            # Elongated linework survives: the widest remaining component still spans the artwork.
            self.assertGreater(int(areas.max()), 10_000, name)

    def test_masks_are_binary_subsets_and_board_is_solid(self) -> None:
        for role in convert.ROLE_NAMES:
            board = self.layer(role, "01_Edge_Cuts")
            copper = self.layer(role, "02_Top_Copper")
            opening = self.layer(role, "03_Top_SolderMask")
            silk = self.layer(role, "04_Top_Silkscreen")
            fr4 = self.layer(role, "05_FR4_Openings")
            self.assertFalse(np.any(copper & fr4), role)
            self.assertFalse(np.any(fr4 & ~opening), role)
            self.assertFalse(np.any(silk & opening), role)
            # Copper carries mask-covered artwork, so it is no longer a subset of the
            # opening; every opening pixel is instead either copper or bare FR4.
            self.assertFalse(np.any(opening & ~(copper | fr4)), role)
            self.assertFalse(np.any((copper | opening | silk | fr4) & ~board), role)
            count, _, _, _ = cv2.connectedComponentsWithStats(board.astype(np.uint8), 8)
            contours, hierarchy = cv2.findContours(board.astype(np.uint8), cv2.RETR_CCOMP, cv2.CHAIN_APPROX_SIMPLE)
            holes = 0 if hierarchy is None else np.count_nonzero(hierarchy[0, :, 3] >= 0)
            self.assertEqual(count, 2, role)
            self.assertEqual(holes, 0, role)
            for name in convert.LAYER_NAMES:
                values = cv2.imread(str(self.output(role) / "layers" / f"{name}.png"), cv2.IMREAD_GRAYSCALE)
                self.assertLessEqual(set(np.unique(values).tolist()), {0, 255}, role)
        source = cv2.imread(str(PCB_ROOT / "reimu" / "generated" / "artwork.png"), cv2.IMREAD_COLOR)
        composite = cv2.imread(str(self.output("reimu") / "layers" / "00_Composite.png"), cv2.IMREAD_UNCHANGED)
        source_dark = np.max(source, axis=2) <= 20
        visible_dark = source_dark & self.layer("reimu", "01_Edge_Cuts")
        self.assertGreater(int(np.count_nonzero(visible_dark)), 1000)
        rgb = composite[:, :, :3][:, :, ::-1]
        self.assertTrue(np.all(rgb[visible_dark] == np.array([0, 0, 0], dtype=np.uint8)))

    def test_role_exports_are_deterministic(self) -> None:
        selected = ("layers/00_Composite.png", "layers/02_Top_Copper.png", "layers/05_FR4_Openings.png", "svg/02_Top_Copper.svg", "dxf/02_Top_Copper.dxf", "dxf/PCB_ART_ALL_LAYERS.dxf", "metadata.json")
        for role in convert.ROLE_NAMES:
            output = self.output(role)
            first = {name: hashlib.sha256((output / name).read_bytes()).hexdigest() for name in selected}
            convert.convert_role(role, 100.0)
            second = {name: hashlib.sha256((output / name).read_bytes()).hexdigest() for name in selected}
            self.assertEqual(first, second, role)

    def test_role_dxf_layers_match_merged_file_and_normalization(self) -> None:
        for role in convert.ROLE_NAMES:
            output = self.output(role) / "dxf"
            single_paths = [output / f"{name}.dxf" for name in convert.LAYER_NAMES]
            merged_path = output / "PCB_ART_ALL_LAYERS.dxf"
            singles = [read_lwpolylines(path)[1] for path in single_paths]
            merged = read_lwpolylines(merged_path)[1]
            self.assertEqual(len(merged), sum(map(len, singles)), role)
            self.assertEqual(
                [entity["layer"] for group in singles for entity in group],
                [entity["layer"] for entity in merged],
                role,
            )
            offset = 0
            for single_group in singles:
                merged_group = merged[offset : offset + len(single_group)]
                self.assertEqual(single_group, merged_group, role)
                offset += len(single_group)
            normalization = json.loads((self.output(role) / "metadata.json").read_text())["normalization"]
            for path in [*single_paths, merged_path]:
                text = path.read_text(encoding="ascii")
                self.assertIn("$INSUNITS\n70\n4", text)
                self.assertIn("$MEASUREMENT\n70\n1", text)
                entities = read_lwpolylines(path)[1]
                coords = [point for entity in entities for point in entity["points"]]
                self.assertTrue(all(entity["closed"] for entity in entities), role)
                self.assertLessEqual(max(max(x, y) for x, y in coords), 100.0, role)
                if path.name == "01_Edge_Cuts.dxf":
                    bbox = normalization["board_bbox_px"]
                    scale = normalization["scale_mm_per_px"]
                    # Pixel-edge extent: Potrace fitted corners stay within 1 px of the board box.
                    self.assertAlmostEqual(max(x for x, _ in coords), bbox["width"] * scale, delta=scale)
                    self.assertAlmostEqual(max(y for _, y in coords), bbox["height"] * scale, delta=scale)
            metadata = json.loads((self.output(role) / "metadata.json").read_text())
            self.assertIn("closed boundary loops", metadata["dxf_note"])
            self.assertEqual(len(metadata["outputs"]["dxf_layers"]), 6)

    def test_vector_review_renders_non_empty_contour_overlay(self) -> None:
        for role in convert.ROLE_NAMES:
            image = cv2.imread(str(self.output(role) / "vector_review.png"), cv2.IMREAD_COLOR)
            self.assertIsNotNone(image, role)
            red = (image[:, :, 2] > 150) & (image[:, :, 1] < 120) & (image[:, :, 0] < 120)
            blue = (image[:, :, 0] > 150) & (image[:, :, 1] < 170) & (image[:, :, 2] < 120)
            self.assertGreater(int(np.count_nonzero(red)), 2000, role)
            self.assertGreater(int(np.count_nonzero(blue)), 1000, role)
            self.assertGreater(len(np.unique(image.reshape(-1, 3), axis=0)), 200, role)

    def test_vector_review_regions_hold_real_boundaries(self) -> None:
        profile = convert.load_profile("cirno")
        image = convert.read_source(PCB_ROOT / "cirno" / profile["source"])
        board = convert.detect_board(image, profile)
        materials = convert.classify_materials(image, board, profile)
        for name in ("copper", "fr4"):
            materials[name], _ = convert.remove_compact_specks(materials[name], profile)
        layers, _ = convert.apply_profile_overrides(materials, board, profile)
        layers["edge"] = board
        info = convert.normalization(board, 100.0)
        regions = convert.review_regions(layers, info["board_bbox_px"], 4)
        self.assertTrue(regions)
        for name, x0, y0, x1, y1 in regions:
            crop = layers[convert.LAYER_MASK_KEYS[name]][info["board_bbox_px"]["y"] + y0 : info["board_bbox_px"]["y"] + y1, info["board_bbox_px"]["x"] + x0 : info["board_bbox_px"]["x"] + x1]
            coverage = float(np.count_nonzero(crop)) / crop.size
            # A solid interior or a fully empty crop would render one meaningless rectangle.
            self.assertGreater(coverage, 0.10, (name, x0, y0))
            self.assertLess(coverage, 0.90, (name, x0, y0))
            self.assertTrue(convert.vector_loops(crop, 0, 0), (name, x0, y0))

    def test_metadata_reports_real_vectorization_parameters(self) -> None:
        for role in convert.ROLE_NAMES:
            metadata = json.loads((self.output(role) / "metadata.json").read_text())
            vectorization = metadata["vectorization"]
            self.assertEqual(vectorization["engine"], "Potrace")
            self.assertEqual(vectorization["turdsize"], 0)
            self.assertEqual(vectorization["alphamax"], 0.8)
            self.assertEqual(vectorization["backend"], "geojson")
            self.assertIn("potrace.sourceforge.net", vectorization["source"])
            self.assertNotIn("dxf_flatten_chord_tolerance_mm", vectorization)
            self.assertIn("not a geometric error guarantee", vectorization["tessellation_note"])
            self.assertEqual(set(vectorization["layer_loops"]), set(convert.LAYER_NAMES))
            self.assertTrue(all(count > 0 for count in vectorization["layer_loops"].values()), role)

    def test_diagonal_silhouette_does_not_split_into_sliver_rings(self) -> None:
        # A silhouette that only connects diagonally at its stair corners must stay one ring.
        # Potrace's default --turnpolicy minority splits it into stray sliver rings that do not
        # exist in the mask (reimu 01_Edge_Cuts produced 10 rings for 1 connected component).
        mask = np.zeros((60, 60), dtype=bool)
        for step in range(50):
            mask[5 + step, 5 + step] = True
            mask[5 + step, 6 + step] = True
        components, _ = cv2.connectedComponents(mask.astype(np.uint8), connectivity=8)
        self.assertEqual(components - 1, 1)
        loops = convert.vector_loops(mask, 0, 0)
        self.assertEqual(len(loops), 1)
        self.assertGreater(len(loops[0]), 8)

    def test_real_edge_cut_layers_stay_single_component(self) -> None:
        for role in convert.ROLE_NAMES:
            edge = convert.vector_loops(self.layer(role, "01_Edge_Cuts"), 0, 0)
            self.assertGreaterEqual(len(edge), 1, role)
            # Solid silhouette plus at most Potrace's own smoothing artifacts; never sliver rings.
            slivers = [loop for loop in edge if abs(cv2.contourArea(np.asarray(loop, np.float32))) < 20.0]
            self.assertLessEqual(len(slivers), 2, role)

    def test_loop_topology_counts_match_mask(self) -> None:
        # Rasterisation-independent fidelity check: a set of simple closed rings describing a
        # binary mask must have exactly one ring per connected component plus one per hole.
        # This catches merged, split or invented boundaries without depending on any particular
        # fill/resample method (cv2.fillPoly on pixel-edge coords biases by half a pixel).
        for role in convert.ROLE_NAMES:
            for name in convert.LAYER_NAMES:
                mask = self.layer(role, name)
                rings = convert.vector_loops(mask, 0, 0)
                components = cv2.connectedComponents(mask.astype(np.uint8), connectivity=8)[0] - 1
                _, hierarchy = cv2.findContours(
                    mask.astype(np.uint8), cv2.RETR_CCOMP, cv2.CHAIN_APPROX_SIMPLE
                )
                holes = 0 if hierarchy is None else int(np.count_nonzero(hierarchy[0][:, 3] >= 0))
                self.assertEqual(len(rings), components + holes, f"{role}/{name}")

    def test_cirno_wing_gaps_open_after_vectorization(self) -> None:
        # The four wing-gap samples must stay open in the reconstructed region, not only in the
        # PNG masks: an eroded gap would silently close a real soldermask opening.
        def evenodd(rings: list[list[tuple[float, float]]], shape: tuple[int, int], ss: int = 8) -> np.ndarray:
            """Fill rings given in pixel-EDGE coords, sampling pixel centres (x + 0.5)."""
            height, width = shape
            big = np.zeros((height * ss, width * ss), np.uint8)
            for ring in rings:
                one = np.zeros_like(big)
                cv2.fillPoly(one, [np.round(np.asarray(ring, float) * ss).astype(np.int32)], 1)
                big = np.logical_xor(big, one).astype(np.uint8)
            return big[ss // 2 :: ss, ss // 2 :: ss].astype(bool)

        profile = convert.load_profile("cirno")
        board = self.layer("cirno", "01_Edge_Cuts")
        opening = self.layer("cirno", "03_Top_SolderMask")
        copper = self.layer("cirno", "02_Top_Copper")
        reconstructed = evenodd(convert.vector_loops(opening, 0, 0), board.shape)
        self.assertTrue(reconstructed.any())
        for x, y in profile["fixed_samples_px"]:
            # 3x3 local share tolerates Potrace's sub-pixel edge shift without hiding a closure.
            share = float(reconstructed[max(0, y - 1) : y + 2, max(0, x - 1) : x + 2].mean())
            self.assertGreaterEqual(share, 0.5, (x, y))
            self.assertFalse(bool(copper[y, x]), (x, y))

    def test_size_argument_rejects_above_limit(self) -> None:
        with self.assertRaises(SystemExit):
            convert.parse_args(["--role", "cirno", "--max-size-mm", "100.01"])

    def test_cli_works_from_an_unrelated_working_directory(self) -> None:
        result = subprocess.run(
            [sys.executable, str(PCB_ROOT / "tools" / "convert.py"), "--all"],
            cwd="/tmp",
            text=True,
            capture_output=True,
            check=True,
        )
        for role in convert.ROLE_NAMES:
            self.assertIn(f"{role}: {role}/output validation PASS", result.stdout)
            dxf_dir = self.output(role) / "dxf"
            self.assertEqual(len(list(dxf_dir.glob("*.dxf"))), 6)


if __name__ == "__main__":
    unittest.main()
