#!/usr/bin/env python3
"""Upscale a texture export (legends-studio-cli <romfs> texexport <dir>) into a texture pack the recomps load.

    python tools/texpack_upscale.py <export dir> <pack dir> [--scale 2] [--esrgan <realesrgan-ncnn-vulkan(.exe)>]
                                    [--model realesr-animevideov3] [--kinds color,normal,mask,data] [--limit N] [--jobs N]

Each texture is treated by its kind (the manifest's second column, formats/texture.cpp tex_pack_kind):
  color   sRGB colour: Real-ESRGAN when --esrgan is given (the ncnn Vulkan build: runs on the GPU), Lanczos otherwise.
          Tested on Arceus (2026-11-09): realesr-animevideov3 stays closest to the original; x4plus loses fine grain.
          Alpha is always scaled on its own with Lanczos (an AI model invents detail there: cut-out edges move).
  normal  BC5 normal maps (x, y in red / green): Lanczos on x / y as signed floats, z rebuilt, the vector
          renormalized - an AI model treats them as photos and invents bumps that make the lighting shimmer.
  mask    one-channel data (AO, roughness, layer masks) and
  data    other linear RGBA (packed AO / roughness / metal): Lanczos per channel, clamped. No invented detail -
          these say where materials go, not what they look like.
The pack is <pack dir>/textures/<key>.png (the key names the game's texture: the recomp replaces it when the game
uploads it) plus <pack dir>/manifest.tsv with the new sizes. Textures already in the pack are left alone (re-runs only
add what's missing; delete a file to redo it). Hand-edited replacements: put your own <key>.png in the pack.

Needs Python 3.8+, Pillow and numpy (pip install pillow numpy).
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ProcessPoolExecutor

import numpy as np
from PIL import Image

MAX_SIDE = 8192  # (the recomps' texture limit stays far above; keeps a 4x of a 4096 map out)
Image.MAX_IMAGE_PIXELS = None  # (our own exports: Real-ESRGAN's 4x of a 4096 map is 268 M pixels, over Pillow's bomb limit)


def read_manifest(path):
    rows = []
    with open(path, encoding='utf-8') as f:
        for line in f:
            if line.startswith('#') or not line.strip():
                continue
            c = line.rstrip('\n').split('\t')
            if len(c) < 10 or c[0] == '-':
                continue
            rows.append({'key': c[0], 'kind': c[1], 'w': int(c[2]), 'h': int(c[3]), 'format': c[4], 'srgb': c[5],
                         'mips': c[6], 'layers': c[7], 'name': c[8], 'source': c[9]})
    return rows


def target_size(w, h, scale):
    s = scale
    while s > 1 and max(w, h) * s > MAX_SIDE:
        s //= 2
    return w * s, h * s


def lanczos_channels(a, size):
    """a: H x W x C float32 -> resized per channel with Lanczos (Pillow 'F' mode keeps floats, no clamping)."""
    out = [np.asarray(Image.fromarray(np.ascontiguousarray(a[:, :, c])).resize(size, Image.LANCZOS)) for c in range(a.shape[2])]
    return np.stack(out, axis=2)


def upscale_plain(src, dst, size):
    a = np.asarray(Image.open(src).convert('RGBA'), dtype=np.float32)
    o = np.clip(lanczos_channels(a, size), 0, 255)
    Image.fromarray(np.rint(o).astype(np.uint8), 'RGBA').save(dst)


def upscale_normal(src, dst, size):
    a = np.asarray(Image.open(src).convert('RGBA'), dtype=np.float32)
    xy = a[:, :, :2] / 127.5 - 1.0
    xy = lanczos_channels(xy, size)
    n2 = np.sum(xy * xy, axis=2, keepdims=True)
    xy = np.where(n2 > 1.0, xy / np.sqrt(np.maximum(n2, 1e-12)), xy)  # (outside the unit disc: back onto it)
    z = np.sqrt(np.clip(1.0 - np.sum(xy * xy, axis=2, keepdims=True), 0.0, 1.0))
    o = np.concatenate([(xy + 1.0) * 127.5, (z + 1.0) * 127.5, np.full(z.shape, 255.0, np.float32)], axis=2)
    Image.fromarray(np.rint(np.clip(o, 0, 255)).astype(np.uint8), 'RGBA').save(dst)


def merge_alpha(src, rgb_up, dst, size):
    """The AI-upscaled colour (rgb_up) with the original's alpha scaled by Lanczos."""
    rgb = Image.open(rgb_up).convert('RGB')
    if rgb.size != size:
        rgb = rgb.resize(size, Image.LANCZOS)
    a = np.asarray(Image.open(src).convert('RGBA'), dtype=np.float32)[:, :, 3:4]
    al = np.clip(lanczos_channels(a, size), 0, 255)
    o = np.concatenate([np.asarray(rgb, dtype=np.float32), al], axis=2)
    Image.fromarray(np.rint(o).astype(np.uint8), 'RGBA').save(dst)


