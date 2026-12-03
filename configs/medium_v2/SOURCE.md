# medium_v2: MediumBoomV3, re-derived from the fastest MegaBOOM tree

The configuration of `simulators/mediumboom`. Its manifest, specs and RTL are MediumBoomV3's (`configs/medium`); the
loops that built it were seeded from the Mega speed entry of iteration 78 (`simulators/megaboom`) and converted module by
module (`python3 loop/submit.py convert medium_v2 mega`), then sped up by the speed loop. `rtl` links to
`../medium/rtl`, where the pipeline puts the Medium Verilog. Its golden traces are the Medium ones: run the loops with
`BOOMCPP_TRACE_PREFIX=boomcpp-traces/v2/medium`.
