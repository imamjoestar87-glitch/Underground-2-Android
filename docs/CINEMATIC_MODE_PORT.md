# Cinematic Mode (Free Roam only)

Target branch: `feature/cinematic-mode`

## Scope

Add a Cinematic Mode to the Android port of Need for Speed: Underground 2.
It must be available in Free Roam only. It must not change race cameras,
vehicle physics, AI, handling, or the normal pause flow.

## Reverse-engineering notes

The following addresses were reported from a disassembly of the USA Xbox
`default.xbe`. They are research inputs, not yet independently validated by
this repository's runtime tests:

| Item | Address / value | Status |
|---|---:|---|
| View table | `0x3F5AC0` | Reported; verify live pointers |
| View stride | `0x70` | Reported |
| Camera pointer in view | `+0x40` | Reported |
| Projection function | `0x0A33F0` | Reported |
| Camera FOV field | `camera + 0xC4`, 16-bit | Reported |
| SetCameraMatrix | `0x055C80` | Reported; calling convention needs runtime confirmation |
| Render-all-views function | around `0x0AEAxx` | Incomplete |
| Per-frame hook candidate | `0x0AEA90` | Reported; verify exact instruction boundary and hook ABI |
| Game-flow state | `0x428E34`, value 6 described as race | Existing code recognizes this as racing, not Free Roam |
| FEng gate | `0x3A2728` | Reported; do not globally suppress until menu/render interactions are tested |
| Mirror view active byte | `0x3F5C18` | Reported; view-3 mapping needs confirmation |

The reported camera-key size is `0xD0` (not NFSMW's `0xE0`). Any save/restore
implementation must use NFSU2's verified layout and must not copy MW offsets.

## Additional static verification from the supplied XBE

The supplied `default.xbe` has XBEH magic and its `.text` section maps from VA `0x11000` to file offset `0x1000`. Static disassembly confirms the following details for this exact file (runtime behavior is still untested):

| Item | Verified observation | Status |
|---|---|---|
| Pause menu mode selector | At `0xF02B1–0xF02C6`, the game tests `0x3CC470`: zero calls `0x0DA230`; nonzero calls `0x0DA4D0` | Confirms the existing source comments' Free Roam/Race split for pause setup; treat `0x3CC470` as a mode selector, not a boolean, until all values are mapped |
| Free Roam pause setup | `0x0DA230` | Statically verified call target of the zero branch |
| Race pause setup | `0x0DA4D0` | Statically verified call target of the nonzero branch |
| Camera update | `0x055C80` copies `0x34` dwords (`0xD0` bytes) from the camera object to `camera + 0xD0`; it stores the supplied delta-time at `camera + 0x274` | Static disassembly confirms the `0xD0` key/snapshot size and dt field; full ABI and matrix semantics still need careful wrapper review |
| Projection | `0x0A33F0` reads the camera pointer from `view + 0x40` and reads a 16-bit field at `camera + 0xC4` | Static disassembly confirms pointer and FOV-field offsets |
| View iteration | `0x0AEA90` loops indices 0 through `0x15`, computes `0x3F5AC0 + index * 0x70`, and calls projection for active views | Confirms table base, stride and 22-view iteration |
| Render call path | `0x18A6A0` calls `0x0AEA90` at `0x18A747`; `0x0AEA90` also has other call sites | Do not treat `0x0AEA90` as a unique once-per-frame hook without checking caller context |

The pause-menu split provides a safer first UI gate: add the Cinematic Mode entry only through the Free Roam setup path (`0x0DA230`), not the Race setup path. For actual camera activation, also require a verified live Free Roam/gameplay condition and validate the camera pointer before any write. The value `0x3CC470 == 0` is strong static evidence for the Free Roam pause-menu branch, but it must not be the only guard outside that setup path.

## Implementation sequence

1. Confirm the exact Free Roam state and distinguish it from all race states.
2. Confirm camera object lifetime, active view selection, matrix layout, and
   SetCameraMatrix ABI against this XBE and the recompiler's generated symbols.
3. Implement a camera state snapshot/restore path. Restore it on disable,
   pause-menu exit, loading, and any flow transition.
4. Add camera controls (position, orientation, height/distance, FOV) behind a
   Free Roam-only gate.
5. Reuse the existing pause-menu icon insertion path in
   `src/game/android_options.cpp`; do not replace or break ANDROID OPTIONS.
6. Add HUD and mirror toggles only after their state can be restored safely.
7. Add presets, keyframes, and camera-path playback after the basic camera is
   stable.

## Safety invariants

- Never use NFSMW addresses in the NFSU2 executable.
- Never write the camera table or FEng gate outside a verified valid runtime
  state.
- Never alter the camera while a race, loading transition, or front-end screen
  is active.
- Preserve original bytes/state and restore them on every exit path.
- Do not claim the feature is buildable or playable until it compiles and is
  tested in Free Roam on the Android port.

## Current status

Research and branch setup only. No gameplay code has been changed yet.
