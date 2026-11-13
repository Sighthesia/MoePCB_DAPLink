# Bare PCB Artwork Prompt Template

Generate one complete front-view **bare PCB artwork** from the supplied character and physical-board references. Reconstruct the board silhouette and preserve the character linework, proportions and material palette. Show no mounted LED package, no component body, no solder-pad reflection, and no package-shaped white residue. Restore the continuous underlying artwork color beneath every removed component, including any connected webbing or FR4 opening; keep intentional thin strokes and narrow material boundaries.

Use a flat, opaque, limited material palette with transparent outside-board alpha where supported. Keep the role-specific materials from the profile: board base/ink, exposed copper artwork, soldermask openings, FR4 openings and white silkscreen. Do not infer hidden copper routes, vias, drills, electrical connectivity or fabrication dimensions from the illustration. Do not add captions, labels, UI, arrows, gradients, textures, shadows or reflections. Keep the board inside one closed silhouette, with a clean continuous edge and no arbitrary halo.

Role-specific constraints:

- **Cirno:** preserve all six wing facets, the four known FR4 gap samples and the connected wing webbing; restore each known LED region to continuous silver artwork without FR4 or white-silk package residue.
- **Marisa:** preserve the corrected lower-right broom bristles as green FR4 opening with sparse black mask strokes; do not repaint that region gold. Preserve the gold stars and remove the known LED packages as complete objects, restoring gold artwork underneath.
- **Reimu:** treat white outside-board pixels with border-connected flood classification only; retain internal white material and linework. Preserve the red mask, gray metal and yellow FR4 palette.

Output a single high-resolution artwork image with a clear front-board silhouette. Physical dimensions are assigned later by the profile-driven converter as normalized export units, not by visual inference.
