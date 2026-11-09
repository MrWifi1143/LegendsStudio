#!/usr/bin/env python3
"""Upscale a texture export (legends-studio-cli <romfs> texexport <dir>) into a texture pack the recomps load.

    python tools/texpack_upscale.py <export dir> <pack dir> [--scale 2] [--esrgan <realesrgan-ncnn-vulkan(.exe)>]
                                    [--model realesr-animevideov3] [--kinds color,normal,mask,data] [--limit N] [--jobs N]

Each texture is treated by its kind (the manifest's second column, formats/texture.cpp tex_pack_kind):
  color   sRGB colour: Real-ESRGAN when --esrgan is given (the ncnn Vulkan build: runs on the GPU), Lanczos otherwise.
          Tested on both games (2026-11-09): ultrasharp-4x / remacri-4x / NMKD-Siax add ~2-2.8x the fine detail of a
          Lanczos upscale; realesr-animevideov3 only ~1.05x (a blur). The result is back-projected (see back_project):
          shrunk to the original size it IS the original, so nothing changes at a distance - only up close.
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


def back_project(up, orig, rounds=3):
    """up (the AI's colour at the new size, float H x W x 3) corrected until shrinking it back - a box filter, as the
    GPU's mips are made - gives the original: the texture keeps the game's look wherever it is seen at its own size
    or smaller (most of the time), the AI adds only what is finer than the original had."""
    small = (orig.shape[1], orig.shape[0])
    for _ in range(rounds):
        down = np.stack([np.asarray(Image.fromarray(np.ascontiguousarray(up[:, :, c])).resize(small, Image.BOX)) for c in range(3)], 2)
        up = up + lanczos_channels(orig - down, (up.shape[1], up.shape[0]))
    return np.clip(up, 0, 255)


def merge_alpha(src, rgb_up, dst, size, detail=1.0, backproj=True):
    """The AI-upscaled colour (rgb_up) with the original's alpha scaled by Lanczos. detail < 1 blends the AI's
    detail back towards a plain Lanczos upscale; backproj keeps the original's look at its own size (back_project)."""
    rgb = Image.open(rgb_up).convert('RGB')
    if rgb.size != size:
        rgb = rgb.resize(size, Image.LANCZOS)
    org = np.asarray(Image.open(src).convert('RGBA'), dtype=np.float32)
    up = np.asarray(rgb, dtype=np.float32)
    if detail < 1.0:
        up = detail * up + (1.0 - detail) * lanczos_channels(org[:, :, :3], size)
    if backproj and size != (org.shape[1], org.shape[0]):
        up = back_project(up, org[:, :, :3])
    al = np.clip(lanczos_channels(org[:, :, 3:4], size), 0, 255)
    o = np.concatenate([up, al], axis=2)
    Image.fromarray(np.rint(o).astype(np.uint8), 'RGBA').save(dst)


def merge_job(args):
    key, src, up, dst, size, detail, backproj = args
    try:
        merge_alpha(src, up, dst, size, detail, backproj)
        return None
    except Exception as e:  # (one bad file shouldn't throw away the rest of the batch)
        return '%s: %s' % (key, e)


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
    ap.add_argument('--model', default='ultrasharp-4x',
                    help='its model name (-n): ultrasharp-4x (default; Upscayl\'s ncnn build, github.com/upscayl/upscayl '
                         'resources/models - put its .param / .bin beside the others) adds real detail; remacri-4x and '
                         '4x_NMKD-Siax_200k are close; realesr-animevideov3 (comes with Real-ESRGAN) is barely sharper '
                         'than a plain upscale')
    ap.add_argument('--models-dir', help='where the model files are (default: models/ beside the executable)')
    ap.add_argument('--detail', type=float, default=1.0,
                    help='how much of the AI\'s detail to keep, 0..1 (less: closer to a plain upscale - tames invented patterns)')
    ap.add_argument('--no-backproject', action='store_true',
                    help='keep the AI\'s colours as they come (by default they are corrected so the texture, shrunk back '
                         'to its own size, is the game\'s: no change in look from a distance)')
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
            mdir = a.models_dir or os.path.join(os.path.dirname(os.path.abspath(a.esrgan)), 'models')
            if not os.path.exists(os.path.join(mdir, a.model + '.param')) and os.path.exists(os.path.join(mdir, a.model + '-x4.param')):
                a.model += '-x4'  # (realesr-animevideov3 is three files: -x2 / -x3 / -x4)
            if not os.path.exists(os.path.join(mdir, a.model + '.param')) and not os.path.exists(os.path.join(mdir, a.model + '-x4.param')):
                print('model %s not in %s: using realesr-animevideov3 (get %s for more detail)' % (a.model, mdir, a.model), flush=True)
                a.model = 'realesr-animevideov3'
            cmd = [a.esrgan, '-i', inp, '-o', outp, '-n', a.model, '-s', '4', '-f', 'png', '-m', mdir]
            print('running ' + ' '.join(cmd), flush=True)
            subprocess.run(cmd, check=True)
            jobs = []
            for r in ai:
                up = os.path.join(outp, r['key'] + '.png')
                if not os.path.exists(up):
                    errors.append(r['key'] + ': Real-ESRGAN wrote nothing')
                    continue
                jobs.append((r['key'], r['src'], up, r['dst'], r['size'], a.detail, not a.no_backproject))
            with ProcessPoolExecutor(max_workers=a.jobs) as ex:
                for i, err in enumerate(ex.map(merge_job, jobs, chunksize=4)):
                    if err:
                        errors.append(err)
                    if (i + 1) % 500 == 0:
                        print('  merged %d / %d' % (i + 1, len(jobs)), flush=True)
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
