"""Pre-computes every part of the model that doesn't depend on the audio.

HTDemucs builds its transformer's positional embeddings (sin/cos tables) inside
the graph on every run, with Shape/Range/Sin/Cos/Tile/ScatterND chains. Q Stem
always feeds fixed-size segments, so those tables (and every shape) are
constants: this script evaluates them once with ONNX Runtime (CPU) and stores
them as initializers, removing those nodes. Same results, a smaller and simpler
graph for the GPU, and no ScatterND (an op some DirectML setups get wrong).

    python tools/fold_constants.py in.onnx out.onnx
"""
import sys
import numpy as np
import onnx
from onnx import numpy_helper, shape_inference
import onnxruntime as ort


def replace_static_shapes(model):
    """Shape nodes whose input shape is fully known -> initializers."""
    graph = model.graph
    inferred = shape_inference.infer_shapes(model, data_prop=True)
    shape_of = {}
    for vi in list(inferred.graph.value_info) + list(inferred.graph.input) + list(inferred.graph.output):
        tt = vi.type.tensor_type
        if tt.HasField('shape') and all(d.HasField('dim_value') for d in tt.shape.dim):
            shape_of[vi.name] = [d.dim_value for d in tt.shape.dim]
    for init in graph.initializer:
        shape_of[init.name] = list(init.dims)

    replaced, kept = 0, []
    for node in graph.node:
        if node.op_type == 'Shape' and node.input[0] in shape_of:
            full = shape_of[node.input[0]]
            start, end = 0, len(full)
            for attr in node.attribute:
                if attr.name == 'start': start = attr.i
                if attr.name == 'end': end = attr.i
            graph.initializer.append(numpy_helper.from_array(np.array(full[slice(start, end)], dtype=np.int64), node.output[0]))
            replaced += 1
        else:
            kept.append(node)
    del graph.node[:]
    graph.node.extend(kept)
    return replaced


def fold(model):
    """Evaluates nodes whose inputs are all constants; returns nodes removed."""
    graph = model.graph
    constant_tensors = {i.name for i in graph.initializer}
    constant_nodes = []
    for node in graph.node:   # topological order
        if all((not x) or x in constant_tensors for x in node.input):
            constant_nodes.append(node)
            constant_tensors.update(o for o in node.output if o)
    if not constant_nodes:
        return 0

    ids = {id(n) for n in constant_nodes}
    produced = {o for n in constant_nodes for o in n.output if o}
    graph_outputs = {o.name for o in graph.output}
    frontier = []
    for node in graph.node:
        if id(node) in ids:
            continue
        for x in node.input:
            if x in produced and x not in frontier:
                frontier.append(x)
    frontier += [o for o in graph_outputs if o in produced and o not in frontier]

    if frontier:
        probe = onnx.ModelProto()
        probe.CopyFrom(model)
        inferred = shape_inference.infer_shapes(probe)
        known = {vi.name: vi for vi in list(inferred.graph.value_info) + list(inferred.graph.output)}
        del probe.graph.output[:]
        for name in frontier:
            probe.graph.output.append(known.get(name) or onnx.helper.make_empty_tensor_value_info(name))
        so = ort.SessionOptions()
        so.graph_optimization_level = ort.GraphOptimizationLevel.ORT_DISABLE_ALL
        session = ort.InferenceSession(probe.SerializeToString(), so, providers=['CPUExecutionProvider'])
        feeds = {}
        for inp in session.get_inputs():
            feeds[inp.name] = np.zeros([d if isinstance(d, int) else 1 for d in inp.shape], dtype=np.float32)
        values = session.run(frontier, feeds)
        existing = {i.name for i in graph.initializer}
        for name, value in zip(frontier, values):
            if name not in existing:
                graph.initializer.append(numpy_helper.from_array(np.asarray(value), name))

    kept = [n for n in graph.node if id(n) not in ids]
    del graph.node[:]
    graph.node.extend(kept)
    return len(constant_nodes)


def prune_initializers(model):
    graph = model.graph
    used = {x for n in graph.node for x in n.input} | {o.name for o in graph.output}
    keep = [i for i in graph.initializer if i.name in used]
    del graph.initializer[:]
    graph.initializer.extend(keep)
    del graph.value_info[:]


if __name__ == '__main__':
    src, dst = sys.argv[1], sys.argv[2]
    model = onnx.load(src)
    start_nodes = len(model.graph.node)
    for round_ in range(40):
        shapes = replace_static_shapes(model)
        folded = fold(model)
        prune_initializers(model)
        print(f"round {round_ + 1}: {shapes} shapes fixed, {folded} constant nodes folded, {len(model.graph.node)} nodes left")
        if shapes == 0 and folded == 0:
            break
    onnx.checker.check_model(model)
    onnx.save(model, dst)
    print(f"saved {dst}: {start_nodes} -> {len(model.graph.node)} nodes; ops: {sorted({n.op_type for n in model.graph.node})}")
