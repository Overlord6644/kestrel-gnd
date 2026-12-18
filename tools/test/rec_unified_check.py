#!/usr/bin/env python3
"""Checks a unified recording as the receivers write it (dvr/camera_track.cpp)
against its source and against the reference remuxer's output.

  rec_unified_check.py SRC.mp4 OURS.mp4 [--ref REF.mp4] [--cut CUT.mp4]

SRC   the recording as written before (HEVC with the IMU SEI in the pictures)
OURS  `rec_unified_test remux SRC [SRC.telemetry.jsonl] OURS [CUT]`'s output
REF   docs-notes/ref/kestrel_remux.py's output for the same input
CUT   the same recording cut off part way and recovered (dvr_finalize_fragmented)

Needs ffprobe and ffmpeg. Prints what it checked, and the bytes per track and
per minute. Exit status 1 if a check failed.
"""
import json
import math
import struct
import subprocess
import sys

UUID = b'kestrel-air-IMU1'
fails = 0


def check(ok, what):
    global fails
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        fails += 1


def boxes(b, s=0, e=None):
    e = len(b) if e is None else e
    i = s
    while i + 8 <= e:
        size, typ = struct.unpack('>I4s', b[i:i + 8])
        hdr = 8
        if size == 1:
            size = struct.unpack('>Q', b[i + 8:i + 16])[0]
            hdr = 16
        elif size == 0:
            size = e - i
        if size < hdr or i + size > e:
            raise ValueError('bad box at %d' % i)
        yield typ.decode('latin1'), i, i + hdr, i + size
        i += size


def child(b, s, e, name):
    for t, a, d, z in boxes(b, s, e):
        if t == name:
            return a, d, z
    return None


def path(b, s, e, *names):
    r = (None, s, e)
    for n in names:
        r = child(b, r[1], r[2], n)
        if r is None:
            return None
    return r


def tracks(f):
    """[{kind, entry, mime, samples:[(time, dur, bytes)]}] of a plain MP4"""
    moov = child(f, 0, len(f), 'moov')
    out = []
    for t, s, d, e in boxes(f, moov[1], moov[2]):
        if t != 'trak':
            continue
        hdlr = path(f, d, e, 'mdia', 'hdlr')
        kind = f[hdlr[1] + 8:hdlr[1] + 12].decode()
        stbl = path(f, d, e, 'mdia', 'minf', 'stbl')
        stsd = child(f, stbl[1], stbl[2], 'stsd')
        entry = f[stsd[1] + 12:stsd[1] + 16].decode('latin1')
        mime = None
        if entry == 'mett':
            p = stsd[1] + 8 + 8 + 8
            p = f.index(b'\0', p) + 1
            mime = f[p:f.index(b'\0', p)].decode()
        elst = path(f, d, e, 'edts', 'elst')
        lead = 0
        if elst:
            n = struct.unpack('>I', f[elst[1] + 4:elst[1] + 8])[0]
            if n and struct.unpack('>i', f[elst[1] + 12:elst[1] + 16])[0] == -1:
                lead = struct.unpack('>I', f[elst[1] + 8:elst[1] + 12])[0] * 90  # movie 1000 -> 90 kHz
        r = child(f, stbl[1], stbl[2], 'stts'); p = r[1] + 4
        n = struct.unpack('>I', f[p:p + 4])[0]; p += 4
        durs = []
        for _ in range(n):
            c, dl = struct.unpack('>II', f[p:p + 8]); p += 8
            durs += [dl] * c
        r = child(f, stbl[1], stbl[2], 'stsz'); p = r[1] + 4
        ss, cnt = struct.unpack('>II', f[p:p + 8]); p += 8
        sizes = [ss] * cnt if ss else list(struct.unpack('>%dI' % cnt, f[p:p + 4 * cnt]))
        r = child(f, stbl[1], stbl[2], 'stco'); wide = False
        if r is None:
            r = child(f, stbl[1], stbl[2], 'co64'); wide = True
        p = r[1] + 4; n = struct.unpack('>I', f[p:p + 4])[0]; p += 4
        chunks = list(struct.unpack('>%d%s' % (n, 'Q' if wide else 'I'), f[p:p + (8 if wide else 4) * n]))
        # one sample a chunk (stsc 1,1,1) is what the DVR writes
        r = child(f, stbl[1], stbl[2], 'stsc'); p = r[1] + 4
        assert struct.unpack('>I', f[p:p + 4])[0] == 1 and struct.unpack('>II', f[p + 4:p + 12]) == (1, 1)
        samples, t0 = [], lead
        for dl, sz, off in zip(durs, sizes, chunks):
            samples.append((t0, dl, f[off:off + sz]))
            t0 += dl
        out.append(dict(kind=kind, entry=entry, mime=mime, samples=samples))
    return out


