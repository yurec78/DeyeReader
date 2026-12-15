# 3D-printed enclosure

| Field | Value |
|-------|--------|
| **Doc version** | **1.0.0** |
| **Date** | 2026-12-15 |
| **Folder** | [`case/`](../../case/) |

Ukrainian: [../uk/case.md](../uk/case.md)

Enclosure for an **ESP32-S3** controller and up to **three** MCP2515 (CAN) modules. Current DeyeReader firmware uses **two** MCP modules (InterCAN + NPB); the third slot / CS8 is reserved.

## Files

| File | Purpose |
|------|---------|
| [`case/esp32-s3-case-3can.stl`](../../case/esp32-s3-case-3can.stl) | Mesh for slicers (Cura, PrusaSlicer, Orca, etc.) |
| [`case/esp32-s3-case-3can.3mf`](../../case/esp32-s3-case-3can.3mf) | 3MF package (convenient in modern slicers) |
| [`case/esp32-s3-case-3can.sc`](../../case/esp32-s3-case-3can.sc) | Source CAD (SolidCraft) — edit geometry here |

Print from **STL** or **3MF**. The **`.sc`** file is the editable source; do not send it straight to the printer.

## Printing (guideline)

1. Open the `.3mf` or `.stl` in your slicer.
2. Material: prefer PETG or ABS near power electronics; PLA only in a dry indoor setup.
3. Orientation: flat base on the bed; add supports if the preview shows overhangs/holes that need them.
4. After print: clean connector openings, dry-fit ESP32-S3 and MCP2515, confirm USB (COM) and RJ45/CN71 cable access.

Electrical wiring (not the case): [../ref/wiring.svg](../ref/wiring.svg) · [install.md](install.md).

## History

| Version | Date | Changes |
|---------|------|---------|
| 1.0.0 | 2026-12-15 | Files moved to `case/`, documented under docs |
