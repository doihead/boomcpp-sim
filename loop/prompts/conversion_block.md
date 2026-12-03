## This is a CONVERSION turn: {donor_config} -> {config}
You start from the frozen, cycle-exact model of the SAME Chisel module class ({base_class}) in the
{donor_config} configuration: `{donor_id}` ({donor_module}). It is already in `modules/{module_id}/`.
The Chisel source is identical; only the parameters differ, so most of the model carries over. Your job is
to make it exact for the {config} instance `{module_id}` ({module}).

What changed between the two configurations (BOOM size parameters, the rest follows the Chisel):
```
{param_table}
```
Port differences for this module ({donor_module} -> {module}):
```
{port_diff}
```
Rules for the conversion:
- Keep every configuration constant in ONE place in the model (a `params.hh` next to model.hh, or one
  constexpr block at the top of model.hh), named after the Chisel parameter it comes from, and derive the
  index widths, lane counts and table sizes from those constants the way the Chisel does. A later
  conversion to another configuration should be mostly an edit of that block.
- Lanes (`io_..._0_*`, `io_..._1_*`, ...) become loops over the lane count; do not copy-paste per lane.
- Do not special-case the configuration by name anywhere.
- The generated Verilog for THIS configuration (`rtl/verilog/{module}.sv`) is the ground truth for widths,
  encodings and reset values; where the donor hard-coded a {donor_config} value, look up the {config} value there.
- The donor configuration's Verilog of the same module is at `rtl/verilog_{donor_config}/{donor_module}.sv`: diff the two
  Verilogs to see exactly which widths, lane counts and encodings changed.
- Run `./eval-local.sh` first: a donor that already matches needs no edits beyond the params block.