def find(trs, entry, mime=None):
    for t in trs:
        if t['entry'] == entry and (mime is None or t['mime'] == mime):
            return t
    return None


def nals(sample):
    i, out = 0, []
    while i + 4 <= len(sample):
        n = struct.unpack('>I', sample[i:i + 4])[0]
        out.append(sample[i + 4:i + 4 + n]); i += 4 + n
    return out


def strip(sample):
    keep = [n for n in nals(sample) if not (((n[0] >> 1) & 0x3f) == 40 and UUID in n[:48])]
    return b''.join(struct.pack('>I', len(n)) + n for n in keep)


def gpmf(b):
    """(stmp, tsmp, gyro rows, accel rows)"""
    res = {'stmp': None, 'tsmp': None, 'GYRO': [], 'ACCL': []}

    def walk(s, e):
        while s + 8 <= e:
            key = b[s:s + 4].decode('latin1'); typ = b[s + 4]; size = b[s + 5]
            rep = struct.unpack('>H', b[s + 6:s + 8])[0]; n = size * rep; d = s + 8
            if typ == 0:
                walk(d, d + n)
            elif key == 'STMP' and res['stmp'] is None:
                res['stmp'] = struct.unpack('>Q', b[d:d + 8])[0]
            elif key == 'TSMP' and res['tsmp'] is None:
                res['tsmp'] = struct.unpack('>I', b[d:d + 4])[0]
            elif key in ('GYRO', 'ACCL'):
                res[key] += [struct.unpack('>hhh', b[d + 6 * k:d + 6 * k + 6]) for k in range(rep)]
            s = d + ((n + 3) & ~3)
    walk(0, len(b))
    return res


def framemd5(p):
    # one thread: the radio-damaged pictures' concealment is not deterministic otherwise
    out = subprocess.run(['ffmpeg', '-v', 'error', '-threads', '1', '-i', p, '-map', '0:0', '-f', 'framemd5', '-'],
                         capture_output=True, text=True)
    rows = [l.split(',') for l in out.stdout.splitlines() if l and not l.startswith('#')]
    return [(r[2].strip(), r[5].strip()) for r in rows], out.stderr.count('\n')


def states(meta):
    """[(t, state after the sample)] of a JSON track (the header left out)"""
    st, out = {}, []
    for t, dl, b in meta['samples'][1:]:
        j = json.loads(b)
        j.pop('msp', None)
        for k, v in j.pop('text', {}).items():
            st['text:' + k] = v
        st.update(j)
        out.append((t, dict(st)))
    return out


def state_at(sts, t):
    lo, hi = 0, len(sts)
    while lo < hi:
        m = (lo + hi) // 2
        if sts[m][0] <= t: lo = m + 1
        else: hi = m
    return sts[lo - 1][1] if lo else {}


