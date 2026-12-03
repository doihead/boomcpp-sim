#!/usr/bin/env python3
"""Fetch a module's traces for a set of benches from S3 into a local cache,
verifying sha256 against each bench's run.json.  Idempotent.
  fetch_traces.py --module tile.frontend.fb --bench CF1 EM1 ... [--cache DIR] [--bucket B --prefix P]
Prints one local path per line (order of --bench).  Uses boto3 with the
caller's credentials (head) or presigned GET URLs passed via --urls-json
(workers)."""
import argparse, hashlib, json, os, sys, urllib.request
from pathlib import Path

def sha256(p: Path) -> str:
    h = hashlib.sha256()
    with p.open('rb') as f:
        for c in iter(lambda: f.read(1 << 24), b''): h.update(c)
    return h.hexdigest()

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--module', required=True); ap.add_argument('--bench', nargs='+', required=True)
    ap.add_argument('--cache', default=os.environ.get('BOOMCPP_TRACE_CACHE', str(Path.home() / 'boomcpp_trace_cache')))
    ap.add_argument('--bucket', default=os.environ.get('BOOMCPP_TRACE_BUCKET', '')); ap.add_argument('--prefix', default='boomcpp-traces/v1')
    ap.add_argument('--urls-json', help='{bench: {"run.json": url, "<module>.bct": url}} presigned GETs (worker mode)')
    ap.add_argument('--extra', nargs='*', default=[], help='extra per-bench files to fetch next to the trace (e.g. bench.elf)')
    a = ap.parse_args()
    urls = json.load(open(a.urls_json)) if a.urls_json else None
    s3 = None
    if not urls:
        import boto3; s3 = boto3.client('s3', region_name=os.environ.get("BOOMCPP_S3_REGION", "us-east-1"))
    def get(bench, fn, dst: Path):
        """Download to a per-process temp name and rename atomically; concurrent
        fetchers of the same file (several turns on one node) are harmless."""
        dst.parent.mkdir(parents=True, exist_ok=True); tmp = dst.with_suffix(dst.suffix + f'.part{os.getpid()}')
        try:
            if urls:
                with urllib.request.urlopen(urls[bench][fn], timeout=300) as r, tmp.open('wb') as f:
                    while chunk := r.read(1 << 24): f.write(chunk)
            else: s3.download_file(a.bucket, f'{a.prefix}/{bench}/{fn}', str(tmp))
            tmp.replace(dst)
        finally:
            if tmp.exists(): tmp.unlink()
    ok = True
    for b in a.bench:
        d = Path(a.cache) / b; rj = d / 'run.json'
        if not rj.exists(): get(b, 'run.json', rj)
        info = json.loads(rj.read_text()); fn = f'{a.module}.bct'; want = info['files'].get(fn, {}).get('sha256')
        p = d / fn
        if not p.exists() or (want and sha256(p) != want):
            get(b, fn, p)
            for _ in range(2):   # a concurrent fetcher may have replaced the file mid-check
                if not want or sha256(p) == want: break
            else: print(f'# checksum mismatch after download: {p}', file=sys.stderr); ok = False
        for x in a.extra:
            q = d / x
            if not q.exists():
                try: get(b, x, q)
                except Exception as e: print(f'# extra {x} for {b}: {e}', file=sys.stderr)
        print(p)
    return 0 if ok else 1

if __name__ == '__main__': sys.exit(main())
