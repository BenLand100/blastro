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
- **Modern Stacking Rejection & Local Normalization**: Generalized ESD and Linear Fit Clipping rejection modes, and Local Normalization in stacking.

## Performance & I/O
- **Global Concurrent Disk Write Limiter**: Add a global bounded-concurrency write semaphore/limiter across `io/` (FITS/XISF/TIFF writers) so high-thread-count batch algorithms (Calibration, Debayer, BGE, Align/Drizzle, etc.) keep CPU processing fully parallel while capping simultaneous large-file disk writers to prevent SSD write-cache exhaustion, file fragmentation, and `vm.dirty_ratio` stalls.

## UI & UX
- **Disk-Backed Undo/Redo Swap**: Extend the bounded in-memory Undo/Redo stack (`WorkspaceImageWindow`, default 20 steps) to optionally evict older image checkpoints to temporary disk swap files for deep history on large mosaics/stacks.

## PCL Bridge
- Continue implementing required unimplemented PCL API functions as third-party plugins exercise them.
- Audit uncalled PCL initialization hooks to determine which modules rely on them.
