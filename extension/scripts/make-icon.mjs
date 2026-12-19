// Draws media/icon.png (128x128) without dependencies: four SIMD lanes under a lens.
// Run: node scripts/make-icon.mjs
import { writeFileSync } from 'node:fs';
import { deflateSync } from 'node:zlib';
import { fileURLToPath } from 'node:url';

const N = 128;
const SS = 4; // supersampling per axis

const hex = (h) => [1, 3, 5].map((i) => parseInt(h.slice(i, i + 2), 16));
const BG = hex('#1b2230');
const LANES = ['#2ea043', '#2ea043', '#2ea043', '#d29922'].map(hex);
const RING = hex('#e6edf3');
const HANDLE = hex('#e6edf3');

function roundRect(x, y, x0, y0, x1, y1, r) {
  const cx = Math.min(Math.max(x, x0 + r), x1 - r);
  const cy = Math.min(Math.max(y, y0 + r), y1 - r);
  return (x - cx) ** 2 + (y - cy) ** 2 <= r * r;
}

const LENS = { x: 56, y: 56, r: 36, w: 9 };

// Colour of one sample point, or null for transparent.
function sample(x, y) {
  if (!roundRect(x, y, 0, 0, N, N, 24)) return null;
  let c = BG;
  const d = Math.hypot(x - LENS.x, y - LENS.y);
  // Lanes: four vertical bars of different heights, inside the lens only.
  if (d < LENS.r - LENS.w / 2) {
    const heights = [40, 52, 34, 22];
    for (let i = 0; i < 4; i++) {
      const x0 = 30 + i * 14;
      const y1 = 82;
      if (roundRect(x, y, x0, y1 - heights[i], x0 + 10, y1, 2.5)) c = LANES[i];
    }
  }
  // Handle: a thick segment from the ring towards the lower right.
  const hx0 = LENS.x + (LENS.r + 2) * Math.SQRT1_2, hy0 = LENS.y + (LENS.r + 2) * Math.SQRT1_2;
  const hx1 = 112, hy1 = 112;
  const t = Math.max(0, Math.min(1, ((x - hx0) * (hx1 - hx0) + (y - hy0) * (hy1 - hy0)) / ((hx1 - hx0) ** 2 + (hy1 - hy0) ** 2)));
  if (Math.hypot(x - (hx0 + t * (hx1 - hx0)), y - (hy0 + t * (hy1 - hy0))) <= 7) c = HANDLE;
  if (Math.abs(d - LENS.r) <= LENS.w / 2) c = RING;
  return c;
}

const rows = [];
for (let py = 0; py < N; py++) {
  const row = Buffer.alloc(1 + N * 4);
  for (let px = 0; px < N; px++) {
    let r = 0, g = 0, b = 0, a = 0;
    for (let sy = 0; sy < SS; sy++) {
      for (let sx = 0; sx < SS; sx++) {
        const c = sample(px + (sx + 0.5) / SS, py + (sy + 0.5) / SS);
        if (c) { r += c[0]; g += c[1]; b += c[2]; a++; }
      }
    }
    const o = 1 + px * 4;
    if (a) { row[o] = r / a; row[o + 1] = g / a; row[o + 2] = b / a; }
    row[o + 3] = Math.round((255 * a) / (SS * SS));
  }
  rows.push(row);
}

const crcTable = Array.from({ length: 256 }, (_, n) => {
  let c = n;
  for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  return c >>> 0;
});
const crc32 = (buf) => {
  let c = 0xffffffff;
  for (const byte of buf) c = crcTable[(c ^ byte) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
};
function chunk(type, data) {
  const len = Buffer.alloc(4); len.writeUInt32BE(data.length);
  const td = Buffer.concat([Buffer.from(type, 'ascii'), data]);
  const crc = Buffer.alloc(4); crc.writeUInt32BE(crc32(td));
  return Buffer.concat([len, td, crc]);
}
const ihdr = Buffer.alloc(13);
ihdr.writeUInt32BE(N, 0); ihdr.writeUInt32BE(N, 4);
ihdr[8] = 8; ihdr[9] = 6; // 8-bit RGBA
const png = Buffer.concat([
  Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
  chunk('IHDR', ihdr),
  chunk('IDAT', deflateSync(Buffer.concat(rows), { level: 9 })),
  chunk('IEND', Buffer.alloc(0)),
]);
writeFileSync(fileURLToPath(new URL('../media/icon.png', import.meta.url)), png);
