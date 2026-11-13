# Spec Contract: Unified PCB artwork processing

- **Created**: 2026-11-13
- **Status**: Completed
- **Target Files/Modules**: PCB tools, role configurations, inputs, outputs, archives

## 1. Core Objective
Provide one repeatable PCB artwork workflow for Cirno, Marisa and Reimu, with consistently organized assets, bounded SVG dimensions and component-free artwork masks.

## 2. Hard Constraints & Negative Rules (Non-negotiables)
- [x] **C-01**: Preserve source/reference images and prior outputs through explicit archival moves; never delete or silently replace unrelated untracked assets.
- [x] **C-02**: Do not infer hidden copper wiring from surface artwork or claim fabrication readiness.
- [x] **C-03**: Preserve Cirno wing-gap FR4 openings and Marisa broom green/black material correction.
- [x] **C-04**: Preserve small intentional linework; no broad majority filtering that erases thin strokes.

## 3. Atomized Acceptance Criteria (Checklist)
- [x] **AC-01**: A single CLI exports all three roles from any working directory using explicit role profiles; no active independent role-specific pipeline copies.
- [x] **AC-02**: Each role has consistent references/, generated/ where applicable, output/, archive/ organization; a concise PCB README identifies current sources and rebuild commands.
- [x] **AC-03**: Every current SVG uses mm units, preserves aspect ratio, and has width and height <=100 mm; default longest board-bbox edge is 100 mm. All SVG layers share a common viewBox and scale. Report normalization, not physical measurement.
- [x] **AC-04**: Cirno's six known LED package regions are restored to continuous exposed silver artwork in exported masks; there is no FR4 or white-silk package residue in those regions. Same component-removal mechanism applies to known Marisa LEDs when appropriate.
- [x] **AC-05**: Small isolated segmentation noise is removed conservatively with documented thresholds; before/after close-up visibly demonstrates Cirno LED cleanup.
- [x] **AC-06**: Future generation prompts request bare PCB artwork, omit LED packages/pads/white package silhouettes/reflections, and reconstruct continuous artwork underneath components, with material constraints retained.
- [x] **AC-07**: PNG masks are binary and consistent size, no layers outside board, copper and FR4 are subsets of mask opening, silk/openings do not overlap, board remains one solid component without wing-gap cutouts.
- [x] **AC-08**: Meaningful regression checks cover portrait/landscape scaling, SVG hole semantics, fixed Cirno wing gaps, component-removal ROIs and deterministic role rebuilds.
- [x] **AC-09**: Current composites and five-layer review montages are generated, together with metadata and a clear list of unverifiable fabrication details.

## 4. Edge Cases & Boundary Conditions
- Model images may have magenta, black, alpha or white backgrounds; material profiles differ by role.
- Original LED packages are objects, not silk artwork. Removing white only is insufficient: silver/green/black package edges must also be replaced within explicit bounded ROIs.
- Historical SVG/DXF artifacts stay archived and are not represented as current 100 mm exports.
- Existing untracked PCB/cirno/cirno_1.png and PCB/marisa/_ai_final_layers/ must be retained; place in clearly labeled references/archive locations if moved.
- Generated metadata/README paths must follow moves. References are not allowed to point to obsolete filenames.

## 5. Execution & Verification Log
- [x] Initial requirements persisted and screenshot inspected.
- [x] Implementation: profile-driven `PCB/tools/convert.py`, role organization, archives, current outputs and documentation.
- [x] Automated checks: `python3 -m unittest discover -s PCB/tests -v` passed all 9 tests. Three-role CLI and 15 current SVG dimensions passed. Fixed samples only read masks; Reimu dark features are regression-checked.
- [x] Main-agent image review: Cirno component-removal before/after, Marisa stars and green/black broom, Reimu dark details inspected. All 59 previously tracked PCB file contents preserved by SHA-256; migration manifest verified from PCB/. Fabrication readiness remains explicitly unverified.
