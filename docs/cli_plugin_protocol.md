---
type: plugin
title: BLastro CLI Plugin Protocol (Schema-Driven External Plugins)
description: Specification for third-party out-of-process CLI plugins in BLastro, wire-compatible with the RC-Astro CLI v6 JSON schema and NDJSON streaming protocol.
tags: [plugins, cli, schema, ndjson, third-party, rc-astro, architecture]
resource: algorithms/
timestamp: 2026-12-18T14:00:00Z
---

# BLastro CLI Plugin Protocol

BLastro supports rich, native-UI third-party plugins **without C++ ABI coupling, Qt version lockstep, or shared-library crash risk** by using a **schema-driven CLI protocol** that is **100% wire-compatible with the RC-Astro CLI v6 protocol** (already implemented in `RcAstroClient`, `RcAstroAlgorithm`, and `RcAstroDialog`).

A plugin is simply **an executable binary (or executable script)** written in any language (Python, Rust, C++, Go, etc.) that implements three CLI invocations:
1. `<plugin> --json` — advertise available tools.
2. `<plugin> <key> --json` — describe a tool's parameters, UI groups, modes, and conditional rules.
3. `<plugin> <key> <input.fits> -o <output.fits> --json [flags...]` — process an image and stream NDJSON progress/status events.

BLastro automatically builds a persistent native Qt6 MDI dialog from the schema and gives every plugin **Presets (`PresetBar`), Undo/Redo, `OperationHistory`, multi-output workspace registration, `--run-algo`, and `--run-workflow` support for free**.

---

## 1. Plugin Discovery & Registration

Because plugins are standalone executables, integrating a new plugin requires only registering its binary path (or dropping it into the plugins directory):