def job(args):
    kind, src, dst, size = args  # (kind by format: normal = BC5, mask = BC4 / R8 - formats/texture.cpp tex_pack_kind)
    try:
        (upscale_normal if kind == 'normal' else upscale_plain)(src, dst, size)
        return None
    except Exception as e:  # (one bad file shouldn't stop the batch)
        return '%s: %s' % (os.path.basename(src), e)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('export')
    ap.add_argument('pack')
    ap.add_argument('--scale', type=int, default=2, choices=[2, 4])
    ap.add_argument('--esrgan', help='realesrgan-ncnn-vulkan executable: colour textures upscaled by it')
    ap.add_argument('--model', default='realesr-animevideov3',
                    help='its model name (-n): realesr-animevideov3 (default) keeps the game\'s painted texture; '
                         'realesrgan-x4plus sharpens more but smooths grain; realesrgan-x4plus-anime draws in lines')
    ap.add_argument('--kinds', default='color,normal,mask,data')
    ap.add_argument('--limit', type=int, default=0)
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    a = ap.parse_args()

    rows = read_manifest(os.path.join(a.export, 'manifest.tsv'))
    kinds = set(a.kinds.split(','))
    os.makedirs(os.path.join(a.pack, 'textures'), exist_ok=True)
    todo = []
    for r in rows:
        if r['kind'] not in kinds:
            continue
        src = os.path.join(a.export, 'textures', r['key'] + '.png')
        dst = os.path.join(a.pack, 'textures', r['key'] + '.png')
        if not os.path.exists(src) or os.path.exists(dst):
            continue
        r['size'] = target_size(r['w'], r['h'], a.scale)
        r['src'], r['dst'] = src, dst
        todo.append(r)
        if a.limit and len(todo) >= a.limit:
            break
    ai = [r for r in todo if r['kind'] == 'color' and a.esrgan]
    plain = [r for r in todo if not (r['kind'] == 'color' and a.esrgan)]
    print('%d textures to do: %d with Real-ESRGAN, %d filtered' % (len(todo), len(ai), len(plain)), flush=True)

    errors = []
    if ai:  # one batch run of the upscaler over a folder of the colour textures (RGB), then their alpha merged back
        tmp = tempfile.mkdtemp(prefix='.esrgan_', dir=a.pack)  # (beside the pack: the 4x intermediates of a whole game
        # are ~20 GB - too much for a RAM-backed /tmp)
        try:
            inp, outp = os.path.join(tmp, 'in'), os.path.join(tmp, 'out')
            os.makedirs(inp)
            os.makedirs(outp)
            for r in ai:
                Image.open(r['src']).convert('RGB').save(os.path.join(inp, r['key'] + '.png'))
            cmd = [a.esrgan, '-i', inp, '-o', outp, '-n', a.model, '-s', '4', '-f', 'png']
            print('running ' + ' '.join(cmd), flush=True)
            subprocess.run(cmd, check=True)
            for r in ai:
                up = os.path.join(outp, r['key'] + '.png')
                if not os.path.exists(up):
                    errors.append(r['key'] + ': Real-ESRGAN wrote nothing')
                    continue
                try:
                    merge_alpha(r['src'], up, r['dst'], r['size'])
                except Exception as e:  # (one bad file shouldn't throw away the rest of the batch)
                    errors.append('%s: %s' % (r['key'], e))
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
    with ProcessPoolExecutor(max_workers=a.jobs) as ex:
        for i, err in enumerate(ex.map(job, [(r['kind'], r['src'], r['dst'], r['size']) for r in plain], chunksize=8)):
            if err:
                errors.append(err)
            if (i + 1) % 500 == 0:
                print('  %d / %d' % (i + 1, len(plain)), flush=True)

    with open(os.path.join(a.pack, 'manifest.tsv'), 'w', encoding='utf-8') as f:  # (the pack's own: new sizes)
        f.write('# key\tkind\twidth\theight\tformat\tsrgb\tmips\tlayers\tname\tsource\n')
        for r in rows:
            dst = os.path.join(a.pack, 'textures', r['key'] + '.png')
            if os.path.exists(dst):
                w, h = Image.open(dst).size
                f.write('\t'.join([r['key'], r['kind'], str(w), str(h), r['format'], r['srgb'], r['mips'], r['layers'],
                                   r['name'], r['source']]) + '\n')
    for e in errors[:20]:
        print('  failed: ' + e)
    print('done: %d upscaled, %d failed -> %s' % (len(todo) - len(errors), len(errors), a.pack))
    return 1 if errors and len(errors) == len(todo) else 0


if __name__ == '__main__':
    sys.exit(main())
