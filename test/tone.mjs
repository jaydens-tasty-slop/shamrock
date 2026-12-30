// A minute of 1 kHz for the browser's stand-in microphone, which clicks where it
// begins the file again
import { mkdir, writeFile } from 'node:fs/promises';
import path from 'node:path';

export const HZ = 1000, LEVEL = 8192;
export async function toneFile() {
  const RATE = 48000, FRAMES = RATE * 60, file = path.resolve(import.meta.dirname, '../build/tone-1k.wav');
  const wav = Buffer.alloc(44 + FRAMES * 2);
  wav.write('RIFF'); wav.writeUInt32LE(36 + FRAMES * 2, 4); wav.write('WAVEfmt ', 8); wav.writeUInt32LE(16, 16);
  wav.writeUInt16LE(1, 20); wav.writeUInt16LE(1, 22); wav.writeUInt32LE(RATE, 24); wav.writeUInt32LE(RATE * 2, 28);
  wav.writeUInt16LE(2, 32); wav.writeUInt16LE(16, 34); wav.write('data', 36); wav.writeUInt32LE(FRAMES * 2, 40);
  for (let i = 0; i < FRAMES; i++) wav.writeInt16LE(Math.round(LEVEL * Math.sin(2 * Math.PI * HZ * i / RATE)), 44 + i * 2);
  await mkdir(path.dirname(file), { recursive: true });
  await writeFile(file, wav);
  return file;
}