1. **Auto-Discovery Folder** (planned): `<AppConfigLocation>/cli_plugins/`
   - Linux: `~/.config/BLastro/cli_plugins/`
   - macOS: `~/Library/Application Support/BLastro/cli_plugins/`
   - Windows: `%APPDATA%\BLastro\cli_plugins\`
   - Any executable file directly inside `cli_plugins/` (or `<cli_plugins>/<plugin_name>/<executable>`) is probed on startup.
2. **Explicit Binary List in Preferences**: Users can add/remove arbitrary plugin executable paths (e.g., `/usr/local/bin/rc-astro`, `~/tools/my-astro-plugin`) in **File -> Preferences -> Plugins**.
3. **Icons**: If `<canonical-binary-dir>/rsc/<key>.svg` exists, BLastro automatically uses it as the menu and dialog window icon for tool `<key>`.

> [!TIP]
> Because every plugin is an independent executable, existing CLI tools that don't speak this protocol natively (such as **StarNet2** or **GraXpert**) can either be integrated via built-in C++ algorithms *or* wrapped in a ~100-line Python/Go shim binary that translates this protocol to their native flags — requiring zero changes to BLastro itself.

---

## 2. Protocol Specification (Wire-Compatible with RC-Astro v6)

All JSON payloads are UTF-8 encoded and written to `stdout`. Diagnostic/unstructured errors may be written to `stderr`.

### 2.1 Discovery: `<plugin> --json`

Returns a single JSON object listing the tool(s) provided by this binary. A binary may provide a single tool or a suite of related tools.

```json
{
  "schemaVersion": 6,
  "cliVersion": "1.0.0",
  "devices": [
    { "id": "auto", "kind": "auto", "device": "gpu0" },
    { "id": "gpu0", "kind": "gpu", "name": "NVIDIA RTX 4080" },
    { "id": "cpu", "kind": "cpu", "name": "CPU" }
  ],
  "products": [
    {
      "key": "scnr",
      "name": "SCNR",
      "displayName": "Green Noise Removal (SCNR)",
      "mlVersions": []
    }
  ]
}
```

| Field | Required | Description |
| :--- | :--- | :--- |
| `schemaVersion` | Yes | Protocol schema version (currently `6`). Unknown newer fields are ignored with a warning. |
| `cliVersion` | Optional | Human-readable version string of the plugin binary. |
| `products` | Yes | Non-empty array of tool summaries: `key` (CLI subcommand, required), `name`, `displayName` (UI title), optional `mlVersions` (array of numbers, highest first), optional `license` object. |
| `devices` | Optional | Compute device choices (`id`, `kind`: `"auto"\|"gpu"\|"cpu"`, optional `device`, `name`). Omit if the tool does not expose device selection. |
| `account` / `activationUrl` | Optional | Commercial licensing metadata (used by RC-Astro; omit for free/OSS plugins). |

---

### 2.2 Tool Schema: `<plugin> <key> --json [--host BLastro-X.Y.Z]`

Returns a single JSON object describing the UI layout and CLI flags for tool `<key>`.

```json
{
  "schemaVersion": 6,
  "cliVersion": "1.0.0",
  "key": "scnr",
  "name": "SCNR",
  "displayName": "Green Noise Removal (SCNR)",
  "parameters": [
    {
      "name": "protection",
      "label": "Protection Method",
      "flag": "--protection",
      "type": "enum",
      "default": "average_neutral",
      "description": "Algorithm used to cap the green channel.",
      "options": [
        { "value": "average_neutral", "label": "Average Neutral" },
        { "value": "maximum_neutral", "label": "Maximum Neutral" }
      ]
    },
    {
      "name": "amount",
      "label": "Amount",
      "flag": "--amount",
      "type": "float",
      "min": 0.0,
      "max": 1.0,
      "precision": 2,
      "default": 1.0,
      "description": "Blend strength (0 = none, 1 = full)."
    },
    {
      "name": "preserve_lightness",
      "label": "Preserve Lightness",
      "flag": "--preserve-lightness",
      "type": "bool",
      "default": true,
      "description": "Maintains CIE L* luminance after green attenuation."
    }
  ],
  "groups": [
    {
      "name": "main",
      "label": "SCNR Settings",
      "params": ["protection", "amount", "preserve_lightness"]
    }
  ],
  "modes": []
}
```

#### Parameter Object Fields (`parameters[]`)

| Field | Type | Default | Description |
| :--- | :--- | :--- | :--- |
| `name` | string | *(req)* | Internal identifier used in presets, workflows, and `visibleIf`/`disabledIf` expressions. |
| `label` | string | `name` | Human-readable label shown in the Qt dialog. |
| `flag` | string | `""` | CLI flag passed when executing (e.g. `"--amount"`). If empty or `guiOnly: true`, the parameter is UI-only and never passed on the command line. |
| `type` | string | `"float"` | `"float"`, `"int"`, `"bool"`, or `"enum"`. |
| `default` | varies | `0` / `false` / `""` | Default value matching `type`. |
| `min` / `max` | number | — | Bounds for `float`/`int` sliders and spinboxes. |
| `precision` | int | `2` | Decimal places for `float` spinboxes and CLI formatting. |
| `unit` | string | `""` | Optional suffix unit (e.g. `"px"`, `"%"`). |
| `logarithmic` | bool | `false` | Maps slider position logarithmically between `min` (> 0) and `max`. |
| `options` | array | `[]` | For `"enum"`: array of `"value"` strings or `{"value": "...", "label": "..."}` objects. |
| `description` | string | `""` | Plain-text tooltip. |
| `detailedDescriptionHtml` | string | `""` | Rich HTML tooltip (takes precedence over `description` when present). |
| `visibleIf` | string | `""` | Boolean expression controlling row visibility. |
| `disabledIf` | string | `""` | Boolean expression controlling enabled state. |
| `disabledValue` | varies | — | Value substituted when `disabledIf` evaluates to `true`. |

#### Groups (`groups[]`) & Modes (`modes[]`)
- **`groups[]`**: Optional `QGroupBox` sections with `name`, `label`, `description`, `visibleIf`, `params` (ordered list of parameter `name`s), and `modes` (ordered list of mode `name`s). Any parameter not placed in a group is rendered in a default section.
- **`modes[]`**: Optional mutually exclusive mode toggles (`name`, `label`, `flag`, `description`, `detailedDescriptionHtml`, `pins`). When active, `pins` is a JSON object (`{"paramName": value}`) that locks those parameters to fixed values in the UI, and `flag` is passed on the CLI.

#### Condition Expression Grammar (`visibleIf` / `disabledIf`)
Evaluated by BLastro's recursive-descent parser (`RcAstroClient::evaluateCondition`):
```text
expr      := orExpr
orExpr    := andExpr ( '||' andExpr )*
andExpr   := unaryExpr ( '&&' unaryExpr )*
unaryExpr := '!' unaryExpr | '(' expr ')' | IDENT
```
Identifiers resolve against boolean parameters directly, or numeric parameters as `abs(val) > 1e-12`.

---

### 2.3 Execution: `<plugin> <key> <input.fits> -o <output.fits> --json [flags...]`

BLastro writes the workspace image to a 32-bit float FITS file (`BITPIX = -32`) inside a `QTemporaryDir`, invokes the plugin, and reads back the output FITS file(s).

#### CLI Argument Serialization Rules
- Positional/base arguments: `<key> <input.fits> -o <output.fits> --json --host BLastro-<version>`
- Optional compute device (when `devices` is non-empty): `--device <id>`
- Optional model version (when `mlVersions` is non-empty): `--ml-version <ver>`
- Parameters (for each non-`guiOnly` parameter):
  - `bool`: passes `<flag>` when `true` (omitted when `false`).
  - `float` / `int` / `enum`: passes `<flag> <value>`.
- Active mode (if any): passes `<mode.flag>`.

#### NDJSON Streaming Output (`stdout`)
During execution, the plugin writes one JSON object per line (`\n`-delimited) to `stdout`:

| `event` | Fields | BLastro Handling |
| :--- | :--- | :--- |
| `"progress"` | `done` (`0..100` float/int) | Updates the dialog progress bar and `ProgressCallback`. |
| `"status"` | `phase`, `message`, optional `output` (filepath) | Logs `message` to Process Console. When `phase == "complete"` and `output` is provided, records `output` so **companion outputs** (e.g., star layers, masks, background models) are automatically loaded into `WorkspaceRegistry`! |
| `"warning"` | `message` | Logs warning in Process Console (`Logger::warning`). |
| `"error"` | `message` | Logs error and surfaces it as the failure reason if exit code != 0. |
| `"info"` | `topic` (`"version"`, `"device"`, `"modelDownload"`, `"license"`, `"update"`, etc.) | Logged cleanly as structured status info. |

Non-JSON lines on `stdout` are safely forwarded as plain info logs.

#### Exit Codes
- `0`: Success. BLastro reads `<output.fits>` (and any additional files reported via `status` / `phase: "complete"`).
- `77`: Optional commercial license required (surfaces license prompt if plugin uses licensing).
- Any other non-zero code: Failure; BLastro reports the last `"error"` event message or `stderr`.

---

## 3. Image Data & Metadata Contract

- **Format**: 32-bit IEEE floating-point FITS (`BITPIX = -32`), single-plane (`NAXIS = 2`) for grayscale or 3-plane (`NAXIS = 3, NAXIS3 = 3`, R/G/B) for RGB, normalized to `[0.0, 1.0]` (linear values may slightly exceed bounds).
- **Orientation (`ROWORDER`)**: BLastro records the input image's `ROWORDER` (`TOP-DOWN` vs `BOTTOM-UP`). If the plugin writes a different `ROWORDER`, BLastro automatically flips the returned image vertically so orientation always matches.
- **Metadata Preservation**: BLastro preserves the input image's WCS solution, FITS keywords, and `OperationHistory`, and appends any new `HISTORY` cards written by the plugin.
- **Companion Outputs**: Any secondary FITS file emitted via `{"event":"status","phase":"complete","output":"/path/to/output-stars.fits"}` (or `output_stars.fits`) has its `output-`/`output_` prefix stripped and hyphens normalized to underscores, registering as `<outputName>_<suffix>` (e.g., `<outputName>_stars`, deduplicated via `uniqueWorkspaceName`) for PixelMath compatibility with the same `ROWORDER` and metadata preservation.
- **History Labels**: `OperationHistory` records CLI plugin executions using the product's `displayName` (`product_name`, e.g., `StarXTerminator`, falling back to `product` key if omitted).

---

## 4. Minimal Third-Party Plugin Example (Python 3)

A complete, working BLastro plugin needs only Python's standard library + `numpy`/`astropy` (or `scipy`):

```python
#!/usr/bin/env python3
"""Minimal BLastro CLI Plugin example: Average-Neutral SCNR."""
import argparse, json, sys
import numpy as np
from astropy.io import fits

