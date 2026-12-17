"""Rewrite operations that DirectML gets wrong into equivalent plain arithmetic.

Usage: python rewrite_for_directml.py in.onnx out.onnx [--ops InstanceNormalization,...]

InstanceNormalization(x, scale, bias) over a huge spatial size is replaced with
  mean = ReduceMean(x, axes=2..)        var = ReduceMean((x-mean)^2, axes=2..)
  y    = (x-mean) / sqrt(var + eps) * scale + bias
which is mathematically identical (same epsilon, same biased variance).
"""
import sys
import numpy as np
import onnx
from onnx import helper, numpy_helper, TensorProto, shape_inference


def rewrite_instance_norm(model):
    g = model.graph
    inferred = shape_inference.infer_shapes(model, data_prop=True)
    ranks = {}
    for vi in list(inferred.graph.value_info) + list(inferred.graph.input):
        ranks[vi.name] = len(vi.type.tensor_type.shape.dim)
    inits = {i.name: i for i in g.initializer}
    new_nodes, count = [], 0
    for n in g.node:
        if n.op_type != "InstanceNormalization":
            new_nodes.append(n)
            continue
        x, scale, bias = n.input
        rank = ranks.get(x)
        if rank is None:
            raise SystemExit(f"unknown rank for {x}")
        eps = next((a.f for a in n.attribute if a.name == "epsilon"), 1e-5)
        p = f"{n.name or 'in'}_dml{count}"
        count += 1
        axes = list(range(2, rank))
        # scale/bias have shape [C]; reshape to [C,1,...] for broadcasting over [N,C,...]
        cshape = numpy_helper.from_array(np.array([-1] + [1] * (rank - 2), dtype=np.int64), p + "_cshape")
        epsT = numpy_helper.from_array(np.array(eps, dtype=np.float32), p + "_eps")
        g.initializer.extend([cshape, epsT])
        new_nodes += [
            helper.make_node("ReduceMean", [x], [p + "_mean"], axes=axes, keepdims=1),
            helper.make_node("Sub", [x, p + "_mean"], [p + "_c"]),
            helper.make_node("Mul", [p + "_c", p + "_c"], [p + "_sq"]),
            helper.make_node("ReduceMean", [p + "_sq"], [p + "_var"], axes=axes, keepdims=1),
            helper.make_node("Add", [p + "_var", p + "_eps"], [p + "_ve"]),
            helper.make_node("Sqrt", [p + "_ve"], [p + "_sd"]),
            helper.make_node("Div", [p + "_c", p + "_sd"], [p + "_n"]),
            helper.make_node("Reshape", [scale, p + "_cshape"], [p + "_s"]),
            helper.make_node("Reshape", [bias, p + "_cshape"], [p + "_b"]),
            helper.make_node("Mul", [p + "_n", p + "_s"], [p + "_ns"]),
            helper.make_node("Add", [p + "_ns", p + "_b"], [n.output[0]]),
        ]
    del g.node[:]
    g.node.extend(new_nodes)
    return count


def main():
    src, dst = sys.argv[1], sys.argv[2]
    ops = "InstanceNormalization"
    if "--ops" in sys.argv:
        ops = sys.argv[sys.argv.index("--ops") + 1]
    model = onnx.load(src)
    done = {}
    for op in ops.split(","):
        if op == "InstanceNormalization":
            done[op] = rewrite_instance_norm(model)
        elif op:
            raise SystemExit(f"no rewrite for {op}")
    onnx.checker.check_model(model)
    onnx.save(model, dst)
    print("rewrote", done, "->", dst)


if __name__ == "__main__":
    main()
