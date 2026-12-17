"""Cuts a model into single-node test models, one per distinct (op, attributes,
shapes) combination, to find which operation a backend computes wrongly.

Float inputs (including weights) become graph inputs, so each test model is
tiny and the tester feeds the same deterministic random data to the CPU and
to the device under test. Integer inputs (shapes, indices, pads) stay as the
model's real constants.

    python tools/make_op_zoo.py model.onnx zoo_dir
    -> zoo_dir/0001_Conv.onnx ..., zoo_dir/list.txt (file, op, node, shapes)
"""
import os, sys
import onnx
from onnx import shape_inference, helper, TensorProto

src, out_dir = sys.argv[1], sys.argv[2]
os.makedirs(out_dir, exist_ok=True)

model = onnx.load(src)
inferred = shape_inference.infer_shapes(model, data_prop=True)
info = {vi.name: vi for vi in list(inferred.graph.value_info) + list(inferred.graph.input) + list(inferred.graph.output)}
inits = {i.name: i for i in model.graph.initializer}

def shape_of(name):
    if name in inits:
        return list(inits[name].dims)
    vi = info.get(name)
    if vi is None or not vi.type.tensor_type.HasField('shape'):
        return None
    dims = vi.type.tensor_type.shape.dim
    if not all(d.HasField('dim_value') for d in dims):
        return None
    return [d.dim_value for d in dims]

def elem_of(name):
    if name in inits:
        return inits[name].data_type
    vi = info.get(name)
    return vi.type.tensor_type.elem_type if vi is not None else 0

seen = set()
lines = []
count = 0
skipped = 0
for node in model.graph.node:
    graph_inputs, graph_inits, sig_inputs = [], [], []
    ok = True
    for x in node.input:
        if not x:
            sig_inputs.append('-')
            continue
        elem, shape = elem_of(x), shape_of(x)
        if elem == TensorProto.FLOAT and shape is not None:
            if all(g.name != x for g in graph_inputs):   # same tensor used twice (x * x)
                graph_inputs.append(helper.make_tensor_value_info(x, TensorProto.FLOAT, shape))
            sig_inputs.append(f"f{shape}")
        elif x in inits:
            if all(g.name != x for g in graph_inits):
                graph_inits.append(inits[x])
            t = inits[x]
            small = onnx.numpy_helper.to_array(t).tolist() if len(t.dims) <= 1 and (not t.dims or t.dims[0] <= 16) else list(t.dims)
            sig_inputs.append(f"c{small}")
        else:
            ok = False
            break
    outputs = []
    for y in node.output:
        if not y:
            continue
        if elem_of(y) != TensorProto.FLOAT:
            ok = False
            break
        outputs.append(helper.make_tensor_value_info(y, TensorProto.FLOAT, shape_of(y)))
    if not ok or not outputs or not graph_inputs:
        skipped += 1
        continue

    attrs = sorted(str(helper.get_attribute_value(a)) + a.name for a in node.attribute)
    signature = (node.op_type, node.domain, tuple(attrs), tuple(sig_inputs))
    if signature in seen:
        continue
    seen.add(signature)

    count += 1
    single = helper.make_node(node.op_type, list(node.input), list(node.output), name=node.name, domain=node.domain)
    single.attribute.extend(node.attribute)
    graph = helper.make_graph([single], f"zoo_{count}", graph_inputs, outputs, initializer=graph_inits)
    m = helper.make_model(graph, opset_imports=model.opset_import, producer_name="qstem-op-zoo")
    m.ir_version = model.ir_version
    name = f"{count:04d}_{node.op_type}.onnx"
    onnx.save(m, os.path.join(out_dir, name))
    lines.append(f"{name}\t{node.op_type}\t{node.name}\t{' '.join(sig_inputs)}")

with open(os.path.join(out_dir, 'list.txt'), 'w') as f:
    f.write('\n'.join(lines) + '\n')
print(f"{count} distinct single-op models ({skipped} nodes skipped: non-float or unknown shapes)")
