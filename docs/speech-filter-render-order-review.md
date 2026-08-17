# Speech Filter Render Order Review

Purpose: make the current subtitle/fade behavior and the proposed professional render order easy to review before implementation.

## Current render order

The current shape has the right immediate guard against subtitle blinking, but the layer boundary is implicit. Subtitles are prepared inside the render path while video timing and speech-filter transitions are also being resolved.

```mermaid
flowchart TD
    A[Timeline export request] --> B[Resolve playback timing]
    B --> C[Speech Filter timing / ranges]
    C --> D[Render source video frame]
    C --> E[Resolve visual clock for filtered video]
    E --> F[Apply frame fade / crossfade to video path]
    D --> F
    F --> G[Composite effects and source visuals]
    B --> H[Prepare transcript/subtitle overlays]
    H --> I[Evaluate subtitle authored opacity at raw transport frame]
    I --> J[Draw subtitles over rendered frame]
    G --> J
    J --> K[Encode output frame]
```

Current risk:

- Subtitle rendering is protected from speech-filter fade opacity, but the render pipeline does not yet make subtitles a formally separate post-filter layer.
- Future effects or refactors can accidentally route captions back through filtered-frame opacity, sampling, or blend state.
- The UI can report Speech Filter state, but the architecture does not yet expose a clear “video timing pass vs overlay pass” policy.

## Ideal render order

The professional shape is a two-stage composition model: speech-filter transitions are completed on source/video layers first, then captions and generated transcript overlays are composited afterward.

```mermaid
flowchart TD
    A[Timeline export request] --> B[Resolve export timing policy]
    B --> C[Build source/video render plan]
    B --> D[Build post-filter overlay render plan]

    C --> E[Resolve Speech Filter timing / ranges]
    E --> F[Render source video frames]
    F --> G[Apply speech-filter fade / crossfade]
    G --> H[Apply source-bound video effects]
    H --> I[Flatten filtered video frame]

    D --> J[Resolve subtitle/transcript text at transport frame]
    D --> K[Resolve speaker-title/generated overlay state]
    J --> L[Apply subtitle/title authored effects only]
    K --> L
    I --> M[Composite post-filter overlays]
    L --> M
    M --> N[Encode output frame]
```

Ideal policy:

- Speech Filter affects source/video timing and source video transitions.
- Subtitles, transcript overlays, and generated text overlays are post-filter overlays by default.
- Subtitle/title animation comes from subtitle/title effects, not from speech-filter frame fades.
- If an overlay should intentionally participate in speech-filter fading, that should be an explicit per-overlay option, not inherited behavior.

## Review decision

Recommended next implementation step:

1. Introduce an explicit render-layer policy: `SourceVideo`, `SourceEffects`, and `PostFilterOverlay`.
2. Route subtitles and transcript overlays through `PostFilterOverlay`.
3. Keep existing authored opacity/keyframes for overlays.
4. Add one regression test that renders a speech-filter fade boundary and asserts subtitle alpha is stable across the boundary while the source video fades.

