"""Regression test for the actual FetchJet Android FFmpeg build, using synthetic videos."""
import argparse
import pathlib
import re
import shlex
import subprocess
import tempfile


def run(args):
    return subprocess.run(args, capture_output=True, text=True, check=True).stdout


def hashes(text):
    rows = [line.split(',') for line in text.splitlines() if line and not line.startswith('#')]
    assert len(rows) == 2, f'expected two frames, got {len(rows)}'
    digest = [row[-1].strip() for row in rows]
    assert all(re.fullmatch(r'[a-f0-9]{64}', h) for h in digest)
    return digest


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('libs', type=pathlib.Path)
    p.add_argument('--adb', default='adb')
    p.add_argument('--serial', required=True)
    p.add_argument('--host-ffmpeg', default='ffmpeg')
    p.add_argument('--retained', type=pathlib.Path, help='Optional already downloaded local clip')
    a = p.parse_args()
    adb = [a.adb, '-s', a.serial]
    device = run(adb + ['shell', 'mktemp -d /data/local/tmp/fjboundary.XXXXXX']).strip()
    assert re.fullmatch(r'/data/local/tmp/fjboundary\.[A-Za-z0-9]+', device), device
    failures, pushed = [], []
    count = 0
    try:
        for lib in a.libs.glob('lib*.so'):
            run(adb + ['push', str(lib), device + '/' + lib.name]); pushed.append(lib.name)
        run(adb + ['shell', f'chmod 755 {device}/libffmpeg.so'])
        def remote(*args):
            return run(adb + ['shell', f'cd {device} && LD_LIBRARY_PATH={device} ./libffmpeg.so ' + shlex.join(args)])
        for label, flag, name in [('SHA-256 muxer','-muxers','framehash'), ('raw frame encoder','-encoders','rawvideo'), ('AV1 software decoder','-decoders','libdav1d'), ('timeline muxer','-muxers','framecrc'), ('wrapped-frame encoder','-encoders','wrapped_avframe'), ('MPEG-4 fallback encoder','-encoders','mpeg4')]:
            count += 1
            try:
                output = remote('-hide_banner', flag)
                assert re.search(r'(?m)^\s*[A-Z.]+\s+' + name + r'\s', output), f'missing {name}'
                print('PASS', label)
            except (AssertionError, subprocess.CalledProcessError) as exc:
                print('FAIL', label, str(exc)); failures.append(label)
        with tempfile.TemporaryDirectory() as td:
            for name, encoder in [('h264', 'libx264'), ('av1', 'libaom-av1')]:
                fixture = pathlib.Path(td) / (name + '.mp4')
                run([a.host_ffmpeg, '-hide_banner', '-v', 'error', '-f', 'lavfi', '-i', 'testsrc2=size=96x64:rate=25', '-f', 'lavfi', '-i', 'anullsrc=r=48000:cl=stereo', '-t', '1', '-g', '25', '-c:v', encoder, '-c:a', 'aac', '-pix_fmt', 'yuv420p', '-y', str(fixture)])
                run(adb + ['push', str(fixture), device + '/' + fixture.name]); pushed.append(fixture.name)
                args = ['-an', '-vf', 'trim=end_frame=602,trim=end=0.12,select=(not(n)+gte(t\\,0))', '-frames:v', '2', '-c:v', 'rawvideo', '-fps_mode:v', 'passthrough', '-enc_time_base:v', 'demux', '-avoid_negative_ts', 'disabled', '-f', 'framehash', '-']
                expected = hashes(run([a.host_ffmpeg, '-v', 'error', '-xerror', '-i', str(fixture)] + args))
                count += 1
                try:
                    actual = hashes(remote('-v', 'error', '-xerror', '-i', fixture.name, *args))
                    assert actual == expected, 'frame fingerprints differ'
                    print('PASS', name, 'boundary fingerprints')
                except (AssertionError, subprocess.CalledProcessError) as exc:
                    print('FAIL', name, 'boundary fingerprints', getattr(exc, 'stderr', None) or str(exc)); failures.append(name)
                # Same full decoded-timeline and compressed-packet commands as VideoCut.sectionBounds.
                for title, timeline_args in [
                    ('decoded timeline', ['-xerror', '-copyts', '-i', fixture.name, '-map', '0:v', '-map', '0:a?', '-fps_mode:v', 'passthrough', '-enc_time_base:v', 'demux', '-c:v', 'wrapped_avframe', '-c:a', 'pcm_s16le', '-f', 'framecrc', '-']),
                    ('packet timeline', ['-copyts', '-advanced_editlist', '0', '-i', fixture.name, '-map', '0:v', '-map', '0:a?', '-t', '1', '-c', 'copy', '-f', 'framemd5', '-'])
                ]:
                    count += 1
                    try:
                        report = remote('-y', '-nostdin', '-v', 'error', *timeline_args)
                        assert '#media_type 0: video' in report and '#media_type 1: audio' in report
                        rows = [r.split(',') for r in report.splitlines() if r and not r.startswith('#')]
                        assert len(rows) > 20 and {r[0].strip() for r in rows} == {'0','1'}
                        print('PASS', name, title)
                    except (AssertionError, subprocess.CalledProcessError) as exc:
                        print('FAIL', name, title, getattr(exc, 'stderr', None) or str(exc)); failures.append(name + ' ' + title)
        if a.retained is not None:
            count += 1
            run(adb + ['push', str(a.retained), device + '/retained.mp4']); pushed.append('retained.mp4')
            try:
                report = remote('-y', '-nostdin', '-v', 'error', '-xerror', '-copyts', '-i', 'retained.mp4', '-map', '0:v', '-map', '0:a?', '-fps_mode:v', 'passthrough', '-enc_time_base:v', 'demux', '-c:v', 'wrapped_avframe', '-c:a', 'pcm_s16le', '-f', 'framecrc', '-')
                assert '#media_type 0: video' in report and '#media_type 1: audio' in report
                rows = [r for r in report.splitlines() if r and not r.startswith('#')]
                assert len(rows)>100
                print('PASS retained previously failed clip', len(rows), 'decoded frames/packets')
            except (AssertionError, subprocess.CalledProcessError) as exc:
                print('FAIL retained clip', getattr(exc, 'stderr', None) or str(exc)); failures.append('retained clip')
    finally:
        for name in pushed:
            run(adb + ['shell', 'rm -f ' + shlex.quote(device + '/' + name)])
        run(adb + ['shell', 'rmdir ' + device])
    if failures:
        raise SystemExit(f'{len(failures)} checks failed: {", ".join(failures)}')
    print(f'{count} checks passed')


if __name__ == '__main__':
    main()
