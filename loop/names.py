"""Short names for the speed loop's per-turn MCP tools.

Claude's API caps a tool name at 128 characters and chia exposes a ChiaTool method as
``mcp__<name>__<name>_<method>`` (the server and the tool both carry <name>), so with the
methods run_command (12 chars) and preflight_status (17 chars) the tool name must be
<= 52 characters.  Long manifest ids such as tile.frontend.bpd.banked_predictors_0.tage
blew that limit on 2026-10-08: the API answered 400 and the agent could not call its
workspace tool at all, which the loop saw only as an empty transcript.

Usage from a shell (watch_agent.sh):  python3 loop/names.py ws_bash_mod 1 tile.frontend.bpd
"""
import hashlib
import sys

MAX_NAME = 52
ABBREV = (("tile_", ""), ("frontend_", "fe_"), ("banked_predictors_", "bp"), ("coh_wrapper_", "coh_"))


def module_tag(mid: str) -> str:
    """tile.frontend.bpd.banked_predictors_0.tage -> fe_bpd_bp0_tage (unique across the manifest; verified by names_check())."""
    t = mid.replace(".", "_")
    for a, b in ABBREV:
        t = t.replace(a, b)
    return t


def tool_name(prefix: str, rnd, mid: str) -> str:
    n = f"{prefix}_{rnd}_{module_tag(mid)}"
    if len(n) > MAX_NAME:  # defensive: keep it unique with a hash tail
        n = n[: MAX_NAME - 7] + "_" + hashlib.sha1(mid.encode()).hexdigest()[:6]
    return n


def names_check(mids) -> None:
    """Raise if two manifest ids map to the same tag or a name exceeds the cap."""
    tags = {}
    for mid in mids:
        t = module_tag(mid)
        if t in tags:
            raise ValueError(f"module tag collision: {mid} and {tags[t]} -> {t}")
        tags[t] = mid
        for p in ("ws_bash_mod", "preflight_mod"):
            n = tool_name(p, 99, mid)
            assert len(n) <= MAX_NAME, (mid, n)


if __name__ == "__main__":
    print(tool_name(sys.argv[1], sys.argv[2], sys.argv[3]))
