# Cinematic Mode (Free Roam only)

Target branch: `feature/cinematic-mode`

## Scope

Add a Cinematic Mode to the Android port of Need for Speed: Underground 2.
It must be available in Free Roam only. It must not change race cameras,
vehicle physics, AI, handling, or the normal pause flow.

## XBE identity and address mapping

The supplied Xbox `default.xbe` is the signed NFS Underground 2 (USA)
executable. Its SHA-1 is
`428b5a70b9400f19cc5be7679db6c72a6f80a1c9`, matching the XBE expected by
the repository's Android build workflow.

The XBE header reports image base `0x10000`, 14 sections, and a section table
at file offset `0x370`. The `.text` section has virtual address
`0x11000`, virtual size `0x2D51C4`, raw file offset `0x1000`, and raw
size `0x2D51C4`. Therefore, for addresses in `.text`:

```
file_offset = 0x1000 + (virtual_address - 0x11000)
```

This mapping is essential: disassembling a virtual address as though it were
a raw file offset produces misleading results.

## Reverse-engineering status

Several camera and pause addresses were copied into earlier research notes.
I rechecked them against the section map above. The previous claimed
disassembly evidence does **not** match the bytes at the corresponding mapped
file offsets. In particular, the earlier claims about `0x055C80`,
`0x0A33F0`, `0x0AEA90`, `0x0F02B1`, and `0x18A6A0` are not established
by that disassembly and must not be used as implementation addresses yet.

| Candidate | Previous claim | Current status |
|---|---|---|
| View table `0x3F5AC0`, stride `0x70` | Indexed helper at VA `0x895A0` computes base + index × stride | Table base/stride verified; entry semantics unverified |
| Camera pointer at view `+0x40` | Active camera pointer | Unverified |
| Projection `0x0A33F0` | Reads view camera and FOV | Retracted pending correct function identification |
| FOV at camera `+0xC4` | 16-bit FOV | Unverified |
| Camera snapshot/update `0x055C80` | Copies `0xD0` bytes and writes dt | Retracted pending correct function identification |
| Render/view loop `0x0AEA90` | Iterates view table | Retracted pending correct function identification |
| Pause selector `0x3CC470` at `0x0F02B1` | Chooses Free Roam/Race pause setup | Retracted pending correct call-site identification |
| Free Roam pause setup `0x0DA230` | Free Roam setup function | Address not yet independently verified |
| Race pause setup `0x0DA4D0` | Race setup function | Address not yet independently verified |
| Race view path VA `0xA1F30` | Checks flow state 6 and processes view entries 1–3 | Statically verified; do not reuse as a Free Roam hook |
| Game-flow state `0x428E34`, value 6 | Race state | Supported by existing `src/game/game.cpp` comments and `Racing()`; does not identify Free Roam |

The existing source does independently establish that the host calls
`game::MusicFrame`, `game::FeFrame`, `game::OptionsFrame`,
`game::ApplyCheats`, `game::EffectsFrame`, and
`game::DragShiftFrame` from the D3D present path. It also establishes the
current race check: `kernel::R32(0x428E34) == 6`.

A second correctly mapped disassembly pass establishes two narrower facts:

- VA `0x895A0` is a small helper that returns `0x3F5AC0 + index * 0x70`.
  This confirms the table base and stride, but not the meaning of every field.
- VA `0xA1F30` checks `0x428E34 == 6` before iterating view indices 1 through
  3. It tests a byte at each entry `+0x08`, then follows a pointer at `+0x58`
  and checks the object at `+0x10`. This is a race-state view-processing path;
  it is not evidence of a Free Roam camera hook.

These observations narrow the search but do not identify the Free Roam camera
writer, its matrix ABI, or the safe activation condition. No camera writes are
justified yet.

## Implementation sequence

1. Identify the actual Free Roam state and distinguish it from every race,
   loading, and front-end state.
2. Identify the camera object from real code references and verify its
   lifetime, active view selection, matrix layout, and update ABI.
3. Trace the camera writer and its callers; do not hook a render routine just
   because it iterates views.
4. Implement a camera snapshot/restore path only after the structure and
   calling convention are verified. Restore on disable, pause, loading, and
   every flow transition.
5. Add controls behind a Free Roam-only gate.
6. Add the UI entry through the existing pause-menu integration only after
   the actual Free Roam setup path is verified. Preserve ANDROID OPTIONS.
7. Add HUD, mirror toggles, presets, keyframes, and path playback only after
   the basic camera is stable.

## Safety invariants

- Never use NFSMW addresses in the NFSU2 executable.
- Never write to a candidate camera pointer or view table before validating
  its live pointer, object lifetime, and game-flow state.
- Never alter the camera while a race, loading transition, or front-end screen
  is active.
- Preserve original camera state and restore it on every exit path.
- Do not claim the feature is buildable or playable until it compiles and is
  tested in Free Roam on the Android port.

## Current status

The XBE identity and section mapping are verified. The previously cited
camera/pause disassembly claims have been withdrawn because the mapped bytes
do not support them. No gameplay camera code has been committed yet. The
next engineering step is to locate the real camera writer from the correctly
mapped executable and cross-reference it with the recompiler/runtime hooks.
