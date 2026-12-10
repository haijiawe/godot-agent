# Northstar Studio

A small complete Godot 4.8 project used by the G78R release gate. It contains a
3D scene, a player script, a resource, a theme, a translation, an animation and
an editor probe. The probe drives the engine-internal LLM loop with a
deterministic OpenAI-compatible mock and verifies every side effect through
AgentHost/tool state.