SCHEMA_VERSION = 6
TOOL_KEY = "scnr"

PRODUCTS_DOC = {
    "schemaVersion": SCHEMA_VERSION,
    "cliVersion": "1.0.0",
    "products": [
        {"key": TOOL_KEY, "name": "SCNR", "displayName": "Green Noise Removal (SCNR)"}
    ],
}

TOOL_SCHEMA = {
    "schemaVersion": SCHEMA_VERSION,
    "cliVersion": "1.0.0",
    "key": TOOL_KEY,
    "name": "SCNR",
    "displayName": "Green Noise Removal (SCNR)",
    "parameters": [
        {
            "name": "amount",
            "label": "Amount",
            "flag": "--amount",
            "type": "float",
            "min": 0.0,
            "max": 1.0,
            "precision": 2,
            "default": 1.0,
            "description": "Green cast suppression strength.",
        }
    ],
    "groups": [{"name": "main", "label": "Settings", "params": ["amount"]}],
}

def emit(obj):
    print(json.dumps(obj), flush=True)

def main():
    args = sys.argv[1:]
    # 1. Discovery: <plugin> --json
    if args == ["--json"]:
        print(json.dumps(PRODUCTS_DOC))
        return

    # 2. Schema query: <plugin> scnr --json [--host ...]
    if len(args) >= 2 and args[0] == TOOL_KEY and "--json" in args and "-o" not in args:
        print(json.dumps(TOOL_SCHEMA))
        return

    # 3. Execution: <plugin> scnr <input.fits> -o <output.fits> --json [--amount ...]
    p = argparse.ArgumentParser()
    p.add_argument("key")
    p.add_argument("input")
    p.add_argument("-o", "--output", required=True)
    p.add_argument("--amount", type=float, default=1.0)
    p.add_argument("--json", action="store_true")
    p.add_argument("--host", default="")
    ns = p.parse_args(args)

    emit({"event": "progress", "done": 10})
    with fits.open(ns.input) as hdul:
        data = hdul[0].data.astype(np.float32)
        header = hdul[0].header.copy()

    if data.ndim == 3 and data.shape[0] == 3:
        r, g, b = data[0], data[1], data[2]
        avg_rb = 0.5 * (r + b)
        g_new = np.minimum(g, avg_rb)
        data[1] = g * (1.0 - ns.amount) + g_new * ns.amount

    emit({"event": "progress", "done": 85})
    header["HISTORY"] = f"SCNR (amount={ns.amount:.2f})"
    fits.PrimaryHDU(data=data, header=header).writeto(ns.output, overwrite=True)
    emit({"event": "status", "phase": "complete", "output": ns.output, "message": "Done"})
    emit({"event": "progress", "done": 100})

