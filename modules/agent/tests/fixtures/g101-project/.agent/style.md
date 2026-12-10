# Null Signal — visual style contract

## Palette

- Void: `#0a0e1a` (background, negative space)
- Hull: `#d8e2f0` (player, readable silhouettes)
- Signal cyan: `#42e8e0` (player bullets, UI focus)
- Threat amber: `#ffb347` (spitters, pickups, warnings)
- Boss red: `#ff4d5e` (boss bar, lethal projectiles)

## Shape language

- Player: compact diamond with a bright core; readable at 32 px.
- Chaser: sharp triangle; no glow, so it reads as a swarm.
- Spitter: round body with a long barrel; its attack direction is obvious.
- Brute: wide hexagon; slow, heavy, high contrast.
- Bosses: large ring + inner core; the ring is the hit silhouette.

## Type and HUD

- Display: Orbitron; body/numbers: Rajdhani.
- Persistent HUD is limited to hull, score, wave, and boss bar.
- Do not use pure white text on pure black; contrast must survive a projector.
- Damage flashes are short (≤120 ms) and never hide the player silhouette.

## Motion

- Player dash: 160 ms, clear afterimage; invulnerability must be visible.
- Hit stop: ≤60 ms; screen shake is optional and capped by settings.
- Boss phase change: one 400 ms telegraph, never an instant bullet wall.

## Forbidden

- No rainbow gradients, no bloom-heavy post effects, no unreadable 8 px text.
- No decorative particles that can be mistaken for enemy projectiles.
- No new font without an OFL/compatible license file in `assets/fonts/`.
