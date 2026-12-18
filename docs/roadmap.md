---
type: roadmap
title: BLastro Roadmap
description: Planned future features and open TODOs across astronomical processing, UI & UX, and the PCL Bridge.
tags: [roadmap, todo, architecture]
resource: .
timestamp: 2026-12-18T13:25:00Z
---

# BLastro Roadmap

This document tracks planned future features and open TODOs.

---

## Astronomical Processing
- **Masks & Selection System**: Luminance masks, Range Selection, Star Masks, Color Masks, and mask application/inversion across algorithms.
- **Green Noise Removal (SCNR)**: Average-neutral and maximum-neutral green cast suppression.
- **Background Extraction Division Mode**: Multiplicative division alongside additive subtraction for vignetting and flat-field gradient correction.
- **Channel Split / Recombination & Narrowband Palette Composer**: Dedicated Split RGB/CFA, LRGB Combination, SHO/HOO/Foraxx mixer with live preview, and Linear Fit channel matching.
- **Subframe Quality Weighting & Modern Rejection in Stacking**: Automatic PSF-SNR/FWHM/noise weighting, Generalized ESD and Linear Fit Clipping, Local Normalization, and rejection map outputs.

## UI & UX
- **Disk-Backed Undo/Redo Swap**: Extend the bounded in-memory Undo/Redo stack (`WorkspaceImageWindow`, default 20 steps) to optionally evict older image checkpoints to temporary disk swap files for deep history on large mosaics/stacks.

## PCL Bridge
- Continue implementing required unimplemented PCL API functions as third-party plugins exercise them.
- Audit uncalled PCL initialization hooks to determine which modules rely on them.
