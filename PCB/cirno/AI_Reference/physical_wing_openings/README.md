# Physical Wing Openings Export

`generated_sunburst.png` is segmented into binary review masks and a flat-color RGBA composite. The exporter uses OpenCV and NumPy.

Run from any working directory:

```bash
python3 /path/to/physical_wing_openings/export_layers.py
```

Or specify source and output paths positionally, or with `--source` and `--outdir`.

- `exported_layers/layers/`: composite and five binary PNG masks.
- `exported_layers/svg/`: independent SVG paths using even-odd fill.
- `exported_layers/layers_montage.png`: layer overview.
- `exported_layers/comparison.png`: source, composite and references.
- `exported_layers/metadata.json`: thresholds, fixed sample checks and limitations.

SVG dimensions use the board bounding box normalized to 88 mm height; this is not a measured board size. The copper mask represents visible silver-gray artwork; hidden copper is unknown. LED silk exclusions are manual ROIs. These artwork-derived files are not a DRC-checked fabrication design. No DXF is exported.
