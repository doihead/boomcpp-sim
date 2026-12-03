# Cluster

You only need a cluster to regenerate golden traces ([pipeline.md](pipeline.md)) or to rerun the agent loops
([loops.md](loops.md)). Building and running the shipped simulators needs nothing but a Linux host (top-level README).

## What runs where

The pipeline and the loops are [CHIA](https://github.com/ucb-bar/chia) jobs on a Ray cluster. Each role is a
container image from `ghcr.io/ucb-bar` (all public):

| Role | Ray resource | Image | Used by |
|---|---|---|---|
| head (your machine) | none | none (CHIA's conda environment) | job drivers, loop databases, speed-loop snapshots |
| LLM container | `llm` | `chia-claude-code` | one unit per concurrent Claude Code session |
| C++ worker | `cpp` (cores) | `chia-gem5` plus `ccache zstd libzstd-dev cmake ninja-build` | model builds, trace replay, timing |
| Chipyard node | `chipyard` | `chia-chisel-build` | pipeline `rtl` stage: elaborate, Verilate, build the trace simulator |
| Verilator runner | `verilator_run` | `chia-verilator-run` | pipeline `traces` stage: one golden-trace run per unit |

The C++ workers need a whole node of `cpp` units for speed-loop timing (each timing run waits for an idle node), so
set `BOOMCPP_CPP_NODE` to the `cpp` units one worker advertises (16 in the template). Module turns take
`BOOMCPP_CPP_PER_EVAL` units (default 4).

Sizes we used: 6 LLM containers with 2 sessions each, 6 `c7a.4xlarge` C++ workers (16 cores, 32 GiB, 300 GB disk
for the per-node trace cache), and a `c5.9xlarge` for Chipyard plus Verilator while generating traces. A speed loop
runs one agent at a time and needs one LLM session plus two or more C++ workers.

## Prerequisites on the head

1. **CHIA** and its conda environment: install them as described in the
   [CHIA README](https://github.com/ucb-bar/chia#readme). Use commit `c91d653` of CHIA's `main` branch (tested with
   this release) or later: the last tagged release, `v2.1.0`, predates changes to `chia/models/claude.py` that the
   loops rely on. The jobs import `chia` and ship the head's copy to every worker.
2. **Docker** on every machine, and passwordless SSH from the head to the static machines.
3. **AWS**: an S3 bucket for the golden traces, credentials on the head and in the worker containers (the usual
   `AWS_*` variables or an instance role) that can read and write it, and, for EC2 workers, an EC2 key pair whose
   private key is in your `ssh-agent`. The code assumes the bucket is in `us-east-1`; set `BOOMCPP_S3_REGION`
   otherwise.
4. A **Tailscale auth key**: CHIA's tailnet connects the containers across machines.
5. `pip install pyyaml boto3 zstandard` in CHIA's environment.

## LLM credentials

Each LLM container mounts a Claude Code configuration directory at `/home/ray/.claude`. Create one per container:
run `claude` once with `CLAUDE_CONFIG_DIR=<dir>` and log in, then point `CLAUDE_HOME_<n>` at it. Use one directory,
and ideally one account, per container, because sessions on the same account share its rate limits. The `llm`
units of a container set how many sessions it runs at once.

## Bring the cluster up

Copy `cluster/cluster.template.yaml` and replace every `<PLACEHOLDER>`: cluster name, CHIA environment name, AWS
region, EC2 key pair, and an Ubuntu 22.04 AMI id for that region. Then export `HEAD_IP`, `USER`, `TS_AUTHKEY` and the
`CLAUDE_HOME_<n>` paths. Add one `llm<n>` node type per extra login. For loop-only runs, delete the `chipyard` and
`verilator_run` node types and the `build_aws` instance. Pin images by digest (`image@sha256:...`) for reproducible
runs.

```bash
python -m chia.cli.main up -y cluster/my_cluster.yaml
python -m chia.cli.main down -y cluster/my_cluster.yaml
```

`down` expands `${...}` the same way `up` does. Export the same variables in the shell you tear down from: with one
unset, `down` targets the literal placeholder, leaves the containers running and still exits 0.

## Submitting jobs

The jobs reach the cluster through two addresses:

```bash
export RAY_ADDRESS=<head>:6379                 # the GCS, as the job sees it
export RAY_DASHBOARD=http://<head>:8265        # where `ray job submit` goes
export BOOMCPP_TRACE_BUCKET=<your bucket>
export BOOMCPP_CHIPYARD=<a Chipyard checkout on the head>   # see pipeline.md
```

`python3 loop/submit.py ...` starts the loops ([loops.md](loops.md)); [pipeline.md](pipeline.md) has the pipeline's
submit line. Follow a job with `ray job logs -f --address $RAY_DASHBOARD <job id>`.
