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

Live microphone mode uses the same RtAudio API/device model as JTune. The
speech command receives each mono WAV chunk and prints translated text; its
final output line becomes the subtitle:

```bash
./build/JTranslate --list-devices --api pulse
./build/JTranslate --mic --api pulse --input-device 132
```

Capture defaults to mono 16 kHz with three-second chunks. Tune latency with
`--sample-rate`, `--buffer-frames`, and `--chunk-seconds`. With no explicit
`--speech-command`, the bundled adapter calls the persistent whisper.cpp REST
service at `http://127.0.0.1:8094/inference`. Override it with
`JTRANSLATE_WHISPER_URL`. A custom command can still be supplied for another
recognizer or target language.

Microphone mode opens an audio control panel with a JTune-style live spectrum.
The backend, input, and output selectors each offer **System default**, which
resolves the current operating-system selection when Apply is pressed. Input
monitoring is optional and defaults off to prevent speaker/microphone feedback.

## JKaraoke

`JKaraoke` consumes JSON tracks with `title`, `artist`, optional `audio`, and
timed `cues` containing `start`, `end`, and `text`. The initial implementation
uses its monotonic transport clock; audio playback and word-level timing will be
bound when the first real song and its media format are supplied.

```bash
./build/JKaraoke apps/jkaraoke/example-track.json --windowed
```
