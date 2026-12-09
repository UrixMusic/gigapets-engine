// Importing the game's own songs into the composer: every note keeps its time, length and pitch, and the composer's MIDI plays the same notes back.
// Usage: node tests/gigaeditr_composer_import_test.js <folder made by gigaengine rom.u7 --export-music <folder>>      (skipped if the folder is not there)
const fs = require('fs'), path = require('path'), assert = require('assert');
const dir = process.argv[2] || path.join(__dirname, '..', 'build', 'songs');
if (!fs.existsSync(dir)) { console.log('composer import test: no songs folder, skipped'); process.exit(0); }
const html = fs.readFileSync(path.join(__dirname, '..', 'modding', 'GigaEditrPlus.html'), 'utf8'), mod = { exports: {} };
new Function('module', html.match(/<script id="core">([\s\S]*?)<\/script>/)[1])(mod); const G = mod.exports;
// every note of a MIDI file as "start|end|pitch" in quarter-note fractions (so files with different resolutions compare), drums mapped to the ROM's numbers
function notesOf(bytes, drumsToRom) {
  const m = G.cpParseMidi(bytes), open = new Map(), out = [], pan = Array(16).fill(64);
  for (const e of m.evs.slice().sort((a, b) => a.tick - b.tick || a.ord - b.ord)) {
    const k = e.ch * 128 + e.a;
    if (e.hi === 0xb0 && e.a === 10) pan[e.ch] = e.b;
    else if (e.hi === 0x90 && e.b > 0) (open.get(k) || open.set(k, []).get(k)).push({ tick: e.tick, pan: pan[e.ch] });
    else if (e.hi === 0x80 || (e.hi === 0x90 && e.b === 0)) { const q = open.get(k); if (q && q.length) { const o = q.shift(), s = o.tick; const p = e.ch === 9 && drumsToRom ? G.cpGmDrum(e.a) : e.a; if (p >= 0) out.push([Math.round(s / m.ppq * 1920), e.ch === 9 ? 0 : Math.round(Math.max(e.tick, s + 1) / m.ppq * 1920), p, o.pan].join('|')); } }
  }
  return out.sort();
}
let n = 0;
for (const f of fs.readdirSync(dir).filter(x => /^song_\d+\.mid$/.test(x))) {
  const bytes = new Uint8Array(fs.readFileSync(path.join(dir, f)));
  for (const chunkBars of [0, 4]) {
    const { pr, info } = G.cpImportMidi(bytes, { chunkBars, name: f });
    const out = G.cpMidi(pr); assert(out.bytes, f + ': ' + out.error);
    const a = notesOf(bytes, true), b = notesOf(out.bytes, false);
    if (chunkBars >= 0) assert.deepStrictEqual(b, a, f + ': the notes differ after the round trip');
    else { assert.strictEqual(b.length, a.length, f + ' (chunks): note count'); { const d = l => l.map(x => x.split('|').filter((_, i) => i !== 1).join('|')).sort(); assert.deepStrictEqual(d(b), d(a), f + ' (chunks): starts and pitches'); } }
    assert(pr.patterns.length >= 1 && info.notes > 0);
  }
  n++;
}
console.log('composer import test: ' + n + ' songs ok');
