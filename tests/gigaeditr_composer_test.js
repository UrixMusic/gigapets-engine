// The composer's pattern / playlist model and its MIDI file (the <script id="core"> block of GigaEditrPlus.html).
// Usage: node tests/gigaeditr_composer_test.js [out.mid]   (writes the sample song there, so the game's own renderer can be run on it:
//        gigapets rom.u7 --render-midi out.mid out.wav)
const fs = require('fs'), path = require('path'), assert = require('assert');
const html = fs.readFileSync(path.join(__dirname, '..', 'modding', 'GigaEditrPlus.html'), 'utf8');
const mod = { exports: {} };
new Function('module', html.match(/<script id="core">([\s\S]*?)<\/script>/)[1])(mod);
const G = mod.exports;
let fails = 0;
const check = (name, fn) => { try { fn(); } catch (e) { fails++; console.error('FAIL', name, e.message); } };

// reads a MIDI file back: [{ name, notes: [[tick, on, ch, note, vel]], markers }]
function readMidi(b) {
  let p = 0; const u32 = () => (b[p++] * 16777216) + (b[p++] << 16) + (b[p++] << 8) + b[p++], u16 = () => (b[p++] << 8) + b[p++];
  assert.strictEqual(String.fromCharCode(b[0], b[1], b[2], b[3]), 'MThd'); p = 4; u32(); const fmt = u16(), n = u16(), div = u16(); const tracks = [];
  for (let t = 0; t < n; t++) {
    assert.strictEqual(String.fromCharCode(b[p], b[p + 1], b[p + 2], b[p + 3]), 'MTrk'); p += 4; const len = u32(), end = p + len, tr = { name: '', notes: [], markers: [], tempo: 0 }; let tick = 0, st = 0;
    const vl = () => { let v = 0, c; do { c = b[p++]; v = v << 7 | c & 127; } while (c & 128); return v; };
    while (p < end) {
      tick += vl(); if (b[p] === 255) { const ty = b[p + 1]; p += 2; const l = vl(), s = String.fromCharCode(...b.slice(p, p + l)); if (ty === 3) tr.name = s; if (ty === 6) tr.markers.push([tick, s]); if (ty === 81) tr.tempo = b[p] << 16 | b[p + 1] << 8 | b[p + 2]; p += l; if (ty === 47) { tr.end = tick; } }
      else { st = b[p++]; const d1 = b[p++], d2 = b[p++]; tr.notes.push([tick, (st & 0xf0) === 0x90 && d2 > 0, st & 15, d1, d2]); }
    }
    tracks.push(tr);
  }
  return { fmt, div, tracks };
}

