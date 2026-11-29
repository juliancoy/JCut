# Periodic speaker zoom (ImGui)

Effects → Periodic Speaker Zoom adds an independent presentation effect. Run
Speakers → Generate Detection + Continuity first. The enable control stays
disabled until the clip has readable face tracks. Assign those tracks to the
transcript's speaker profiles; the effect does not guess identities from the
largest face. Profile coordinates alone do not satisfy the rendering requirement.

Interval is the entire cycle: wide, ease in, hold, ease out. Transition specifies
each ramp's duration. Zoom is a multiplier of the underlying framing (1–3×).
Defaults are a 12-second cycle, 0.8-second ramps, a 3-second hold and 1.5× zoom.
Changes apply immediately and support undo and project persistence.

The speaker at the beginning of each zoom remains the target for that cycle,
including if another person starts speaking during the hold. The next cycle
selects the then-current speaker. Evaluation uses timeline/source frame mapping,
so seeking does not depend on playback history. Missing or low-confidence tracks
leave the underlying view unchanged. Short gaps use the existing tracking hold;
a longer loss can return directly to the underlying view.

The effect reuses tracked-face smoothing and centers the target with translation
limits to avoid introducing empty edges where the zoomed image covers the output.
It applies to unrotated, non-mirrored, unlocked video transforms. Existing speaker
framing, if enabled, supplies the underlying view. It does not invent resolution
for small faces or handle scene cuts independently of the detector tracks.

Direct hardware preview evaluates only metadata on the CPU and applies the
resulting transform on the existing GPU path, with no image download. The shared
transform resolver also supplies software preview and export. Face artifacts are
cached per renderer thread and refreshed when their size or modification time
changes, or rejected when removed.
