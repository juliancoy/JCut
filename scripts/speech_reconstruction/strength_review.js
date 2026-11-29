/* Offline previews are independent Loiacono resyntheses, never waveform blends. */
(() => {
  'use strict';
  const slider = document.getElementById('reconstruction-strength');
  const value = document.getElementById('reconstruction-strength-value');
  const status = document.getElementById('reconstruction-strength-status');
  const players = [...document.querySelectorAll('audio[data-strength-base]')];
  const states = new WeakMap();
  for (const audio of players) {
    const state = {index: 20, changing: false, position: 0, resume: false};
    states.set(audio, state);
    audio.addEventListener('error', () => {
      state.changing = false;
      state.resume = false;
      status.textContent = 'A reconstruction preview could not be loaded. Keep the strength-previews folder beside the reports.';
    });
  }
  function apply() {
    const index = Math.round(Number(slider.value) * 20);
    for (const audio of players) {
      const state = states.get(audio);
      if (state.index === index) continue;
      if (!state.changing) {
        state.position = Number.isFinite(audio.currentTime) ? audio.currentTime : 0;
        state.resume = !audio.paused && !audio.ended;
      }
      state.changing = true;
      state.index = index;
      audio.pause();
      audio.onloadedmetadata = () => {
        if (state.index !== index) return;
        audio.currentTime = Math.min(state.position, Math.max(0, audio.duration - .001));
        state.changing = false;
        if (state.resume) {
          state.resume = false;
          audio.play().catch(() => { status.textContent = 'Strength updated. Press play to resume.'; });
        }
      };
      audio.src = `${audio.dataset.strengthBase}/${index}.wav`;
      audio.dataset.strength = (index / 20).toFixed(2);
      // Only the currently playing preview needs eager decoding. Other controls
      // retain preload=none and seek after their next metadata event.
      if (state.resume) audio.load();
    }
    status.textContent = `Applied ${(index / 20).toFixed(2)} to ${players.length} Loiacono previews. Scores shown were measured at 1.00.`;
  }
  let timer;
  slider.addEventListener('input', () => {
    value.value = Number(slider.value).toFixed(2);
    status.textContent = 'Updating reconstruction strength…';
    clearTimeout(timer);
    timer = setTimeout(apply, 120);
  });
  slider.addEventListener('change', () => { clearTimeout(timer); apply(); });
  status.textContent = `Full reconstruction selected for ${players.length} Loiacono previews. Scores shown were measured at 1.00.`;
})();
