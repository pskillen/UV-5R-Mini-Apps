// DECK's page. It asks the app for its state a few times a second and sends what is tapped. See docs/WEB-APPS.md.
declare const radio: {
  send(text: string): Promise<string[]>;
  onMessage(fn: (text: string) => void): void;
};

interface Channel { n: number; freq: number; name: string; }

const $ = <T extends HTMLElement>(id: string): T => document.getElementById(id) as T;
const channels: Channel[] = [];
const history: number[] = [];
let current = -1;
let held = 0;              // until when the squelch slider is left alone, while it is being moved

const mhz = (f: number): string => (f / 100000).toFixed(5);

// S-units from dBm as the radio's signal meter has them: S9 = -93 dBm, 6 dB each
function sUnits(dbm: number): string {
  if (dbm >= -93) {
    const over: number = Math.floor((dbm + 93) / 10) * 10;
    return over > 0 ? `S9+${Math.min(over, 60)}` : 'S9';
  }
  return `S${Math.max(0, 9 - Math.floor((-93 - dbm + 5) / 6))}`;
}

function graph(): void {
  const c = $<HTMLCanvasElement>('graph');
  const w: number = c.clientWidth, h: number = c.clientHeight, d: number = window.devicePixelRatio || 1;
  if (!w || !h) return;
  if (c.width !== Math.round(w * d) || c.height !== Math.round(h * d)) {
    c.width = Math.round(w * d);
    c.height = Math.round(h * d);
  }
  const g = c.getContext('2d') as CanvasRenderingContext2D;
  g.setTransform(d, 0, 0, d, 0, 0);
  g.clearRect(0, 0, w, h);
  g.beginPath();
  history.forEach((v, i) => {
    const x: number = w - (history.length - 1 - i) * (w / 120);
    const y: number = h - 6 - Math.max(0, Math.min(1, (v + 130) / 90)) * (h - 12);
    i ? g.lineTo(x, y) : g.moveTo(x, y);
  });
  g.strokeStyle = '#5eead4';
  g.lineWidth = 2;
  g.stroke();
}

function mark(): void {
  for (const b of document.querySelectorAll<HTMLButtonElement>('#list button')) {
    b.setAttribute('aria-current', String(+(b.dataset.n as string) === current));
  }
}

// "s FREQ RSSI CHANNEL SQUELCH NARROW MOD POWER STATE SIDE NAME"
function show(lines: string[]): void {
  const line: string | undefined = lines.find(l => l.startsWith('s '));
  if (!line) return;
  const p: string[] = line.split(' ');
  const freq: number = +p[1], rssi: number = +p[2], ch: number = +p[3], state: number = +p[8];
  const dbm: number = rssi ? Math.trunc(rssi / 2) - 160 : -160;
  $('freq').textContent = mhz(freq);
  $('name').textContent = p.slice(10).join(' ') || (ch >= 0 ? `Channel ${ch + 1}` : '\u00a0');
  $('side').textContent = `${ch >= 0 ? 'Channel ' + (ch + 1) : 'VFO'} · ${p[9]}`;
  $('state').textContent = state === 2 ? 'Transmitting' : state === 1 ? 'Receiving' : 'Quiet';
  $('state').className = 'chip' + (state === 2 ? ' tx' : state === 1 ? ' rx' : '');
  $('sunit').textContent = sUnits(dbm);
  $('dbm').textContent = `${dbm} dBm`;
  $('bar').style.width = `${Math.max(0, Math.min(100, (dbm + 130) / 90 * 100))}%`;
  if (Date.now() > held) $<HTMLInputElement>('sq').value = p[4];
  $('sqv').textContent = $<HTMLInputElement>('sq').value;
  $('wide').setAttribute('aria-pressed', String(p[5] === '0'));
  $('narrow').setAttribute('aria-pressed', String(p[5] === '1'));
  history.push(dbm);
  if (history.length > 120) history.shift();
  graph();
  if (ch !== current) {
    current = ch;
    mark();
  }
}

async function command(text: string, what: string = 'The radio did not do that.'): Promise<void> {
  try {
    show(await radio.send(text));
    $('error').textContent = '';
  } catch {
    $('error').textContent = what;
  }
}

function draw(): void {
  const q: string = $<HTMLInputElement>('find').value.trim().toLowerCase();
  const list = $('list');
  list.textContent = '';
  for (const c of channels) {
    if (q && !`${c.n + 1} ${c.name} ${mhz(c.freq)}`.toLowerCase().includes(q)) continue;
    const item = document.createElement('li'), button = document.createElement('button');
    button.dataset.n = String(c.n);
    for (const t of [String(c.n + 1), c.name || 'No name', mhz(c.freq)]) {
      const s = document.createElement('span');
      s.textContent = t;
      button.append(s);
    }
    button.addEventListener('click', () => command(`c ${c.n}`));
    item.append(button);
    list.append(item);
  }
  $('empty').hidden = list.childElementCount > 0;
  mark();
}

async function load(): Promise<void> {
  let from = 0;
  try {
    for (;;) {
      const lines: string[] = await radio.send(`l ${from}`);
      for (const l of lines) {
        const m = /^c (\d+) (\d+) ?(.*)$/.exec(l);
        if (m) channels.push({ n: +m[1], freq: +m[2], name: m[3].trim() });
      }
      const more = lines.find(l => l.startsWith('more '));
      draw();
      if (!more) break;
      from = +more.slice(5);
    }
    $('empty').textContent = channels.length ? 'No channel matches.' : 'No channels on this radio.';
  } catch {
    $('empty').textContent = 'The channels could not be read.';
  }
}

async function watch(): Promise<void> {
  try { show(await radio.send('s')); } catch { /* the next one */ }
  setTimeout(watch, 350);
}

$('up').addEventListener('click', () => command('u'));
$('down').addEventListener('click', () => command('d'));
$('mode').addEventListener('click', () => command('m'));
$('wide').addEventListener('click', () => command('w 0'));
$('narrow').addEventListener('click', () => command('w 1'));
$('find').addEventListener('input', draw);
$('sq').addEventListener('input', () => {
  held = Date.now() + 1500;
  $('sqv').textContent = $<HTMLInputElement>('sq').value;
});
$('sq').addEventListener('change', () => command(`q ${$<HTMLInputElement>('sq').value}`));
$('goto').addEventListener('submit', (e: Event) => {
  e.preventDefault();
  const v: number = Number($<HTMLInputElement>('mhz').value.replace(',', '.'));
  if (!(v > 0)) return;
  command(`f ${Math.round(v * 100000)}`, 'The radio cannot receive that frequency.');
  $<HTMLInputElement>('mhz').value = '';
});
window.addEventListener('keydown', (e: KeyboardEvent) => {
  if (e.target instanceof HTMLInputElement) return;
  if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
    e.preventDefault();
    command(e.key === 'ArrowUp' ? 'u' : 'd');
  }
});
window.addEventListener('resize', graph);

load();
watch();
