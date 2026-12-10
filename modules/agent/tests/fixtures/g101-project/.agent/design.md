# Null Signal — design contract

## One sentence

A 5–8 minute top-down survival shooter about reading a crowded arena, choosing
what to kill first, and spending the single dash at the right moment.

## Core loop

Read the wave composition → pick a target priority → kite while auto-firing →
collect repair/overdrive → survive the boss phase → read the results screen.

## Non-negotiable constraints

- Target session length: **5–8 minutes** for a first NORMAL clear. Do not add
  waves that only inflate the clock.
- Resolution baseline: **1280×720**; HUD must remain readable at that size.
- The player has **one dash**; do not add a second mobility button.
- Every damage source must be telegraphed by a sprite, projectile, or sound.
- The first wave teaches movement and pickups; it must not require the dash.
- NORMAL is the reference difficulty. HARD may change numbers, not rules.
- The exported Windows build is the acceptance target, not the editor scene.
- Music is currently disabled because the 4.8.beta build crashes on long WAV
  playback. SFX must carry all feedback until that engine bug is fixed.
- No third-party runtime dependency, no network, no external asset download.

## What "better" means for the next iteration

Priority is **readability and encounter design**, not more enemy count:
1. Make each wave's intended decision visible in the first 3 seconds.
2. Give bosses one new verb each, not only more HP.
3. Keep the HUD quiet; no more than three persistent numbers.
