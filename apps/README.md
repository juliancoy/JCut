# JOverlay, JTranslate, and JKaraoke

These targets live alongside JCut and use the same Vulkan/ImGui toolchain and
bundled Roboto font. `JOverlay` is the neutral subtitle presentation library;
the other two targets do not depend on the editor runtime.

## JTranslate

`JTranslate` is a transparent, always-on-top Vulkan presentation surface. It
accepts newline-delimited UTF-8 output from any speech/OCR translation engine:

```bash
translation-engine | ./build/JTranslate
```

Use `--interactive` to disable mouse pass-through while configuring or testing.

## JKaraoke

`JKaraoke` consumes JSON tracks with `title`, `artist`, optional `audio`, and
timed `cues` containing `start`, `end`, and `text`. The initial implementation
uses its monotonic transport clock; audio playback and word-level timing will be
bound when the first real song and its media format are supplied.

```bash
./build/JKaraoke apps/jkaraoke/example-track.json --windowed
```
