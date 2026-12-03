# ATS curves and bursts

The ATS/TexAnim compiler in `src/port/nutexanm.c` reads and validates
`.ats` files, then passes the data to two standalone C samplers. The
samplers depend only on the data supplied by the compiler.

| File | Purpose |
|---|---|
| `curves.c/h` | Evaluates ATS V2 `param` tracks with step, linear or `smooth` keys, waves, pulses, and their events and start conditions. `NwCurvePlayer` samples each curve on the host clock relative to its own start time and writes an `EFFECT.TRACK` signal for each curve. |
| `bursts.c/h` | Schedules lightning flashes using deterministic integer arithmetic for frames, seeds and delays. Each sequence has an explicit budget and requires no persistent random-number generator state. |

The game builds `nuworld_script` with the game thread's compiler settings in
`cmake/decomp.cmake`. Double conversions use the Emotion Engine's
round-toward-zero behavior.

See the [ATS V2 specification](../../docs/formats/ats2.md) and its
[signal documentation](../../docs/formats/ats2.md#signals). Bursts are
covered by `tests/c/test_bursts.c`, and curves by the `param` tests in
`tests/c/test_texanim.c`.
