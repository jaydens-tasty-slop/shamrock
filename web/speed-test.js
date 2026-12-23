// The speed test's dialog: everything on it fits in one phone screenshot,
// which is how people send the result back.
const $ = id => document.getElementById(id);
const GOAL = 56;                // M instructions a second, what a player's own chip does
const KINDS = [['arithmetic', 'Arithmetic'], ['filter', 'Sound filter'], ['branches', 'Branches']];

// What the browser says it is. Safari may report an older iOS than it runs on.
export function browserName(ua = navigator.userAgent) {
  const find = re => ua.match(re)?.[1].replaceAll('_', '.');
  const ios = find(/(?:iPhone )?OS (\d+[_\d]*) like Mac OS X/), android = find(/Android ([\d.]+)/);
  const system = ios ? `iOS ${ios}` : android ? `Android ${android}`
    : /Mac OS X/.test(ua) ? 'macOS or iPadOS' : /Windows/.test(ua) ? 'Windows' : /Linux/.test(ua) ? 'Linux' : '';
  const names = [['Firefox', /(?:Firefox|FxiOS)\/([\d.]+)/], ['Edge', /Edg(?:iOS|A)?\/([\d.]+)/],
                 ['Chrome', /(?:Chrome|CriOS)\/([\d.]+)/], ['Safari', /Version\/([\d.]+).*Safari/]];
  const known = names.find(([, re]) => re.test(ua));
  return [known ? `${known[0]} ${find(known[1])}` : 'Unknown browser', system].filter(Boolean).join(', ');
}

function row(label, speed) {
  const line = document.createElement('div'), name = document.createElement('span'), value = document.createElement('b'), bar = document.createElement('i');
  line.className = 'result';
  name.textContent = label; value.textContent = speed.toFixed(0);
  bar.style.setProperty('--share', Math.min(1, speed / (2 * GOAL)));    // the goal is the middle
  bar.classList.toggle('slow', speed < GOAL);
  line.append(name, value, bar);
  return line;
}

let running = false;
async function run(speedTest) {
  if (running) return;
  running = true;
  $('speed-again').disabled = true;
  $('speed-verdict').textContent = 'Testing for about 6 seconds…';
  $('speed-rows').replaceChildren();
  try {
    const result = await speedTest();
    const slowest = Math.min(...KINDS.map(([key]) => result[key]));
    $('speed-verdict').textContent = slowest >= GOAL ? 'Fast enough for full speed' : `The slowest part reaches ${Math.round(100 * slowest / GOAL)}% of the goal`;
    $('speed-rows').replaceChildren(...KINDS.map(([key, label]) => row(label, result[key])));
  } catch (e) {
    console.error(e);
    $('speed-verdict').textContent = `The test didn't run: ${e.message || e}`;
  } finally {
    running = false;
    $('speed-again').disabled = false;
  }
  $('speed-where').textContent = `${browserName()} · ${screen.width}×${screen.height} · ${new Date().toLocaleString()}`;
}

export function openSpeedTest(speedTest) {
  $('speed-where').textContent = browserName();
  if (!$('speed-dialog').open) $('speed-dialog').showModal();
  run(speedTest);
}
$('close-speed').addEventListener('click', () => $('speed-dialog').close());
