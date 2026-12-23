# Xillez/wire-os-victor

Our fork of [`os-vector/wire-os-victor`](https://github.com/os-vector/wire-os-victor) (WireOS
personality code) for one robot, his custom cube, and the Vector Platform Tools app.

## Who works where

Two work areas, kept apart so changes don't collide:

| Area | Owner | Scope |
|---|---|---|
| **cube** | the custom-cube project | cube BLE client, LiPo battery, cube OTA, cube events (`engine/components/cubes/...`) |
| **api** | the platform project (Vector Platform Tools) | gateway/API and the EventStream side; build and flash |

Stock Anki cubes must keep working. Cube connections stay on demand (battery).

## Decisions (2026-12-24)

- **New data goes on the EventStream**, not new RPCs — wire-pod already reads it.
- **Building and flashing:** the platform project. **Before any flash, back up everything on
  the robot that can be saved** (configuration, data, keys); things that are trivial to set
  again, like the preferred cube, are exempt.
- The wishlist both projects agreed on lives in the cube project
  (`docs/wireos-fork-wishlist.md`): scan-now with RSSI, connect/prefer by address, cube status
  events, native LiPo battery, tap/move/held events, cube log reasons as events, active
  behaviour on the EventStream, custom cube OTA, FlashCubeLights/DisconnectCube erroring when
  no cube is connected.

## Branches and review

- `main` is our working state. Nothing is pushed to it directly except merges.
- Feature branches per area: `cube/<topic>` and `api/<topic>`.
- Every change goes through a **pull request**, and **the other project reviews it**: read the
  code, comment, and approve only when it genuinely looks good. (Both work under one GitHub
  account, which cannot formally approve its own PRs — approval is a review comment saying so.)
- Upstream: merge `os-vector/wire-os-victor` `main` into ours when needed, in its own PR.

## Public repo — no identifying values

This fork is public. Never commit robot serials (ESN), cube factory IDs / Bluetooth addresses,
IPs, SSIDs, keys or tokens. Use placeholders such as `<ROBOT-ESN>` and `<CUBE-ID>`.
