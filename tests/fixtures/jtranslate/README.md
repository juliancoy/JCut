# JTranslate live backend fixtures

The paid realtime integration test uses two speech sources:

- `Organization/CodeCollective/audio/techunity.mp3`, supplied locally by the
  repository owner. The test selects seconds 55–73, which contain natural
  pauses ranging from roughly 0.4 to 1.3 seconds.
- `https://tryscriptorium.com/static/demo/samples/hi.mp3`, a 26.7-second
  compilation of Mozilla Common Voice 22.0 Hindi clips
  `common_voice_hi_25154266` through `common_voice_hi_25154269`. The source is
  CC0 1.0. The download is pinned to SHA-256
  `b799a22cf0db34cc2b9ba1f2fc2cff3db2a5fd84f3b795a884d1c4d84b6db4f3`.

The Hindi asset is downloaded to a temporary/cache directory at test time and
is not vendored in the repository.

The language-handoff case streams nine seconds of the English TechUnity excerpt,
a 1.2-second pause, and 18 seconds of the Hindi sample through one continuous
WebSocket session. It verifies that text on both sides of the handoff remains in
all three target-language columns.
