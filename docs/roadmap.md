---
type: roadmap
title: BLastro Roadmap
description: Planned future features and open TODOs across Core & Algorithms, UI & UX, and the PCL Bridge.
tags: [roadmap, todo, architecture]
resource: .
timestamp: 2026-12-16T21:00:00Z
---

# BLastro Roadmap

This document tracks planned future features and open TODOs.

---

## Core & Algorithms
- **CFA Sparse Drizzle (Optional OSC Enhancement)**: Implement true un-debayered Bayer/CFA sparse drizzle (drizzling raw Bayer photosites directly into their native R/G/B channels without prior demosaicing) as an optional mode alongside the existing debayer-first RGB drizzle pipeline.

## UI & UX
- **Disk-Backed Undo/Redo Swap**: Extend the bounded in-memory Undo/Redo stack (`WorkspaceImageWindow`, default 20 steps) to optionally evict older image checkpoints to temporary disk swap files for deep history on large mosaics/stacks.

## PCL Bridge
- Continue implementing required unimplemented PCL API functions as third-party plugins exercise them.
- Audit uncalled PCL initialization hooks to determine which modules rely on them.
