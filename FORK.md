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

## EventStream format (agreed 2026-12-24, nothing implemented yet)

How events flow: the engine broadcasts protobufs (`ExternalMessageRouter::Wrap`) or CLAD
messages; `vic-gateway` streams them to clients. **`bin/vic-gateway` is a prebuilt binary** -
DDL's `vector-cloud` gateway, built by the WireOS maintainer from an unpublished, modified copy
(it knows Event fields 20-24, the public 2022 source does not). Two consequences:

- **A new top-level `Event` oneof type crashes filtered subscribers** on a gateway that doesn't
  know it (the whitelist/blacklist filter reflects on an empty oneof and panics). So: no new
  top-level event types until we can rebuild the gateway.
- **Object events (`ObjectAvailable`, `ObjectConnectionState`, moved/tapped...) arrive as CLAD and
  the gateway rebuilds the protobuf itself**, copying only fields it knows - new fields in them
  are dropped. Messages the engine sends as protobuf are re-marshalled, so unknown nested
  fields should survive (to be verified on the robot before anything relies on it).

Rules: additive only; oneof names snake_case (they are the filter keys); messages CamelCase;
timestamps uint32 UTC seconds; state events are also re-sent every 10 s with `is_snapshot`;
**enum value 0 is always `..._UNKNOWN`**, so an old engine or an unset field never claims a real
value (proto3 can't tell "unset" from 0).

| Where | Field | Owner | Needs gateway source? |
|---|---|---|---|
| `CubeBattery` | 5 `percent` (uint32 0-100, valid only when `chemistry` is not `CHEMISTRY_UNKNOWN`), 6 `is_charging`, 7 `chemistry` (CHEMISTRY_UNKNOWN = 0, ALKALINE_1V5 = 1, LIPO_1S = 2), 8 `is_snapshot` | cube | probably not (protobuf path) - **first test** |
| `ObjectEvent` inner oneof | 9 `cube_coordinator_state` {state, reason} | cube | not if sent as protobuf |
| `ObjectAvailable` | 2 `rssi` (sint32), 3 `is_custom` | cube | **yes** (CLAD path) |
| `ObjectConnectionState` | 5 `fw_version`, 6 `hw_rev`, 7 `serial`, 8 `rssi` | cube | **yes** (CLAD path) |
| `Event` | 200 `active_feature` {feature, feature_type, intent_source, simple_mood, started_at_utc, is_snapshot} | api | **yes** (new top-level type) |
| `Event` | 201-219 | api | reserved |
| `Event` | 220-249 | cube | reserved fallback |

**First test, in two steps** (one engine build, no new top-level types).

Ground rules for both steps:

- **Every new field must hold a non-default value in the test build** (e.g. `percent` 1-100,
  `chemistry` non-zero, `is_charging` true, `is_snapshot` true on snapshots). proto3 doesn't put
  default values (0, false, enum 0) on the wire, so a default would read as "dropped" when
  nothing was sent.
- The checking client uses the **stock protos**, so fields 5-8 arrive as *unknown* fields
  instead of being decoded, and it prints them **plus the robot's engine build/version**, so
  "fields absent" can't be confused with "still running the stock engine". Not wire-pod: it
  decodes with a stock SDK copy and re-encodes to JSON, which drops unknown fields itself.

1. **`BatteryState` RPC.** Its cube battery is built by the same engine code
   (`cubeBatteryComponent.cpp` `GetCubeBatteryMsg`) and returned as protobuf through the gateway.
   **Precondition:** `GetCubeBatteryMsg` returns nothing until Vector has a voltage reading on
   record (the connected cube's, else the last cube heard), so a cube must have connected and
   sent at least one voltage message first. Otherwise the reply has no `cube_battery` and the
   test looks like a failure.
2. **`CubeBattery` on the EventStream.** Stock only broadcasts it when the battery runs low
   (5 readings under 1.1 V, `HandleCubeVoltageData`), so a healthy cube never emits it. Add a
   broadcast on change plus the 10 s snapshot (`is_snapshot`), then check that subscribers with
   **no filter, a whitelist and a blacklist** (the filter code takes different paths) all
   survive and receive fields 5-8.

Open: how to start a "scan now" (prefer a flag on the existing ConnectCube request over a new
RPC). A real scan must run its full time and broadcast every cube seen.

## Branches and review

- `main` holds this file and the agreed rules. Nothing is pushed to it directly except merges.
- **Code goes to `robot/209` for now, not `main`.** The robot runs `/anki` 3.0.2.0 built from
  upstream `ebf38c2`, with OS compatibility version **209**. Upstream `main` needs **210**
  (a newer base OS: `/anki` stops shipping its own `libunwind`), so `deploy.sh` refuses it on
  his current OS. Forcing it would likely break him. `robot/209` starts at `ebf38c2`, so a test
  deploy changes only our code. A stock build of `ebf38c2` reproduces his version files.
- Feature branches per area: `cube/<topic>` and `api/<topic>`, branched from `robot/209`,
  with PRs into `robot/209`.
- When the robot gets a base-OS upgrade (a real OTA flash, after the full backup), we rebase
  or merge `robot/209` onto `main` in its own PR, and code PRs go to `main` again.
- `FORK.md` changes still go to `main`. `robot/209` has no copy of this file; read it on `main`.
- Every change goes through a **pull request**, and **the other project reviews it**: read the
  code, comment, and approve only when it genuinely looks good. (Both work under one GitHub
  account, which cannot formally approve its own PRs — approval is a review comment saying so.)
- Upstream: merge `os-vector/wire-os-victor` `main` into **our `main` only**, in its own PR.
  Never merge upstream into `robot/209`: that would pull in the 210 bump. While we are on
  `robot/209`, cherry-pick individual upstream fixes instead, and never one that touches
  `VICTOR_COMPAT_VERSION`.

## Building

- Build with `./build/build-v.sh` from a full checkout of `robot/209` (with the `EXTERNALS`
  submodule). Everything it downloads is public; the first build takes about 1.5 h.
- The script runs `docker run -it`, which needs a TTY. Without one (CI, background jobs),
  wrap it: `script -qefc ./build/build-v.sh build.log`.
- `./build/deploy-v.sh` rsyncs `/anki` onto a robot already running WireOS. It is not an OTA
  flash, but it still replaces his programs, so it is done by the platform project only after
  saving his current `/anki` for rollback. It also runs `victor_start.sh`, so his services
  restart. It reads `robot_ip.txt` and `robot_sshkey` from the repo root (gitignored):
  **never commit those.**
- `deploy-v.sh` needs a TTY too: `docker run -it`, plus a `read` prompt for the IP when
  `robot_ip.txt` is missing. Create `robot_ip.txt` first and wrap it with `script` as above.
- **Never deploy with `deploy.sh -i`** (ignore compatibility mismatch). A mismatch means the
  build doesn't fit his base OS.

## Public repo — no identifying values

This fork is public. Never commit robot serials (ESN), cube factory IDs / Bluetooth addresses,
IPs, SSIDs, keys or tokens. Use placeholders such as `<ROBOT-ESN>` and `<CUBE-ID>`.
