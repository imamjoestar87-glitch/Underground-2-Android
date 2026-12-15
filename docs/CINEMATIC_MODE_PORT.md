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
