// The composer's pattern / playlist model and its MIDI file (the <script id="core"> block of GigaEditrPlus.html).
// Usage: node tests/gigaeditr_composer_test.js [out.mid]   (writes the sample song there, so the game's own renderer can be run on it:
//        gigaengine rom.u7 --render-midi out.mid out.wav)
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
      else { st = b[p++]; const d1 = b[p++], d2 = b[p++]; tr.notes.push([tick, (st & 0xf0) === 0x90 && d2 > 0, st & 15, d1, d2, st & 0xf0]); }
    }
    tracks.push(tr);
  }
  return { fmt, div, tracks };
}

check('a new song has one pattern placed, and no notes yet', () => { const pr = G.cpNew('t'); assert.strictEqual(pr.patterns.length, 1); assert.strictEqual(G.cpSongSteps(pr), 16); assert(G.cpMidi(pr).error); });
check('a pattern is as long as its notes reach (whole bars, one at least)', () => {
  const p = G.cpPattern(1); assert.strictEqual(G.cpPatLen(p), 16); G.cpAddNote(p, 14, 60, 4); assert.strictEqual(G.cpPatLen(p), 32); G.cpAddNote(p, 40, 60, 1); assert.strictEqual(G.cpPatLen(p), 48);
});
check('notes: no doubles, no negatives, remove, move, stretch', () => {
  const p = G.cpPattern(1), a = G.cpAddNote(p, 0, 60, 4); assert(a); assert.strictEqual(G.cpAddNote(p, 2, 60, 1), null); assert.strictEqual(G.cpAddNote(p, -1, 60, 1), null); assert.strictEqual(G.cpAddNote(p, 0, 128, 1), null);
  const b = G.cpAddNote(p, 8, 64, 2), orig = [a, b].map(n => ({ s: n.s, p: n.p }));
  assert(G.cpMoveNotes([a, b], orig, 3, -2)); assert.deepStrictEqual([a.s, a.p, b.s, b.p], [3, 58, 11, 62]);
  assert.strictEqual(G.cpMoveNotes([a, b], orig, -1, 0), false); assert.strictEqual(a.s, 3); // refused: nothing moved
  G.cpResizeNotes([a, b], [4, 2], -9); assert.deepStrictEqual([a.l, b.l], [1, 1]); G.cpResizeNotes([a, b], [4, 2], 3); assert.deepStrictEqual([a.l, b.l], [7, 5]);
  G.cpRemoveNotes(p, [a]); assert.deepStrictEqual(p.notes, [b]);
});
check('copy and paste notes keep their shape', () => {
  const p = G.cpPattern(1), ns = [G.cpAddNote(p, 4, 60, 2), G.cpAddNote(p, 8, 67, 1)], cb = G.cpCopyNotes(ns), made = G.cpPasteNotes(p, cb, 20, 50);
  assert.deepStrictEqual(made.map(n => [n.s, n.p, n.l]), [[20, 43, 2], [24, 50, 1]]); assert.strictEqual(G.cpCopyNotes([]), null);
});
check('a clip follows its pattern, or is made longer; placing replaces what is under it', () => {
  const pr = G.cpNew(); pr.clips = []; const b = G.cpAddPattern(pr, 'drums'); G.cpAddNote(pr.patterns[b], 20, 0, 1);
  const c1 = G.cpPlaceClip(pr, b, 0, 0); assert.strictEqual(G.cpClipLen(pr, c1), 32);
  const c2 = G.cpPlaceClip(pr, 0, 0, 16); assert.deepStrictEqual(pr.clips, [c2]); // the long clip was under it
  assert.strictEqual(G.cpClipLen(pr, c2), 16); G.cpResizeClips(pr, [c2], [16], 32); assert.strictEqual(c2.len, 48); G.cpResizeClips(pr, [c2], [16], -99); assert.strictEqual(c2.len, 4);
  assert.strictEqual(G.cpClipAt(pr, 0, 17), c2); assert.strictEqual(G.cpClipAt(pr, 0, 20), null); assert.strictEqual(G.cpPlaceClip(pr, 0, 9, 0), null);
});
check('moving and stretching clips pushes others aside; copy and paste clips', () => {
  const pr = G.cpNew(); pr.clips = []; const a = G.cpPlaceClip(pr, 0, 0, 0), b = G.cpPlaceClip(pr, 0, 0, 32), c = G.cpPlaceClip(pr, 0, 1, 0);
  assert(G.cpMoveClips(pr, [a], [{ at: 0, track: 0 }], 32, 0)); assert.deepStrictEqual(pr.clips.filter(x => x.track === 0), [a]); assert.strictEqual(G.cpMoveClips(pr, [a], [{ at: 32, track: 0 }], 0, 9), false);
  const cb = G.cpCopyClips(pr, [a, c]), made = G.cpPasteClips(pr, cb, 48, 1); assert.deepStrictEqual(made.map(x => [x.at, x.track]), [[80, 1], [48, 2]]);
  const t2 = G.cpPlaceClip(pr, 0, 3, 0); G.cpResizeClips(pr, [c], [16], 0); assert(pr.clips.includes(t2));
});
check('deleting a pattern takes its clips and renumbers', () => {
  const pr = G.cpNew(); G.cpAddPattern(pr, 'i5'); G.cpPlaceClip(pr, 1, 1, 0); assert(G.cpDeletePattern(pr, 0)); assert.strictEqual(pr.clips.length, 1); assert.strictEqual(pr.clips[0].pat, 0); assert.strictEqual(G.cpDeletePattern(pr, 0), false);
});
check('an older file is brought up to date', () => {
  const pr = G.cpFix({ name: 'o', bpm: 120, loop: true, tracks: 2, patterns: [{ name: 'a', inst: 'i1', bars: 2, notes: [] }], clips: [{ pat: 0, track: 0, bar: 3 }] });
  assert.deepStrictEqual(pr.clips, [{ pat: 0, track: 0, at: 48, len: 32 }]); assert(!('bars' in pr.patterns[0]));
});
check('the MIDI file: tracks, channels, names, loop marker, a longer clip adds nothing, a shorter one cuts', () => {
  const pr = G.cpNew('sample'); pr.bpm = 100; pr.clips = []; const lead = pr.patterns[0]; lead.inst = 'i4';
  [[0, 60], [4, 64], [8, 67], [12, 72]].forEach(([s, p]) => G.cpAddNote(lead, s, p, 4));
  const dr = G.cpAddPattern(pr, 'drums'); [0, 4, 8, 12].forEach(s => G.cpAddNote(pr.patterns[dr], s, 1, 1)); [2, 6, 10, 14].forEach(s => G.cpAddNote(pr.patterns[dr], s, 0, 1)); G.cpAddNote(pr.patterns[dr], 4, 3, 1);
  const m = G.cpAddPattern(pr, 'mymod:instrument/harp'); G.cpAddNote(pr.patterns[m], 0, 48, 16);
  G.cpPlaceClip(pr, 0, 0, 0, 32); G.cpPlaceClip(pr, dr, 1, 0, 32); G.cpPlaceClip(pr, m, 2, 16, 8); // the long clips only have room after their notes; the harp note is cut to half a bar
  const r = G.cpMidi(pr); assert(r.bytes, r.error); assert.strictEqual(r.bars, 2);
  const f = readMidi(r.bytes); assert.strictEqual(f.fmt, 1); assert.strictEqual(f.div, 480); assert.strictEqual(f.tracks.length, 4);
  assert.strictEqual(f.tracks[0].tempo, 600000); assert.deepStrictEqual(f.tracks[0].markers, [[2 * 16 * 120, 'loop end']]);
  const [, a, d, h] = f.tracks; assert(/\[i4\]$/.test(a.name)); assert.strictEqual(d.name, 'Drums'); assert.strictEqual(h.name, '[mymod:instrument/harp]');
  assert(a.notes.every(n => n[2] === 0)); assert(d.notes.every(n => n[2] === 9)); assert(h.notes.every(n => n[2] === 1));
  assert.strictEqual(a.notes.filter(n => n[1]).length, 4); assert.strictEqual(d.notes.filter(n => n[1]).length, 9);
  assert.deepStrictEqual(a.notes[0].slice(0, 5), [0, true, 0, 60, 100]); assert.deepStrictEqual(a.notes[1].slice(0, 5), [4 * 120, false, 0, 60, 0]);
  assert.deepStrictEqual(h.notes.map(n => n.slice(0, 5)), [[16 * 120, true, 1, 48, 100], [24 * 120, false, 1, 48, 0]]);
  if (process.argv[2]) fs.writeFileSync(process.argv[2], r.bytes);
});
check('triplets and quintuplets land on whole ticks', () => {
  const pr = G.cpNew(); pr.clips = []; const pat = pr.patterns[0]; pat.inst = 'i2';
  for (let k = 0; k < 6; k++) assert(G.cpAddNote(pat, Math.round(k * 4 / 3 * 120) / 120, 60 + k, Math.round(4 / 3 * 120) / 120)); // a beat of sixths: eighth triplets
  for (let k = 0; k < 5; k++) assert(G.cpAddNote(pat, 8 + Math.round(k * 4 / 5 * 120) / 120, 72, Math.round(4 / 5 * 120) / 120) || k > 0); // quintuplets in the second beat pair
  G.cpPlaceClip(pr, 0, 0, 0); const f = readMidi(G.cpMidi(pr).bytes), on = f.tracks[1].notes.filter(n => n[1] && n[3] < 72).map(n => n[0]);
  assert.deepStrictEqual(on, [0, 160, 320, 480, 640, 800]); assert(f.tracks[1].notes.every(n => Number.isInteger(n[0])));
  assert.notStrictEqual(G.cpNoteAt(pat, 4 / 3 + 0.0000001, 61), -1); assert.strictEqual(G.cpAddNote(pat, 4 / 3, 61, 1), null);
});
check('a pattern on its own is the song with just that pattern', () => {
  const pr = G.cpNew(); const b = G.cpAddPattern(pr, 'i5'); G.cpAddNote(pr.patterns[b], 20, 60, 2); G.cpPlaceClip(pr, 0, 0, 64);
  const one = G.cpPatternSong(pr, b); assert.strictEqual(G.cpSongSteps(one), 32); assert.strictEqual(pr.clips.length, 2); assert.strictEqual(G.cpMidi(one).bars, 2);
});
check('easing: ends meet, curves bend the way they say, strength 0 is a line', () => {
  for (const e of ['linear', 'in', 'out', 'smooth']) { assert.strictEqual(G.cpEase(e, 0.7, 0), 0); assert.strictEqual(G.cpEase(e, 0.7, 1), 1); let last = -1; for (let u = 0; u <= 1; u += 0.05) { const v = G.cpEase(e, 0.7, u); assert(v >= last - 1e-9); last = v; } assert(Math.abs(G.cpEase(e, 0, 0.3) - 0.3) < 1e-9); }
  assert(G.cpEase('in', 0.5, 0.5) < 0.5); assert(G.cpEase('out', 0.5, 0.5) > 0.5); assert(Math.abs(G.cpEase('smooth', 0.5, 0.5) - 0.5) < 1e-9);
});
check('a slide through nodes: where the note is at each moment', () => {
  const n = { s: 0, l: 8, p: 60, v: 100 }; G.cpSlideAdd(n, 0.5, 4, 'linear', 0); const last = G.cpSlideAdd(n, 1, -2, 'linear', 0); assert.strictEqual(n.sl.length, 2);
  assert.strictEqual(G.cpSlideAt(n, 0), 0); assert.strictEqual(G.cpSlideAt(n, 0.25), 2); assert.strictEqual(G.cpSlideAt(n, 0.5), 4); assert.strictEqual(G.cpSlideAt(n, 0.75), 1); assert.strictEqual(G.cpSlideAt(n, 1), -2);
  assert.strictEqual(G.cpSlideAdd(n, 0.505, 9).p, 9); assert.strictEqual(n.sl.length, 2); G.cpSlideRemove(n, last); G.cpSlideRemove(n, n.sl[0]); assert(!('sl' in n));
  assert.strictEqual(G.cpSlideAdd(n, 1, 99).p, 24);
});
check('velocity is written, and a slide goes on a channel of its own with the bend range set and the bend straightened after', () => {
  const pr = G.cpNew('s'); pr.clips = []; const pat = pr.patterns[0]; pat.inst = 'i4';
  const a = G.cpAddNote(pat, 0, 60, 8, 40), b = G.cpAddNote(pat, 0, 67, 8, 127), c = G.cpAddNote(pat, 8, 62, 4, 90); G.cpSlideAdd(a, 1, 12, 'linear', 0); G.cpSlideAdd(c, 1, -3, 'smooth', 0.5);
  G.cpPlaceClip(pr, 0, 0, 0); const f = readMidi(G.cpMidi(pr).bytes); assert.strictEqual(f.tracks.length, 3); // tempo, the plain note, one lane for both slides (they do not overlap)
  const plain = f.tracks[1], lane = f.tracks[2]; assert.deepStrictEqual(plain.notes.filter(n => n[1]).map(n => [n[3], n[4]]), [[67, 127]]);
  assert(/\[i4\]$/.test(lane.name)); assert(plain.notes[0][2] !== lane.notes[0][2]);
  const ons = lane.notes.filter(n => n[1]).map(n => [n[0], n[3], n[4]]); assert.deepStrictEqual(ons, [[0, 60, 40], [960, 62, 90]]);
});
check('vibrato: a note with vibrato gets a channel of its own with pitch bends that wobble both ways after its delay; it copies and pastes', () => {
  const pr = G.cpNew('v'); pr.clips = []; const pat = pr.patterns[0]; pat.inst = 'i4'; const n = G.cpAddNote(pat, 0, 60, 16, 100); n.vib = { d: 1, r: 5, dl: 0.25 }; G.cpAddNote(pat, 16, 64, 4);
  G.cpPlaceClip(pr, 0, 0, 0); const f = readMidi(G.cpMidi(pr).bytes); assert.strictEqual(f.tracks.length, 3);
  const bends = f.tracks[2].notes.filter(e => e[5] === 0xe0).map(e => [e[0], (e[4] << 7 | e[3]) - 8192]); assert(bends.length > 20, 'bends ' + bends.length);
  assert(bends.filter(b => b[0] < 470).every(b => b[1] === 0)); assert(Math.max(...bends.map(b => b[1])) > 300 && Math.min(...bends.map(b => b[1])) < -300); // 1 semitone of 24 = 341
  assert.strictEqual(G.cpVibAt({}, 1, 1), 0); assert.strictEqual(G.cpVibAt(n, 0.1, 2), 0);
  const cb = G.cpCopyNotes([n]); const q = G.cpPasteNotes(pat, cb, 32, 60); assert.deepStrictEqual(q[0].vib, n.vib); assert.notStrictEqual(q[0].vib, n.vib);
});
check('panning: every note of a panned instrument says where it is (64 = centre), the others say nothing', () => {
  const pr = G.cpNew(); pr.clips = []; const l = pr.patterns[0], d = pr.patterns[G.cpAddPattern(pr, 'drums')]; l.inst = 'i4';
  G.cpAddNote(l, 0, 60, 4); const r = G.cpAddNote(l, 4, 62, 4); r.pan = 63; const lf = G.cpAddNote(l, 4, 64, 4); lf.pan = -64; G.cpAddNote(d, 0, 1, 1);
  G.cpPlaceClip(pr, 0, 0, 0); G.cpPlaceClip(pr, 1, 1, 0);
  const f = readMidi(G.cpMidi(pr).bytes), seq = f.tracks[1].notes.filter(n => n[5] === 0xb0 || n[1]).map(n => n[5] === 0xb0 ? 'pan' + n[4] : 'on' + n[3]);
  assert.deepStrictEqual(seq, ['pan64', 'on60', 'pan127', 'on62', 'pan0', 'on64']); assert(f.tracks[2].notes.every(n => n[5] !== 0xb0));
});
check('no loop: no marker; more than 15 instruments is refused', () => {
  const pr = G.cpNew(); pr.loop = false; G.cpAddNote(pr.patterns[0], 0, 60, 1); const f = readMidi(G.cpMidi(pr).bytes); assert.strictEqual(f.tracks[0].markers.length, 0); assert.strictEqual(f.tracks[0].end, 1920);
  const q = G.cpNew(); q.tracks = 20; q.clips = []; for (let i = 0; i < 16; i++) { const k = i ? G.cpAddPattern(q, 'x:instrument/' + i) : 0; q.patterns[k].inst = 'x:instrument/' + i; G.cpAddNote(q.patterns[k], 0, 60, 1); G.cpPlaceClip(q, k, i, 0); }
  assert(/15/.test(G.cpMidi(q).error));
});
if (fails) { console.error(fails + ' failed'); process.exit(1); } console.log('composer tests passed');
