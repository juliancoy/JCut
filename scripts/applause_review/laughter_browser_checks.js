async (page) => {
  const assert = (ok, message) => { if (!ok) throw Error(message); };
  const initial = await page.evaluate(async () => (await (await fetch('/api/data')).json()).selections);
  let savedRevision = null;
  try {
    await page.locator('#event-filter').selectOption('Laughter');
    assert(Number(await page.locator('#detected-count').innerText()) > 0, 'No laughter candidates displayed');
    assert(await page.locator('.detection-card small').first().innerText().then(x=>x.includes('possible')), 'Low confidence laughter not identified');
    await page.locator('.detection-card .add:not(:disabled)').first().click();
    assert(await page.locator('#kind').inputValue() === 'Laughter', 'Accepted laughter lost its label');
    await page.locator('#save').click();
    await page.waitForFunction(()=>document.querySelector('#save-state').textContent==='Saved on this computer');
    const persisted = await page.evaluate(async () => (await (await fetch('/api/data')).json()).selections);
    savedRevision = persisted.revision;
    assert(persisted.intervals.some(x=>x.label==='Laughter'), 'Laughter label not persisted');
    await page.locator('#source').selectOption('original');
    await page.waitForFunction(()=>activeSource==='original'&&document.querySelector('#audio').readyState>=1);
    const event = await page.evaluate(()=>data.detected.find(x=>x.label==='Laughter'));
    await page.locator('#seek').fill((await page.evaluate(t=>time(t),event.start+.3)));
    await page.locator('#seek').press('Tab');
    await page.waitForFunction(()=>document.querySelector('#live-laughter').textContent==='Possible laughter');
    const mapping = await page.evaluate(()=>({reference:playhead(),video:document.querySelector('#audio').currentTime}));
    assert(Math.abs(mapping.reference-(event.start+.3))<.1, 'Original video reference mapping incorrect');
    assert(Math.abs(mapping.video-mapping.reference)>100, 'Original video not using separate source clock');
    await page.locator('#play').click();
    await page.waitForFunction(t=>playhead()>t+.25,mapping.reference);
    await page.locator('#play').click();
    await page.locator('#source').selectOption('restored');
    await page.waitForFunction(()=>activeSource==='restored'&&document.querySelector('#audio').readyState>=1);
    assert(await page.locator('#audio').evaluate(el=>el.currentTime>7000), 'Switching back lost reference position');
    await page.locator('#event-filter').selectOption('Applause');
    assert(await page.locator('#detected-count').innerText()==='23', 'Applause filter changed existing detections');
    await page.locator('#event-filter').selectOption('all');
    await page.setViewportSize({width:390,height:844});
    assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth), 'Mobile audience controls overflow');
    await page.screenshot({path:'/mnt/DNA/audio-processing/20261112_ClimateSummit/alignment/laughter-selector-mobile.png',fullPage:true});
    await page.setViewportSize({width:1280,height:900});
    await page.screenshot({path:'/mnt/DNA/audio-processing/20261112_ClimateSummit/alignment/laughter-selector-desktop.png',fullPage:true});
    return {result:'PASS',checks:['laughter-only filter','candidate labeling','typed acceptance','persistent laughter labels','live laughter badge','aligned original-video clock','original-video playback','source switching','existing applause detections','mobile layout']};
  } finally {
    if(savedRevision){
      const response=await page.evaluate(async ({revision,intervals})=>(await fetch('/api/selections',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({revision,intervals})})).status,{revision:savedRevision,intervals:initial.intervals});
      assert(response===200,'Annotation restoration conflicted with another writer');
    }
    await page.evaluate(()=>{dirty=false;audio.pause();localStorage.removeItem('jcut-climate-applause-draft-v1');});
    await page.setViewportSize({width:1280,height:900});
    await page.reload();
  }
}
