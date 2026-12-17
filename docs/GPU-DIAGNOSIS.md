# Why GPU stems were wrong, and the fix (v0.2.6)

## Symptom
On v0.2.3–v0.2.5, GPU (gentle) and GPU (fast) produced garbage stems ("funny waveforms").
v0.2.4 added a check against the CPU on one segment: the GPU was off by about 4,000,000%.
v0.2.5 tried five DirectML settings (driver kernels on/off, optimisation level 3/1/0): all wrong.

## What it was not
- **Not the PC, the PSU, the power cap or the AMD driver.** The same wrong numbers
  (27,423,320% off) appear on Microsoft's software GPU (WARP) on GitHub's Windows machines,
  which have no graphics card at all.
- **Not one broken operation.** Every distinct operation of the model (439 single-op test
  models, `tools/make_op_zoo.py`) gives correct results on DirectML when run on its own.
- **Not the model's constant sub-graphs or GroupNorm.** A constant-folded copy
  (`tools/fold_constants.py`) and a copy with InstanceNormalization rewritten as plain
  arithmetic (`tools/rewrite_for_directml.py`) are just as wrong.

## Cause
ONNX Runtime's DirectML provider compiles the whole model into a single DirectML graph
("graph fusion", `DmlGraphFusionTransformer`). That transformer **ignores the graph
optimisation level**, so v0.2.5's level 0/1 settings still used it. For HTDemucs, the fused
graph computes the wrong result on every device.

| Run on WARP (CI, ONNX Runtime 1.24.4) | Difference from CPU | Result |
|---|---|---|
| Original model, fusion on | 27,423,320% | wrong |
| Rewritten normalisation, fusion on | 27,423,318% | wrong |
| Original model, **fusion off** | **0.031%** | **correct** |
| Rewritten normalisation, fusion off | 0.031% | correct |

## Fix
`OnnxEngine::Options::disableGraphFusion` sets the session config
`ep.dml.disable_graph_fusion = 1`. The app's GPU settings ladder (TrackSession) always uses it
and keeps the per-session CPU accuracy check as a safety net. Settings tried, in order:
A = driver kernels on, full optimisation; B = driver kernels off; C = driver kernels off, basic
optimisation.

CI runs a regression check after each build: the real model on WARP, fusion off, vs CPU
(step "GPU check").

## Tools kept for future diagnosis
- `Tests/GpuDiag.cpp` → `QStemGpuDiag.exe`: `--candidate warp|gpu|cpu`, `--no-fusion`,
  `--no-metacommands`, `--opt N`, `--zoo <dir>` (single-op comparison).
- `tools/fold_constants.py`, `tools/make_op_zoo.py`, `tools/make_debug_model.py`,
  `tools/rewrite_for_directml.py`.
