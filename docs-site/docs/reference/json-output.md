---
title: Json Output
---

# Json Output

Documentation coming soon.

## zones

Optional top-level object, since v2.8.0, omitted when the FIT file has no zones
message (message 7 `zones_target`, message 216 `time_in_zone`; the 216 that
references the session wins, then `zones_target`, then lap-level ones). It sits
between `coordinates` and `summary`.

```json
"zones": {"ftpW": 250, "maxHr": 190, "thresholdHr": 168, "hrHighBoundaries": [120, 140, 155, 170, 190], "powerHighBoundaries": [138, 188, 225, 263, 313, 375]}
```

| Key | Meaning |
|-----|---------|
| `ftpW` | Functional threshold power in watts |
| `maxHr` | Max heart rate in bpm |
| `thresholdHr` | Threshold heart rate in bpm |
| `weightKg` | Rider weight in kilograms, one decimal (message 3 `user_profile`, since v2.9.0) |
| `heightCm` | Rider height in centimetres (message 3, since v2.9.0) |
| `restingHr` | Resting heart rate in bpm (message 3, since v2.9.0) |
| `hrHighBoundaries` | `hr_zone_high_boundary`, bpm, as written (entry [0] is the top of zone 0), trailing invalid slots trimmed |
| `powerHighBoundaries` | `power_zone_high_boundary`, watts, as written (entry [0] is the top of zone 0, the last entry can be 4000 = open top), trailing invalid slots trimmed |

Each key is absent when the file does not carry it (or the array has an invalid
value in the middle). `--strip-hr` output has no heart rate keys, `--strip-power` output no
power keys, `--strip-health` output no `zones` at all. Every strip mode removes `weightKg`,
`heightCm` and `restingHr`.

## gearEvents

Optional top-level array, since v2.7.0, time ordered, omitted when the file has
no gear change events (FIT event 42 `front_gear_change`, 43 `rear_gear_change`,
written by Di2 / AXS drivetrains). It sits between `coordinates` and `summary`.

```json
"gearEvents": [
  {"timestamp": "2025-06-15T06:31:05Z", "front": 50, "rear": 17, "frontNum": 2, "rearNum": 5}
]
```

| Key | Meaning |
|-----|---------|
| `timestamp` | ISO 8601 UTC time of the gear change (always present) |
| `front` | Chainring teeth, absent when not reported |
| `rear` | Sprocket teeth, absent when not reported |
| `frontNum` | Front gear number, 1 = innermost, absent when not reported |
| `rearNum` | Rear gear number, 1 = innermost, absent when not reported |
