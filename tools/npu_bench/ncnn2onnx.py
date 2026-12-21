# Convert the client's waifu2x cunet ncnn model (assets/upscale/*.param/.bin) to ONNX with the same weights,
# so the NPU prototype runs exactly the model the client uses. Handles only the layers this model has.
import struct
import sys

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper


def parse_param(path):
    lines = open(path).read().split("\n")
    assert lines[0].strip() == "7767517"
    layers = []
    for ln in lines[2:]:
        t = ln.split()
        if not t:
            continue
        typ, name, nin, nout = t[0], t[1], int(t[2]), int(t[3])
        ins = t[4:4 + nin]
        outs = t[4 + nin:4 + nin + nout]
        params = {}
        for kv in t[4 + nin + nout:]:
            k, v = kv.split("=", 1)
            k = int(k)
            if k <= -23300:  # array param: -23300-id = count,values...
                vals = v.split(",")
                params[-k - 23300] = [float(x) for x in vals[1:]]
            else:
                params[k] = float(v) if "." in v or "e" in v else int(v)
        layers.append((typ, name, ins, outs, params))
    return layers


class Bin:
    def __init__(self, path):
        self.b = open(path, "rb").read()
        self.o = 0

    def raw(self, n):
        a = np.frombuffer(self.b, dtype="<f4", count=n, offset=self.o).copy()
        self.o += 4 * n
        return a

    def flagged(self, n):  # ncnn ModelBin type 0: a 4-byte tag then the data
        tag = struct.unpack_from("<I", self.b, self.o)[0]
        self.o += 4
        if tag == 0:
            return self.raw(n)
        if tag == 0x01306B47:  # fp16
            a = np.frombuffer(self.b, dtype="<f2", count=n, offset=self.o).astype(np.float32)
            self.o += 2 * n
            self.o = (self.o + 3) & ~3
            return a
        raise SystemExit(f"unsupported weight tag {tag:#x}")


def main(param, binp, out):
    layers = parse_param(param)
    wb = Bin(binp)
    nodes, inits = [], []
    alias = {}  # Split outputs -> their input

    def src(n):
        while n in alias:
            n = alias[n]
        return n

    def init(name, arr):
        inits.append(numpy_helper.from_array(arr.astype(np.float32), name))
        return name

    chans = {}
    input_name = None
    for typ, name, ins, outs, p in layers:
        ins = [src(i) for i in ins]
        if typ == "Input":
            input_name = outs[0]
            chans[outs[0]] = p.get(2, 3)
        elif typ == "Split":
            for o in outs:
                alias[o] = ins[0]
        elif typ in ("Convolution", "Deconvolution"):
            cout, k, stride, pad = p[0], p[1], p.get(3, 1), p.get(4, 0)
            wsize = p[6]
            cin = wsize // (cout * k * k)
            w = wb.flagged(wsize)
            b = wb.raw(cout) if p.get(5, 0) else np.zeros(cout, np.float32)
            pre = outs[0] + "_pre" if p.get(9, 0) else outs[0]
            if typ == "Convolution":
                W = w.reshape(cout, cin, k, k)
                nodes.append(helper.make_node("Conv", [ins[0], init(name + "_w", W), init(name + "_b", b)], [pre],
                                              kernel_shape=[k, k], strides=[stride, stride], pads=[pad] * 4))
            else:
                W = w.reshape(cout, cin, k, k).transpose(1, 0, 2, 3)  # ncnn [out][in] -> ONNX ConvTranspose [in][out]
                nodes.append(helper.make_node("ConvTranspose", [ins[0], init(name + "_w", W), init(name + "_b", b)],
                                              [pre], kernel_shape=[k, k], strides=[stride, stride], pads=[pad] * 4))
            act = p.get(9, 0)
            if act == 2:
                nodes.append(helper.make_node("LeakyRelu", [pre], [outs[0]], alpha=p.get(10, [0.0])[0]))
            elif act == 1:
                nodes.append(helper.make_node("Relu", [pre], [outs[0]]))
            elif act:
                raise SystemExit(f"activation {act} in {name}")
            chans[outs[0]] = cout
        elif typ == "Pooling":
            assert p.get(0) == 1 and p.get(4) == 1, name  # global average
            nodes.append(helper.make_node("GlobalAveragePool", [ins[0]], [outs[0]]))
        elif typ == "InnerProduct":
            # on a 1x1 pooled map: a 1x1 convolution keeps the N,C,1,1 shape for the Scale below
            cout, wsize = p[0], p[2]
            cin = wsize // cout
            w = wb.flagged(wsize).reshape(cout, cin, 1, 1)
            b = wb.raw(cout) if p.get(1, 0) else np.zeros(cout, np.float32)
            pre = outs[0] + "_pre"
            nodes.append(helper.make_node("Conv", [ins[0], init(name + "_w", w), init(name + "_b", b)], [pre],
                                          kernel_shape=[1, 1]))
            act = p.get(9, 0)
            op = {1: "Relu", 4: "Sigmoid"}.get(act)
            if not op:
                raise SystemExit(f"activation {act} in {name}")
            nodes.append(helper.make_node(op, [pre], [outs[0]]))
        elif typ == "Scale":
            assert p.get(0) == -233, name
            nodes.append(helper.make_node("Mul", [ins[0], ins[1]], [outs[0]]))
        elif typ == "Crop":
            # blob 0 cut to blob 1's size, from (woffset 0=, hoffset 1=)
            wo, ho = p.get(0, 0), p.get(1, 0)
            shp = outs[0] + "_refshape"
            nodes.append(helper.make_node("Shape", [ins[1]], [shp]))
            hw = outs[0] + "_hw"
            nodes.append(helper.make_node("Slice", [shp, numpy_name(inits, name + "_i2", [2]),
                                                    numpy_name(inits, name + "_i4", [4])], [hw]))
            start = numpy_name(inits, name + "_start", [ho, wo])
            end = outs[0] + "_end"
            nodes.append(helper.make_node("Add", [hw, start], [end]))
            nodes.append(helper.make_node("Slice", [ins[0], start, end, numpy_name(inits, name + "_axes", [2, 3])],
                                          [outs[0]]))
        elif typ == "Eltwise":
            assert p.get(0, 1) == 1, name  # sum
            nodes.append(helper.make_node("Add", ins, [outs[0]]))
        else:
            raise SystemExit(f"layer {typ} not handled")
    last = src(layers[-1][3][0])
    assert wb.o == len(wb.b), f"weights left: {len(wb.b) - wb.o} bytes"
    graph = helper.make_graph(
        nodes, "waifu2x_cunet",
        [helper.make_tensor_value_info(input_name, TensorProto.FLOAT, [1, 3, "h", "w"])],
        [helper.make_tensor_value_info(last, TensorProto.FLOAT, [1, 3, "oh", "ow"])], inits)
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 17)])
    model.ir_version = 8
    onnx.checker.check_model(model)
    onnx.save(model, out)
    print(f"wrote {out}: {len(nodes)} nodes, input '{input_name}', output '{last}'")


def numpy_name(inits, name, vals):
    if not any(i.name == name for i in inits):
        inits.append(numpy_helper.from_array(np.array(vals, np.int64), name))
    return name


if __name__ == "__main__":
    main(*sys.argv[1:4])
