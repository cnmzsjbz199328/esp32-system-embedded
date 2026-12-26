// Convert the PPM frames written by tools/layout_probe.cpp into PNGs, scaled up
// so a 128x128 panel is actually inspectable.
//
//   node scripts/ppm-to-png.mjs <dir> [scale]
//
// Node's zlib is all a PNG encoder needs, so this pulls in no dependencies.

import { readFileSync, writeFileSync, readdirSync } from 'node:fs';
import { join } from 'node:path';
import { deflateSync } from 'node:zlib';

const CRC_TABLE = (() => {
    const t = new Int32Array(256);
    for (let n = 0; n < 256; n++) {
        let c = n;
        for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
        t[n] = c;
    }
    return t;
})();

function crc32(buf) {
    let c = ~0;
    for (const b of buf) c = CRC_TABLE[(c ^ b) & 0xff] ^ (c >>> 8);
    return ~c >>> 0;
}

function chunk(type, data) {
    const len = Buffer.alloc(4);
    len.writeUInt32BE(data.length);
    const body = Buffer.concat([Buffer.from(type, 'ascii'), data]);
    const crc = Buffer.alloc(4);
    crc.writeUInt32BE(crc32(body));
    return Buffer.concat([len, body, crc]);
}

function encodePNG(width, height, rgb) {
    const ihdr = Buffer.alloc(13);
    ihdr.writeUInt32BE(width, 0);
    ihdr.writeUInt32BE(height, 4);
    ihdr[8] = 8;  // bit depth
    ihdr[9] = 2;  // colour type: truecolour
    // 10..12 stay 0: deflate, adaptive filtering, no interlace

    // One filter byte per scanline; filter 0 (None) keeps this simple and the
    // images are tiny.
    const raw = Buffer.alloc((width * 3 + 1) * height);
    for (let y = 0; y < height; y++) {
        const dst = y * (width * 3 + 1);
        raw[dst] = 0;
        rgb.copy(raw, dst + 1, y * width * 3, (y + 1) * width * 3);
    }

    return Buffer.concat([
        Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
        chunk('IHDR', ihdr),
        chunk('IDAT', deflateSync(raw, { level: 9 })),
        chunk('IEND', Buffer.alloc(0)),
    ]);
}

function readPPM(path) {
    const buf = readFileSync(path);
    // P6 header: magic, width, height, maxval — whitespace separated, and the
    // pixel data starts one byte after maxval.
    let pos = 0, fields = [];
    while (fields.length < 4) {
        while (/\s/.test(String.fromCharCode(buf[pos]))) pos++;
        if (buf[pos] === 0x23) { while (buf[pos] !== 0x0a) pos++; continue; }
        let start = pos;
        while (!/\s/.test(String.fromCharCode(buf[pos]))) pos++;
        fields.push(buf.slice(start, pos).toString('ascii'));
    }
    pos++;
    const width = parseInt(fields[1], 10);
    const height = parseInt(fields[2], 10);
    return { width, height, rgb: buf.slice(pos, pos + width * height * 3) };
}

function scale(src, width, height, factor) {
    const out = Buffer.alloc(width * factor * height * factor * 3);
    for (let y = 0; y < height * factor; y++) {
        for (let x = 0; x < width * factor; x++) {
            const s = ((y / factor | 0) * width + (x / factor | 0)) * 3;
            const d = (y * width * factor + x) * 3;
            out[d] = src[s]; out[d + 1] = src[s + 1]; out[d + 2] = src[s + 2];
        }
    }
    return out;
}

const dir = process.argv[2];
const factor = parseInt(process.argv[3] ?? '3', 10);
if (!dir) {
    console.error('usage: node scripts/ppm-to-png.mjs <dir> [scale]');
    process.exit(2);
}

let n = 0;
for (const name of readdirSync(dir)) {
    if (!name.endsWith('.ppm')) continue;
    const { width, height, rgb } = readPPM(join(dir, name));
    const big = scale(rgb, width, height, factor);
    writeFileSync(join(dir, name.replace(/\.ppm$/, '.png')),
                  encodePNG(width * factor, height * factor, big));
    n++;
}
console.log(`converted ${n} frames at ${factor}x`);
