"""Makes a debug copy of htdemucs.onnx where every intermediate float tensor is
also a graph output, plus a list of those tensors in execution order.

Used by the GPU diagnosis on CI (QStemGpuDiag): it fetches one intermediate at a
time from the CPU and from DirectML and bisects to the first node whose result
differs. Not shipped in the installer.

    python tools/make_debug_model.py model/htdemucs.onnx model/htdemucs_debug.onnx model/htdemucs_debug.txt
"""
import sys
import onnx
from onnx import shape_inference, TensorProto

src, dst, listing = sys.argv[1], sys.argv[2], sys.argv[3]

model = onnx.load(src)
model = shape_inference.infer_shapes(model)

known = {vi.name: vi for vi in list(model.graph.value_info) + list(model.graph.output)}
existing_outputs = {o.name for o in model.graph.output}
initializers = {i.name for i in model.graph.initializer}

lines = []
for index, node in enumerate(model.graph.node):
    for out in node.output:
        if not out or out in initializers:
            continue
        vi = known.get(out)
        elem = vi.type.tensor_type.elem_type if vi is not None else 0
        if elem != TensorProto.FLOAT:
            continue   # shapes, indices, bools: not what goes wrong numerically
        if node.op_type in ('Shape', 'Constant', 'ConstantOfShape'):
            continue
        if out not in existing_outputs:
            model.graph.output.append(vi)
            existing_outputs.add(out)
        lines.append(f"{out}\t{node.op_type}\t{node.name}\t{index}")

onnx.save(model, dst)
with open(listing, 'w') as f:
    f.write('\n'.join(lines) + '\n')
print(f"{len(lines)} intermediate tensors listed; nodes: {len(model.graph.node)}")
