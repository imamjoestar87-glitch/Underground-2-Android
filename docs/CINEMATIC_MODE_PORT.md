# Cinematic Mode — Free Roam only

Target branch: `feature/cinematic-mode`

## Scope

Experimental free camera for NFS Underground 2 Android. It is gated to the
gameplay flow (`0x428E34 == 6`) and the Free Roam pause-mode selector
(`0x3CC470 == 0`). The gate is based on the USA Xbox XBE's Free Roam/Race
pause setup branch; live confirmation on device is still required.

## XBE identity and address mapping

The supplied USA `default.xbe` SHA-1 is
`428b5a70b9400f19cc5be7679db6c72a6f80a1c9`, matching the build workflow's
expected image.

The XBE image base is `0x10000`. The `.text` section maps virtual address
`0x11000` to file offset `0x1000`, so:

```
file_offset = 0x1000 + (virtual_address - 0x11000)
            = virtual_address - 0x10000
```

Earlier notes that rejected these camera addresses used the wrong raw-offset
mapping. The corrected mapping confirms the following static observations.

| VA | Observation | Confidence |
|---|---|---|
| `0x0F02B1` | Tests `0x3CC470`; zero calls `0x0DA230`, nonzero calls `0x0DA4D0` | Static disassembly |
| `0x0DA230` | Free Roam pause setup branch target | Static disassembly |
| `0x0DA4D0` | Race pause setup branch target | Static disassembly |
| `0x055C80` | Camera update routine; copies `0xD0` bytes from camera object to `camera+0xD0`, stores its second stack argument at `camera+0x274`, returns with `ret 8` | Static disassembly |
| `0x0A33F0` | Projection routine reads camera pointer from view entry `+0x40`, floats at camera `+0xBC/+0xC0`, and 16-bit FOV at `+0xC4` | Static disassembly |
| `0x0AEA90` | Iterates 22 view entries at `0x3F5AC0 + index*0x70`; checks active byte at entry `+8`; calls projection for active views | Static disassembly |
| `0x428E34` | Game flow value 6 is gameplay; existing host source says this includes Free Roam and races | Existing source + XBE references |

The camera update routine has multiple call sites, so it is not treated as a
once-per-frame global hook. The implementation hooks it but only writes when
its `this` pointer matches the active camera pointer in view entry 0.

The update routine writes a homogeneous vector at camera `+0x60`, with
`w=1.0`. The implementation uses that as the camera eye position. It treats
`+0x40` as forward and `+0x50` as up; this basis interpretation remains a
working hypothesis and needs live-device validation before calling the camera
fully verified.

## Current implementation

Files changed on `feature/cinematic-mode`:

- `src/common/options.h`: persistent `cinematic_mode` setting.
- `src/common/game_info.cpp`: registers the setting in the settings file.
- `src/common/menu.cpp`: adds **CINEMATIC FREE CAMERA** to General settings.
- `src/game/game.cpp`: hooks camera update `0x055C80`, gates to Free Roam,
  and applies camera position/orientation from controller input.
- `native/touch.cpp`: remaps the two touchscreen sticks while Cinematic Mode
  is enabled and suppresses driving controls.

### Controls

- Left stick / left on-screen stick: move forward, backward, and sideways.
- Right stick / right on-screen stick: look around.
- D-pad up/down: move vertically.
- LT/RT: move vertically.
- RB: faster movement.

The setting is off by default. It can be enabled from the host settings panel
under **General → Cinematic Free Camera**. In other game-flow states or when
the mode selector is nonzero, the camera hook does not write to the game.

## Validation status

The source changes are committed, but this branch has not yet been compiled
or tested in live Free Roam. The direction/up field interpretation and the
camera's behavior after the host hook are still experimental. Do not merge
into `main` or describe this as a confirmed playable release until the build
passes and the camera is tested in-game.

## Next validation

1. Compile the Android target.
2. Enable the setting from General settings.
3. Test movement and look in Free Roam.
4. Confirm camera control is absent in races, loading, and front-end screens.
5. Disable the setting and confirm the stock camera resumes immediately.
