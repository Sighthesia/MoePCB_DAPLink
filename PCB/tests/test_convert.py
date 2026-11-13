"""Regression tests for the shared PCB art converter."""

from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

import cv2
import numpy as np

PCB_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(PCB_ROOT / "tools"))
import convert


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

    def test_masks_are_binary_subsets_and_board_is_solid(self) -> None:
        for role in convert.ROLE_NAMES:
            board = self.layer(role, "01_Edge_Cuts")
            copper = self.layer(role, "02_Top_Copper")
            opening = self.layer(role, "03_Top_SolderMask")
            silk = self.layer(role, "04_Top_Silkscreen")
            fr4 = self.layer(role, "05_FR4_Openings")
            self.assertFalse(np.any(copper & ~opening), role)
            self.assertFalse(np.any(fr4 & ~opening), role)
            self.assertFalse(np.any(silk & opening), role)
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
        selected = ("layers/00_Composite.png", "layers/02_Top_Copper.png", "layers/05_FR4_Openings.png", "svg/02_Top_Copper.svg", "metadata.json")
        for role in convert.ROLE_NAMES:
            output = self.output(role)
            first = {name: hashlib.sha256((output / name).read_bytes()).hexdigest() for name in selected}
            convert.convert_role(role, 100.0)
            second = {name: hashlib.sha256((output / name).read_bytes()).hexdigest() for name in selected}
            self.assertEqual(first, second, role)

    def test_size_argument_rejects_above_limit(self) -> None:
        with self.assertRaises(SystemExit):
            convert.parse_args(["--role", "cirno", "--max-size-mm", "100.01"])

    def test_cli_works_from_an_unrelated_working_directory(self) -> None:
        result = subprocess.run(
            [sys.executable, str(PCB_ROOT / "tools" / "convert.py"), "--role", "cirno"],
            cwd="/tmp",
            text=True,
            capture_output=True,
            check=True,
        )
        self.assertIn("cirno: cirno/output validation PASS", result.stdout)


if __name__ == "__main__":
    unittest.main()
