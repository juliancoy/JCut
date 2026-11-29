"""Exercise the actual file:// report slider, playback and seeking in Chromium."""
import hashlib
import json
from pathlib import Path

from playwright.sync_api import sync_playwright

ROOT = Path('/mnt/Cancer/PanelVid2TikTok/LifeTech/restoration_trial_20261121/analysis')
manifest = json.loads((ROOT/'strength-previews/manifest.json').read_text())
checks = []
with sync_playwright() as p:
    installed = sorted(Path.home().glob('.cache/ms-playwright/chromium_headless_shell-*/chrome-headless-shell-linux64/chrome-headless-shell'))
    browser = p.chromium.launch(headless=True, **({'executable_path':str(installed[-1])} if installed else {}))
    for report_name in manifest['reports']:
        report = Path(report_name)
        page = browser.new_page(viewport={'width':1280, 'height':900})
        errors = []
        page.on('pageerror', lambda error: errors.append(str(error)))
        page.goto(report.as_uri())
        slider = page.locator('#reconstruction-strength')
        assert slider.count() == 1 and slider.get_attribute('step') == '0.05'
        def set_strength(value):
            slider.evaluate("(e, v) => { e.value = v; e.dispatchEvent(new Event('input', {bubbles:true})); e.dispatchEvent(new Event('change', {bubbles:true})); }", value)
        players = page.locator('audio[data-strength-base]')
        count = players.count()
        assert count > 0
        original = page.locator('audio:not([data-strength-base])').first.get_attribute('src')
        for strength in ('0', '0.5', '1'):
            set_strength(strength)
            page.wait_for_function('(s) => [...document.querySelectorAll("audio[data-strength-base]")].every(a => a.dataset.strength === Number(s).toFixed(2))', arg=strength)
            assert page.locator('audio:not([data-strength-base])').first.get_attribute('src') == original
            assert page.locator('#reconstruction-strength-value').inner_text() == f'{float(strength):.2f}'
        slider.focus()
        slider.press('ArrowLeft')
        page.wait_for_function('document.querySelector("audio[data-strength-base]").dataset.strength === "0.95"')
        set_strength('1')
        # The source paths must remain relative local files with no server/fetch.
        paths = players.evaluate_all('(as) => as.map(a => a.getAttribute("src"))')
        assert all((report.parent/path).is_file() for path in paths)
        audio = players.first
        audio.scroll_into_view_if_needed()
        box = audio.bounding_box()
        page.mouse.click(box['x']+18, box['y']+box['height']/2)
        page.wait_for_function('document.querySelector("audio[data-strength-base]").currentTime > .25')
        audio.evaluate('(a) => { a.currentTime = 1; }')
        page.wait_for_function('Math.abs(document.querySelector("audio[data-strength-base]").currentTime - 1) < .3')
        set_strength('0.25')
        page.wait_for_function('() => {const a=document.querySelector("audio[data-strength-base]");return a.dataset.strength==="0.25" && a.readyState>=2 && !a.paused && a.currentTime>=.9;}')
        audio.evaluate('(a) => a.pause()')
        position = audio.evaluate('(a) => a.currentTime')
        for strength in ('0.75', '0.05', '0.65'):
            set_strength(strength)
        audio.evaluate('(a) => a.load()')
        page.wait_for_function('() => {const a=document.querySelector("audio[data-strength-base]");return a.dataset.strength==="0.65" && a.readyState>=1;}')
        assert audio.evaluate('(a) => a.paused')
        assert abs(audio.evaluate('(a) => a.currentTime')-position) < .15
        assert not errors, errors
        assert 'could not' not in page.locator('#reconstruction-strength-status').inner_text()
        checks.append(dict(report=str(report), sha256=hashlib.sha256(report.read_bytes()).hexdigest(),
                           chromium_version=browser.version,
                           adjustable_players=count, endpoints_and_midpoint=True, original_unchanged=True,
                           playback=True, seek_preserved=True, paused_rapid_changes=True, page_errors=errors))
        if report.parent.name == 'jcut_loiacono_4096_20261122':
            set_strength('1')
            page.evaluate('window.scrollTo(0, 0)')
            page.screenshot(path=str(ROOT/'strength-previews/browser-review.png'))
        page.close()
    browser.close()
print(json.dumps(checks, indent=2))
