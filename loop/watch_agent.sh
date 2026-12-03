#!/bin/bash
# Live view of the speed-loop agent's transcript (claude CLI JSONL inside the LLM container).
#   loop/watch_agent.sh            follow the live transcript (Ctrl-C to stop)
#   loop/watch_agent.sh -n 40      print the last 40 entries, then follow
#   loop/watch_agent.sh -n 40 iter16          the whole-tree turn 16 (matches the workspace path boomcpp_speed/iter16)
#   loop/watch_agent.sh -n 40 mod_r1_tile.lsu a module-mode turn
# Finds the container whose claude process has the matching tool; falls back to the most recently modified transcript.
N=20; PAT=""
while [ $# -gt 0 ]; do case "$1" in -n) N=$2; shift 2;; *) PAT=$1; shift;; esac; done
TOOLPAT="ws_bash_speed|ws_bash_mod"; [ -n "$PAT" ] && case "$PAT" in iter*) TOOLPAT="ws_bash_speed_${PAT#iter}\b";; mod_r*) R=${PAT#mod_r}; R=${R%%_*}; MID=${PAT#mod_r*_}; TOOLPAT="$(python3 "$(dirname "$0")/names.py" ws_bash_mod "$R" "$MID")\b";; esac
C=$(for c in $(docker ps --format '{{.Names}}' | grep claude-code); do docker exec $c pgrep -af "claude --print" 2>/dev/null | grep -qE "$TOOLPAT" && echo $c && break; done)
[ -z "$C" ] && { echo "no container is running a speed-loop agent matching '${PAT:-any}' right now"; exit 1; }
# the LLM containers are shared with other campaigns: take the newest transcript that mentions the speed workspace
F=$(docker exec $C bash -lc "grep -l 'boomcpp_speed/${PAT}' \$(find ~/.claude/projects -name '*.jsonl' -mmin -600) 2>/dev/null | xargs -r stat -c '%Y %n' | sort | tail -1 | cut -d' ' -f2")
[ -z "$F" ] && F=$(docker exec $C bash -lc 'find ~/.claude/projects -name "*.jsonl" -mmin -600 -printf "%T@ %p\n" | sort | tail -1 | cut -d" " -f2')
echo "container $C"; echo "transcript $F"; echo
docker exec -i $C bash -lc "tail -n $N -f '$F'" | python3 -u "$(dirname "$0")/watch_agent_fmt.py"
