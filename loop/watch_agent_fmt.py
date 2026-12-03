#!/usr/bin/env python3
"""Pretty-print a claude CLI transcript (JSONL) from stdin as it grows: agent text, tool calls, tool results."""
import json, sys
for line in sys.stdin:
    try: d = json.loads(line)
    except Exception: continue
    t = d.get("type"); m = d.get("message", {}); ts = (d.get("timestamp") or "")[11:19]
    if t == "assistant":
        for c in m.get("content", []):
            if c.get("type") == "text" and c["text"].strip(): print("\n[%s] AGENT: %s\n" % (ts, c["text"].strip()), flush=True)
            elif c.get("type") == "tool_use":
                inp = c.get("input", {}); cmd = inp.get("command") or json.dumps(inp); name = c["name"].split("__")[-1]
                print("[%s] >> %s: %s" % (ts, name, cmd[:400]), flush=True)
    elif t == "user" and isinstance(m.get("content"), list):
        for c in m["content"]:
            if c.get("type") == "tool_result":
                out = c.get("content"); out = out if isinstance(out, str) else " ".join(x.get("text", "") for x in out if isinstance(x, dict))
                out = out.strip(); more = " ...(%d more chars)" % (len(out) - 600) if len(out) > 600 else ""
                print("[%s] << %s%s" % (ts, out[:600], more), flush=True)
