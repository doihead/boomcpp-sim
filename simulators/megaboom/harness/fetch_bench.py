#!/usr/bin/env python3
"""Fetch any set of per-bench files (traces, run.json, bench.elf) from S3 into the node cache.
Idempotent; .bct files are verified against run.json's sha256 list.  Worker mode uses presigned
GET URLs ({bench: {filename: url}}); head mode uses boto3.
  fetch_bench.py --bench CF1 EM1 --files run.json bench.elf tile.bct ... [--urls-json U] [--cache DIR]
Prints "<bench> <n_files>" per bench; exits 1 if anything is missing afterwards."""
import argparse, hashlib, json, os, sys, urllib.request
from pathlib import Path

def sha256(p: Path) -> str:
    h = hashlib.sha256()
    with p.open('rb') as f:
        for c in iter(lambda: f.read(1 << 24), b''): h.update(c)
    return h.hexdigest()

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--bench', nargs='+', required=True); ap.add_argument('--files', nargs='+', required=True)
    ap.add_argument('--cache', default=os.environ.get('BOOMCPP_TRACE_CACHE', str(Path.home() / 'boomcpp_trace_cache')))
    ap.add_argument('--bucket', default=os.environ.get('BOOMCPP_TRACE_BUCKET', '')); ap.add_argument('--prefix', default='boomcpp-traces/v1')
    ap.add_argument('--urls-json'); ap.add_argument('--optional', nargs='*', default=[], help='files that may be absent (e.g. bench.elf for ckpt windows)')
    a = ap.parse_args()
    urls = json.load(open(a.urls_json)) if a.urls_json else None
    s3 = None
    if not urls:
        import boto3; s3 = boto3.client('s3', region_name=os.environ.get("BOOMCPP_S3_REGION", "us-east-1"))
    def get(bench, fn, dst: Path):
        dst.parent.mkdir(parents=True, exist_ok=True); tmp = dst.with_suffix(dst.suffix + f'.part{os.getpid()}')
        try:
            if urls:
                with urllib.request.urlopen(urls[bench][fn], timeout=600) as r, tmp.open('wb') as f:
                    while chunk := r.read(1 << 24): f.write(chunk)
            else: s3.download_file(a.bucket, f'{a.prefix}/{bench}/{fn}', str(tmp))
            tmp.replace(dst)
        finally:
            if tmp.exists(): tmp.unlink()
    ok = True
    for b in a.bench:
        d = Path(a.cache) / b; rj = d / 'run.json'
        if not rj.exists(): get(b, 'run.json', rj)
        info = json.loads(rj.read_text()); got = 0
        for fn in a.files:
            if fn == 'run.json': got += 1; continue
            p = d / fn; want = info.get('files', {}).get(fn, {}).get('sha256')
            try:
                if not p.exists() or (want and sha256(p) != want):
                    get(b, fn, p)
                    if want and sha256(p) != want: print(f'# checksum mismatch after download: {p}', file=sys.stderr); ok = False
                got += 1
            except Exception as e:
                if fn in a.optional: continue
                print(f'# {b}/{fn}: {e}', file=sys.stderr); ok = False
        print(f'{b} {got}')
    return 0 if ok else 1

if __name__ == '__main__': sys.exit(main())