check('a new song plays one pattern', () => { const pr = G.cpNew('t'); assert.strictEqual(pr.patterns.length, 1); assert.strictEqual(G.cpSongBars(pr), 1); assert(G.cpMidi(pr).error); });
check('notes toggle, and are kept inside the pattern', () => {
  const pr = G.cpNew(), p = pr.patterns[0];
  assert.strictEqual(G.cpToggleNote(p, 0, 60, 4), 'added'); assert.strictEqual(G.cpToggleNote(p, 2, 60), 'removed'); assert.strictEqual(p.notes.length, 0);
  G.cpToggleNote(p, 14, 62, 8); assert.strictEqual(p.notes[0].l, 2); assert.strictEqual(G.cpToggleNote(p, 16, 62), null);
  G.cpSetBars(p, 2); G.cpToggleNote(p, 20, 64, 2); G.cpSetBars(p, 1); assert.strictEqual(p.notes.length, 1);
});
check('placing a clip replaces what it covers', () => {
  const pr = G.cpNew(); const b = G.cpAddPattern(pr, 'drums'); G.cpSetBars(pr.patterns[b], 2);
  assert(G.cpPlaceClip(pr, b, 0, 0)); assert.strictEqual(pr.clips.length, 1); assert.strictEqual(G.cpClipAt(pr, 0, 1), 0);
  assert(G.cpPlaceClip(pr, 0, 0, 1)); assert.strictEqual(pr.clips.length, 1); // the 2-bar clip at 0..2 is gone
  assert.strictEqual(G.cpPlaceClip(pr, 0, 9, 0), false);
});
check('deleting a pattern takes its clips and renumbers', () => {
  const pr = G.cpNew(); G.cpAddPattern(pr, 'i5'); G.cpPlaceClip(pr, 1, 1, 0); assert(G.cpDeletePattern(pr, 0)); assert.strictEqual(pr.clips.length, 1); assert.strictEqual(pr.clips[0].pat, 0); assert.strictEqual(G.cpDeletePattern(pr, 0), false);
});
check('the MIDI file: tracks, channels, names, loop marker', () => {
  const pr = G.cpNew('sample'); pr.bpm = 100; const lead = pr.patterns[0]; lead.inst = 'i4';
  [[0, 60], [4, 64], [8, 67], [12, 72]].forEach(([s, p]) => G.cpToggleNote(lead, s, p, 4));
  const dr = G.cpAddPattern(pr, 'drums'); [0, 4, 8, 12].forEach(s => G.cpToggleNote(pr.patterns[dr], s, 1, 1)); [2, 6, 10, 14].forEach(s => G.cpToggleNote(pr.patterns[dr], s, 0, 1)); G.cpToggleNote(pr.patterns[dr], 4, 3, 1);
  const m = G.cpAddPattern(pr, 'mymod:instrument/harp'); G.cpToggleNote(pr.patterns[m], 0, 48, 16);
  G.cpPlaceClip(pr, 0, 0, 0); G.cpPlaceClip(pr, 0, 0, 1); G.cpPlaceClip(pr, dr, 1, 0); G.cpPlaceClip(pr, dr, 1, 1); G.cpPlaceClip(pr, m, 2, 1);
  const r = G.cpMidi(pr); assert(r.bytes, r.error); assert.strictEqual(r.bars, 2);
  const f = readMidi(r.bytes); assert.strictEqual(f.fmt, 1); assert.strictEqual(f.div, 480); assert.strictEqual(f.tracks.length, 4);
  assert.strictEqual(f.tracks[0].tempo, 600000); assert.deepStrictEqual(f.tracks[0].markers, [[2 * 16 * 120, 'loop end']]);
  const [, a, d, h] = f.tracks; assert(/\[i4\]$/.test(a.name)); assert.strictEqual(d.name, 'Drums'); assert.strictEqual(h.name, '[mymod:instrument/harp]');
  assert(a.notes.every(n => n[2] === 0)); assert(d.notes.every(n => n[2] === 9)); assert(h.notes.every(n => n[2] === 1));
  assert.strictEqual(a.notes.filter(n => n[1]).length, 8); assert.strictEqual(d.notes.filter(n => n[1]).length, 18);
  assert.deepStrictEqual(a.notes[0], [0, true, 0, 60, 100]); assert.deepStrictEqual(a.notes[1], [4 * 120, false, 0, 60, 0]); // (the next note starts as this one ends)
  assert.deepStrictEqual(h.notes[0], [16 * 120, true, 1, 48, 100]);
  if (process.argv[2]) fs.writeFileSync(process.argv[2], r.bytes);
});
check('no loop: no marker; more than 15 instruments is refused', () => {
  const pr = G.cpNew(); pr.loop = false; G.cpToggleNote(pr.patterns[0], 0, 60, 1); const f = readMidi(G.cpMidi(pr).bytes); assert.strictEqual(f.tracks[0].markers.length, 0); assert.strictEqual(f.tracks[0].end, 1920);
  const q = G.cpNew(); q.tracks = 20; for (let i = 0; i < 16; i++) { const k = i ? G.cpAddPattern(q, 'x:instrument/' + i) : 0; q.patterns[k].inst = 'x:instrument/' + i; G.cpToggleNote(q.patterns[k], 0, 60, 1); G.cpPlaceClip(q, k, i, 0); }
  assert(/15/.test(G.cpMidi(q).error));
});
if (fails) { console.error(fails + ' failed'); process.exit(1); } console.log('composer tests passed');
