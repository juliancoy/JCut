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
- `https://tryscriptorium.com/static/demo/samples/es.mp3`, a 26.7-second
  public-domain LibriVox excerpt from *Cuentos de Hadas*. The test streams its
  first 12 seconds and pins SHA-256
  `d5e2b1c61662f3aa579578762b3b6f47bc51f323fd66cd64099046acba35b8b0`.

The Hindi and Spanish assets are downloaded to a temporary/cache directory at
test time and are not vendored in the repository.

The silence-resume case streams two consecutive nine-second portions of the
English TechUnity excerpt while withholding all API audio for 1.2 seconds between
them. It verifies that exactly one WebSocket set remains connected across dead air
and that text on both sides remains in all three target-language columns.

The final-word probe uses one English socket, then observes its transcript after
0.5, 1, 2, and 5 seconds with no audio bytes sent. It subsequently appends
silent 200 ms frames and finally closes the session. Every observation must
retain the phrase-ending “front,” distinguishing API finalization behavior from
audio dropped earlier by the local voice gate. Production sends a bounded five
frame tail after each utterance because translation model time advances only
while audio frames, including silence, are appended.

The paid cases also measure time to first transcript output and the largest gap
between subsequent updates. A first update above four seconds or update gap
above five seconds fails the test. The no-cost `test_jtranslate_realtime_protocol` uses a fake
WebSocket server to enforce sub-second delta handling, append-only transcript
assembly, duplicate event suppression, pause/resume continuity, final-caption
retention, and traceback-free Ctrl-C/broken-pipe shutdown. It also freezes a
target output while source deltas continue, verifies the aligned source fallback,
then resumes target output and rejects duplicated fallback text. A separate case
detects a stalled non-source target and requires a controlled socket-set restart.
The deterministic language-routing case reports Spanish source speech, then
requires simultaneous Spanish source text and its English target translation.
