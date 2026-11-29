async (page) => {
  const assert = (ok, text) => { if (!ok) throw new Error(text); };
  const original = await page.evaluate(async () => (await (await fetch('/api/data')).json()).selections);
  let changedServer = false;
  try {
    await page.locator('.detection-card .add').first().click();
    assert(await page.locator('#user-count').innerText() === String(original.intervals.length + 1), 'Accept detection failed');
    await page.locator('#save').click();
    await page.waitForFunction(() => document.querySelector('#save-state').textContent === 'Saved on this computer');
    changedServer = true;
    await page.reload();
    await page.waitForFunction(n => document.querySelector('#user-count').textContent === String(n), original.intervals.length + 1);
    const user = page.locator('.user-row button').first();
    await user.click();
    const before = await page.locator('#start').inputValue();
    await page.locator('#start').fill('00:31:57.000');
    await page.locator('#start').press('Tab');
    assert(await page.locator('#start').inputValue() === '00:31:57.000', 'Boundary editing failed');
    await page.locator('#undo').click();
    assert(await page.locator('#start').inputValue() === before, 'Undo did not restore boundary');
    const rect = await page.locator('#detail').boundingBox();
    await page.mouse.move(rect.x + rect.width * .80, rect.y + 225);
    await page.mouse.down();
    await page.mouse.move(rect.x + rect.width * .90, rect.y + 225, {steps:12});
    await page.mouse.up();
    assert(await page.locator('#user-count').innerText() === String(original.intervals.length + 2), 'Drag selection failed');
    const timeBefore = await page.locator('#start').inputValue();
    await page.mouse.move(rect.x + rect.width * .80, rect.y + 225);
    await page.mouse.down();
    await page.mouse.move(rect.x + rect.width * .83, rect.y + 225, {steps:8});
    await page.mouse.up();
    assert(await page.locator('#start').inputValue() !== timeBefore, 'Selection edge trim failed');
    await page.locator('#seek').fill('00:31:57.500');
    await page.locator('#seek').press('Tab');
    await page.waitForFunction(() => document.querySelector('#live-detection').textContent === 'Detected applause');
    const initial = await page.locator('#audio').evaluate(el => el.currentTime);
    await page.locator('#play').click();
    await page.waitForFunction(t => document.querySelector('#audio').currentTime > t + .3, initial);
    await page.locator('#play').click();
    await page.locator('#source').selectOption('cleaned');
    await page.waitForFunction(() => document.querySelector('#audio').readyState >= 1 && document.querySelector('#audio').currentTime > 1917);
    assert(await page.locator('#audio').evaluate(el => el.currentSrc.endsWith('/media/cleaned')), 'Source switching failed');
    await page.setViewportSize({width:390,height:844});
    assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), 'Mobile layout overflows horizontally');
    await page.screenshot({path:'/mnt/DNA/audio-processing/20261112_ClimateSummit/alignment/review-mobile.png',fullPage:true});
    return {result:'PASS',checks:['accept detection','save and reload','edit boundary','undo','drag selection','trim edge','live detection state','audio playback','source switching with preserved playhead','mobile layout']};
  } finally {
    if (changedServer) {
      const response = await page.evaluate(async (intervals) => {
        const state = await (await fetch('/api/data')).json();
        const result = await fetch('/api/selections', {method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({revision:state.selections.revision,intervals})});
        return result.status;
      }, original.intervals);
      assert(response === 200, 'Could not restore annotations after browser test');
    }
    await page.evaluate(() => { localStorage.removeItem('jcut-climate-applause-draft-v1'); dirty=false; document.querySelector('#audio').pause(); });
    await page.setViewportSize({width:1280,height:900});
    page.once('dialog', dialog => dialog.accept());
    await page.reload();
  }
}
