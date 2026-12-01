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

Capture defaults to mono 16 kHz with 1.25-second chunks. Tune latency with
`--sample-rate`, `--buffer-frames`, and `--chunk-seconds`. With no explicit
`--speech-command`, the bundled adapter calls the persistent whisper.cpp REST
service at `http://127.0.0.1:8094/inference`. Override it with
`JTRANSLATE_WHISPER_URL`. English text is translated concurrently through the
LibreTranslate REST service at `http://127.0.0.1:8095`; override that with
`JTRANSLATE_TRANSLATE_URL`. A custom command can still be supplied for another
recognizer or target language.

The local port 8094 service currently uses the cached GPU
`Systran/faster-whisper-large-v3` model through
`scripts/jtranslate_faster_whisper_server.py`. This is the full Large-v3 model,
not Large-v3 Turbo.

The control window shows the active recognizer prominently. Choose either the
local GPU Large-v3 service or **OpenAI API — GPT Realtime Translate**. The
realtime backend continuously streams microphone PCM to English, Spanish, and
Chinese translation sessions. Source-language transcription is detected and
placed in its matching column; the other columns show translations. It does not
use LibreTranslate.

An OpenAI API key can be entered as a masked value and saved in
`$XDG_CONFIG_HOME/JCut/jtranslate-openai-key` (or
`~/.config/JCut/jtranslate-openai-key`) with owner-only permissions.
`OPENAI_API_KEY` overrides the saved value at startup. **Save key and Connect
GPT** explicitly activates the realtime backend; **Disconnect GPT** stops it.
That requested connection state is saved alongside the vocabulary and a saved
connection is restored automatically on the next microphone-mode launch.
The UI also includes buttons for
[creating an API key](https://platform.openai.com/api-keys) and
[adding API funds](https://platform.openai.com/settings/organization/billing/overview).
The realtime helper requires Python's `websocket-client` package.
When the OpenAI backend is selected, the control panel shows a prominent red or
green WebSocket indicator and reports connection or API errors directly.
The **Sessions** tab reports the exact number and state of individual language
WebSockets, the global three-state voice gate (**ACTIVE**, **WAITING FOR
SILENCE**, or **SILENT**), and estimated current and speaking costs. Each
`gpt-realtime-translate` socket is estimated at $0.034 per minute of audio at
the documented November 2026 rate; connected sockets are not counted as
actively billing while JTranslate withholds silence. The REST `/state` response
exposes the same per-language `sessions` and `voice_releasing` state.
The tab also shows whether the microphone stream is capturing and an explicit
**CHARGING** or **NOT CHARGING** state. A session charge estimate accumulates
only successfully submitted audio across the sockets connected at that moment;
it remains visible at the bottom of the tab until **Reset charge counter** is
pressed. REST exposes `microphone_running` and
`estimated_session_charge_usd`; `POST /billing/reset` resets the estimate.
An adaptive local voice-activity gate performs a one-second ambient calibration,
then uses hysteretic attack/release thresholds with 300 ms pre-roll and a 500 ms
hangover. It
withholds sustained dead air from the billable stream without clipping speech
starts or breaking natural pauses. The UI reports speech state and cumulative
audio seconds sent versus withheld, plus the live input and gate levels in
dBFS. Source-language captions use `gpt-realtime-whisper` within each
translation session.
The control surface includes an explicit **API AUDIO: SENDING NOW** or
**NOT SENDING — DEAD AIR WITHHELD** indicator. Controls fill the main window
instead of appearing in a nested floating panel.

The normal window is not always on top. Use **Enter words-only mode** (or F11)
for a topmost, transparent presentation view with no control panel:
English is yellow, Spanish is white, and Chinese is purple. Press F11 again to
return to the control window. Ctrl-plus and Ctrl-minus scale all JTranslate
text in both the regular interface and words-only overlay; the scale persists.
F11 arranges English, Spanish, and Chinese in three full-height, independently
wrapping columns over a transparent Vulkan framebuffer. The swapchain uses alpha composition, so the
desktop remains visible and no opaque main-window rectangle appears. On X11,
JCut's generated GLFW backend selects a 32-bit alpha visual for the Vulkan
window. A small **F11 to Quit** hint remains visible in the overlay.
Switching modes recreates only the presentation window: control mode uses a
normal opaque 24-bit X11 window, while F11 uses the 32-bit alpha window. Audio,
connection, and subtitle state continue uninterrupted.
JTranslate uses a normal window-manager-controlled window with native chrome in
control mode. If the window is minimized, rendering waits for events instead of
spinning at full CPU. The control surface also provides **F11 Overlay** and
**Quit JTranslate** buttons.
GLFW is built with both native Wayland and X11 support. JOverlay selects Wayland
when `WAYLAND_DISPLAY` is available, avoiding Xwayland iconification and NVIDIA
presentation stalls; X11 remains available as a fallback session platform.
In normal mode, the large left workspace presents the three unlabeled caption
columns. The narrower right side contains Settings and Vocabulary tabs; live
level/spectrum diagnostics and expandable connection, caption, and audio-device
groups live under Settings. Normal mode retains native window chrome.
Realtime recognition retains committed phrases while replacing the current
partial phrase with corrected final text. The **Visible words** slider caps the
displayed history. Local chunk processing retains its latency/accuracy window.
OpenAI translation is streamed in its native 200 ms frames. During local
silence JTranslate withholds audio entirely, avoiding paid dead-air input. A
local stop/start signal preserves segment boundaries without sending audio or
replacing the three healthy GPT WebSockets. Ordinary pauses therefore retain
both connection state and caption history.
A running queue retains at least one second before the detected onset. The
gate checks 20 ms windows for brief speech and forwards the captured lead-in
in the usual 200 ms frames. The voice gate also
keeps a short release tail so quiet final syllables reach the API.
The voice gate records a rolling five-second sample of quiet frames and tracks
its low percentile as the ambient noise floor. Start and release thresholds
adapt gradually to that floor, with lower absolute minimums for quiet speakers.
Settings displays the live noise floor, gate threshold, and input level in dBFS;
the REST state exposes the same floor as `voice_noise_floor`.
After the buffered release tail drains, JTranslate forwards up to ten more
200 ms frames from the microphone in capture order to give the translation
model time to finish the phrase. The UI shows **FLUSHING FINAL WORDS** during
this two-second tail. REST exposes it as `audio_flushing`. Sustained dead air
remains local and unbilled after the tail.
Realtime translation transcript events are treated as append-only, as specified
by the OpenAI protocol. JTranslate deduplicates repeated event IDs and never
re-segments translated output at a local voice-gate boundary, preventing partial
phrases from being repeated when delayed deltas arrive after a pause.
When a language-column change or connection recovery intentionally starts a new
WebSocket set, JTranslate carries the existing captions forward and appends the
new session's cumulative deltas. Empty startup events can therefore no longer
erase English or another previously populated column.
Under **Settings → Connection**, choose OpenAI GPT Realtime Translate,
Speechmatics Standard or Enhanced, or local Faster-Whisper. OpenAI and
Speechmatics keys are saved separately in private files under the JCut config
directory. Switching models puts the new provider in a disconnected state.
Save the selected provider's key and click **Connect** when ready.

For Speechmatics, the radio button beside each caption column's language
picker selects the spoken language. The selection belongs to the column and
follows its language if you change it. Its translation
pairs generally include English, and unsupported columns are flagged in
Sessions. A column matching the spoken language displays the source transcript.
Each active column has its own recovery queue position and provider socket.
The Sessions price estimate uses the provider's listed realtime audio rate and
adds the Speechmatics translation rate only for translated columns.

**Source transcription** is off by default in the OpenAI settings. Enabling it
reconnects the sessions and requests source deltas on the first active socket.
With it off, columns use their translation output and recovery still handles
socket failures. Source fallback and source-driven stall detection require
the option to be enabled.
Some translation sessions keep their input-transcription stream alive while a
same-language output stream stops producing deltas. After one second without a
target delta, JTranslate uses `elapsed_ms` alignment to display only the newer
source-transcript suffix in the detected source-language column. If target
output resumes, its authoritative cumulative text replaces the temporary suffix
without duplication. The Sessions tab and REST `sessions[].source_fallback`
make this degraded-but-readable state visible.
If a stale target is not the detected source language, source fallback cannot
provide its translation. After fifteen seconds of continuous speech JTranslate
marks a previously active target stalled and reconnects its socket
while retaining all captions. A target receives thirty seconds to produce its
first delta, avoiding false recovery during model startup or heavy system load.
Quiet time does not count toward
the stall threshold: every speech resumption starts a new grace period, so a
normal pause cannot immediately reconnect otherwise healthy sessions.
Spanish source detection explicitly keeps the Spanish source transcript in its
column while the English target session supplies the back-translation.
Target-language transcripts
remain authoritative; the optional source transcript is assigned once per
speech segment by the local language detector, avoiding partial-word column
changes while preserving the original wording in its matching column.
Caption movement applies each column's floating-point offset directly to its
glyph positions, producing pixel-smooth upward motion instead of line snaps.
Caption display settings can keep words intact at line endings and smoothly
justify completed lines. **Show Pinyin below Chinese** locally derives
tone-marked Pinyin from the Chinese translation in normal and F11 modes without
creating another API stream. The active line stays naturally spaced; older lines
ease horizontally into justification instead of jumping.
The persisted **Text border inset** control reserves 0–80 pixels on every side
of each caption column. Wrapping uses the inset boundary, preventing glyphs from
being clipped at column edges in both the normal view and F11 overlay.
The **Background** tab assigns optional vertical artwork independently to each
language column. Included choices cover British coastal highlands, a broad
Spanish-speaking-world mountain landscape, Chinese karst mountains, and a
language-neutral alpine scene. Artwork is rendered by JOverlay as Vulkan
textures with a dark readability wash and follows reordered columns into F11.
Each column has an independent persisted 0–100% artwork opacity control, applied
identically in the normal caption view and F11 overlay.
Additional character-art choices use original Japanese manga-inspired,
American retro editorial-comic, and contemporary Nigerian graphic-novel
styles. The Nigerian option is specifically grounded in Lagos and Nigerian
Ankara, agbada, and gèlè fashion rather than generic continental imagery.
Caption columns are presentation-only and expose no scrollbar, wheel, keyboard,
or navigation scrolling. JTranslate keeps one alpha-capable Vulkan surface in
both modes: normal mode paints it opaque, while F11 leaves the unused pixels
transparent. F11 therefore no longer destroys and recreates the Wayland/X11
surface, avoiding compositor flashes during mode changes.
Vocabulary rows provide editable English, Spanish, and Chinese boxes. Manual
changes refresh visible captions immediately and persist when editing finishes;
**Auto-fill missing** uses the first populated box as
the source and asks the local LibreTranslate endpoint only for empty boxes, so
manual translations are never overwritten. Terms are saved in
`$XDG_CONFIG_HOME/JCut/jtranslate-settings.json`. When a saved term is
heard in any language, its corresponding English, Spanish, and Chinese forms
are colored red inline in both control and F11 overlay modes.
Clicking any word in a normal-mode caption column adds it to Vocabulary and
automatically fills its missing translations in the background. Unicode word
boundaries require complete words, so a short entry such as `hi` cannot match
inside another word. Comparisons use Unicode case folding and ignore accents,
so `JULIAN`, `Julian`, and `Julián` match while the original displayed spelling
is preserved. Chinese words remain intact. The generated values remain
fully editable from the Vocabulary tab. Clicking a red word removes its matched
entry from Vocabulary. Repeated source forms and alternate spellings may coexist
in separate rows—for example, `Julian` and `Julián` remain independent values.
Each regular-view caption column has a language picker. Its popup provides a
search field and a grid of supported languages; changing a column reconnects
that translation session with the selected language. The adjacent close button
removes the column and its realtime translation socket; **Add language column**
reopens it. Dragging a column's language button reorders the regular and F11
presentations without reconnecting any sockets. Visibility and order persist
across launches. Caption histories begin
at the top and each column independently eases upward only after its content
passes the vertical midpoint. F11 overlay mode uses those same independent,
full-height predictive columns and remains decorated and resizable. The
**Black panels behind overlay text** setting adds a dark caption backing while
retaining the transparent area around the three columns.

JTranslate exposes local REST control on `127.0.0.1:8096` (override the port
with `JTRANSLATE_CONTROL_PORT`): `GET /health`, `GET /state`,
`POST /vocabulary`, `PUT /languages`, and `PUT /overlay`.
Pinyin display can be toggled with `PUT /display` and a
`{"show_pinyin":true}` body.
`GET /state` includes live captions, connection state, voice-gate levels,
sent/withheld sample counters, backend status, and realtime helper restart count.
Each session also reports its audio-frame count and target-output age; equal
frame counts verify that every language socket received the same audio stream.
The report includes detected source language, helper publish sequence, and
rejected stale or empty caption updates. An authoritative translation can
replace a longer provisional source fallback. Every
socket-set shutdown records `last_websocket_close` and increments
`websocket_close_events`; the helper also logs one line to standard error for
each language transport it actually closes, including the close reason.
The helper retains 30 seconds of submitted audio in memory, with a separate
read position for each language. A failed socket retries independently, even
during silence. It replays up to one second of recent audio and drains the
unsent backlog in order at up to twice realtime speed. The Sessions tab and
REST show queued, replayed, and dropped frames for each language. If an outage
outlasts the buffer, the oldest unsent audio is lost. Replay counts toward the
charge estimate, which uses per-socket sends. Caption merging removes exact
word overlaps where it can. The app continues reading final captions and
close events while the helper drains its sessions.
The local REST server retries its loopback bind during rapid application
restarts until it succeeds instead of permanently disappearing when the prior
process briefly retains port 8096. Its sockets are close-on-exec, so realtime
helpers cannot retain the control port. The separate microphone capture queue
holds up to three seconds before voice gating. Under sustained CPU starvation
it drops the oldest queued audio. REST reports capture-queue drops separately
from socket-recovery drops.
Future work: make source-language checks respond more readily when the speaker
changes languages mid-stream. This is intentionally deferred from the current
vocabulary-matching change.
Short or late source-language detections are retained and assigned after the
segment instead of being discarded. For example:

```bash
curl -X POST http://127.0.0.1:8096/vocabulary \
  -H 'Content-Type: application/json' \
  -d '{"english":"Julian","spanish":"Julián","chinese":"朱利安"}'
```

Set the persisted F11 caption backing through REST with:

```bash
curl -X PUT http://127.0.0.1:8096/overlay \
  -H 'Content-Type: application/json' -d '{"black_background":true}'
```

Start the persistent local translation service once with:

```bash
docker run -d --name jtranslate-libretranslate --restart unless-stopped \
  -p 127.0.0.1:8095:5000 libretranslate/libretranslate:latest \
  --load-only en,es,zh --disable-web-ui --threads 4
```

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