if __name__ == "__main__":
    main()
```

Make it executable (`chmod +x blastro-scnr`), point BLastro at it (or drop it in `cli_plugins/`), and it immediately gets a native MDI dialog, presets, history, undo/redo, and workflow support.

---

## 5. Generalizing BLastro's Existing `RcAstro` Implementation

Because BLastro's RC-Astro integration already implements this exact protocol, turning it into a general **CLI Plugin** system is an incremental refactor rather than a rewrite:

| Current RC-Astro Class | Generalized Role | What Changes |
| :--- | :--- | :--- |
| `RcAstroClient` | `CliPluginClient` | Accept any binary path (not just `Preferences::resolveRcAstroBinaryPath()`); treat `license`, `devices`, and `mlVersions` as optional. |
| `RcAstroAlgorithm` | `CliPluginAlgorithm` (keep `"RcAstro"` alias for backward compatibility) | Accept `plugin` (binary id/path) + `product` (tool key); reuse exact same FITS I/O, NDJSON loop, `ROWORDER` guard, and multi-output registration. |
| `RcAstroDialog` | `CliPluginDialog` | Hide the license banner/button when the schema has no `license` object, hide the device combo when `devices` is empty, and hide the ML version combo when `mlVersions` is empty. |
| `Preferences` / `MainWindow` | Plugin registry | Store a list of configured CLI plugin binaries + scan `<AppConfigLocation>/cli_plugins/`; populate the **Postprocessing** menu dynamically per discovered plugin. |

### Limitations vs. Custom-UI Plugins
- **Best fit**: Parameter-driven tools (AI denoisers, star removers, deconvolution, filters, stretches, color/calibration tools, wrappers around StarNet2/GraXpert).
- **Not covered**: Tools requiring bespoke interactive canvases (e.g., manual control-point placement on the image canvas or interactive custom curve editors). If ever needed in the future, those are best served by an out-of-process local IPC bridge (similar to Siril 1.4's Python IPC) rather than an in-process C++ `QWidget` ABI.