def main(argv):
    args = [a for a in argv if not a.startswith('--')]
    opt = {argv[i]: argv[i + 1] for i in range(len(argv) - 1) if argv[i].startswith('--')}
    src, ours = args[0], args[1]
    ref = opt.get('--ref')
    cut = opt.get('--cut')
    S = open(src, 'rb').read(); O = open(ours, 'rb').read()
    st = tracks(S); ot = tracks(O)
    sv = find(st, 'hvc1'); ov = find(ot, 'hvc1'); og = find(ot, 'gpmd')
    om = find(ot, 'mett', 'application/vnd.fpvos.meta+json')

    # ffprobe: what a player sees
    pr = json.loads(subprocess.run(['ffprobe', '-v', 'error', '-show_streams', '-of', 'json', ours],
                                   capture_output=True, text=True).stdout)
    kinds = [(s['codec_type'], s.get('codec_tag_string')) for s in pr['streams']]
    oo = find(ot, 'mett', 'application/vnd.fpvos.overlay')
    want = [('video', 'hvc1'), ('data', 'gpmd')] + ([('data', 'mett')] if oo else []) + [('data', 'mett')]
    check(kinds == want, 'ffprobe: hevc + gpmd + %smett data streams (%s)' % ('overlay mett + ' if oo else '', kinds))
    if oo:
        # the HUD overlay track (app/overlay_recording.hpp): v1 samples, a sync sample first, then one every ~2 s
        smp = oo['samples']
        check(all(b[:1] == b'\x01' for _, _, b in smp), 'overlay: %d samples, all of version 1' % len(smp))
        syncs = [t for t, _, b in smp if b[1] & 1]
        check(bool(smp) and smp[0][2][1] & 1, 'overlay: the first sample a sync sample')
        gaps = [b - a for a, b in zip(syncs, syncs[1:])]
        check(bool(gaps) and max(gaps) <= 3 * 90000, 'overlay: %d sync samples, at most %.2f s apart'
              % (len(syncs), max(gaps) / 90000 if gaps else 0))

    # video: every picture, the source's minus the IMU SEI, byte for byte
    same = len(sv['samples']) == len(ov['samples']) and all(
        strip(a[2]) == b[2] and a[0] == b[0] and a[1] == b[1] for a, b in zip(sv['samples'], ov['samples']))
    check(same, 'video: %d pictures, each the source\'s without its IMU SEI, same times' % len(ov['samples']))
    check(not any(UUID in s[2] for s in ov['samples']), 'no IMU SEI left in a picture')
    a, ea = framemd5(src)
    b, eb = framemd5(ours)
    check(a == b, 'ffmpeg framemd5: %d decoded pictures identical to the source\'s, same pts (decoder messages %d / %d)'
          % (len(b), ea, eb))

    # GPMF
    g = [gpmf(s[2]) for s in og['samples']]
    rows = sum(len(x['GYRO']) for x in g)
    dur = sum(s[1] for s in ov['samples'])
    check(len(og['samples']) == math.ceil(dur / 90000), 'GPMF: %d samples, one per second of video' % len(g))
    check(g[-1]['tsmp'] == rows and all(len(x['GYRO']) == len(x['ACCL']) for x in g),
          'GPMF: TSMP %d = samples written, GYRO and ACCL rows paired' % rows)
    check(sum(s[1] for s in og['samples']) == dur and sum(s[1] for s in om['samples']) == dur,
          'GPMF and JSON tracks as long as the video (%d ticks)' % dur)
    hdr = json.loads(om['samples'][0][2])
    check(om['samples'][0][0] == 0 and hdr['format'] == 'fpvos.recording' and hdr['tracks']['gpmf'] == 2,
          'JSON: the header at 0 (%s)' % ', '.join(sorted(hdr)))
    # (the last may come sooner: at the close, what changed up to the video's end)
    gaps = [b2[0] - a2[0] for a2, b2 in zip(om['samples'][1:], om['samples'][2:-1])]
    check(not gaps or min(gaps) >= 9000, 'JSON: readings at most 10 a second (%d samples)' % len(om['samples']))

    sizes = {'video': sum(len(s[2]) for s in ov['samples']), 'gpmf': sum(len(s[2]) for s in og['samples']),
             'meta': sum(len(s[2]) for s in om['samples'])}
    if oo:
        sizes['overlay'] = sum(len(s[2]) for s in oo['samples'])
    mins = dur / 90000 / 60
    print('sizes (%.1f s): file %d B; ' % (dur / 90000, len(O)) +
          ', '.join('%s %d B = %.3f MB/min' % (k, v, v / mins / 1e6) for k, v in sizes.items()) +
          '; source file %d B, its IMU SEI %d B' % (len(S), sum(len(s[2]) - len(strip(s[2])) for s in sv['samples'])))

    if ref:
        R = open(ref, 'rb').read()
        rt = tracks(R)
        rv, rg, rm = find(rt, 'hvc1'), find(rt, 'gpmd'), find(rt, 'mett')
        check(all(x[2] == y[2] for x, y in zip(rv['samples'], ov['samples'])) and len(rv['samples']) == len(ov['samples']),
              'video samples byte-identical to the reference remuxer\'s')
        r = [gpmf(s[2]) for s in rg['samples']]
        rrows = [row for x in r for row in x['GYRO']]
        orows = [row for x in g for row in x['GYRO']]
        racc = [row for x in r for row in x['ACCL']]
        oacc = [row for x in g for row in x['ACCL']]
        check(len(rg['samples']) == len(og['samples']), 'GPMF: as many samples as the reference (%d)' % len(r))
        # The values: the same samples in the same order (the running fit may
        # put a sample at a second's edge into the next one, not change it)
        check(abs(len(rrows) - len(orows)) <= 0.001 * len(rrows) + 5,
              'GPMF: %d IMU samples, reference %d' % (len(orows), len(rrows)))
        # Each of our samples is the reference's, in the same order: a running
        # fit may only leave out a sample at a second's edge
        import difflib
        ours_rows = list(zip(orows, oacc))
        ref_rows = list(zip(rrows, racc))
        sm = difflib.SequenceMatcher(None, ours_rows, ref_rows, autojunk=False)
        eq = sum(m.size for m in sm.get_matching_blocks())
        check(eq == len(ours_rows), 'GPMF: GYRO/ACCL values the reference\'s, sample for sample, in order (%d of ours, '
              '%d of the reference\'s)' % (eq, len(ref_rows)))
        # per-second placement: how far each second's first sample lies from the reference's
        dt = [abs((x['stmp'] or 0) - (y['stmp'] or 0)) for x, y in zip(g, r) if x['GYRO'] and y['GYRO']]
        dt.sort()
        check(dt and dt[len(dt) // 2] < 3000, 'GPMF: STMP within %.1f ms of the reference\'s (median; max %.1f ms)'
              % (dt[len(dt) // 2] / 1000, dt[-1] / 1000))
        # JSON: the readings at each of our samples' times are the reference's then
        os_, rs = states(om), states(rm)
        bad = [t for t, s in os_ if {k: v for k, v in state_at(rs, t).items()} != s]
        check(not bad, 'JSON: the readings at each of our %d samples equal the reference\'s at that time%s'
              % (len(os_), '' if not bad else ' (%d differ, first at %d)' % (len(bad), bad[0])))
        check(state_at(rs, 10 ** 12) == os_[-1][1], 'JSON: the last state the same')
        print('reference sizes: gpmf %d B, meta %d B (%d samples) - ours %d B, %d B (%d samples)'
              % (sum(len(s[2]) for s in rg['samples']), sum(len(s[2]) for s in rm['samples']), len(rm['samples']),
                 sizes['gpmf'], sizes['meta'], len(om['samples'])))

    if cut:
        C = open(cut, 'rb').read()
        ct = tracks(C)
        cv, cg, cm = find(ct, 'hvc1'), find(ct, 'gpmd'), find(ct, 'mett')
        n = len(cv['samples'])
        check(0 < n < len(ov['samples']) and all(x[2] == y[2] for x, y in zip(cv['samples'], ov['samples'])),
              'cut short: %d pictures recovered, the same as the whole recording\'s first ones' % n)
        cd = sum(s[1] for s in cv['samples'])
        check(cg and cm and sum(s[1] for s in cg['samples']) == cd and sum(s[1] for s in cm['samples']) == cd,
              'cut short: GPMF (%d) and JSON (%d samples) recovered to the video\'s end'
              % (len(cg['samples']), len(cm['samples'])))
        check(all(x[2] == y[2] for x, y in zip(cg['samples'][:-1], og['samples'])),
              'cut short: its GPMF seconds the whole recording\'s')
        c, ec = framemd5(cut)
        check(c == b[:len(c)] and len(c) == n, 'cut short: ffmpeg decodes its %d pictures as the whole one\'s' % len(c))
    print('FAILED' if fails else 'all passed')
    return 1 if fails else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
