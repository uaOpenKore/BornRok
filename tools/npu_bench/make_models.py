# Static 100x100 (the client's 64-px tile + 18 px each side) fp32 model, and an INT8 QDQ copy calibrated on RO scenes.
import glob, random, sys
import numpy as np, onnx
from PIL import Image
from onnxruntime.quantization import CalibrationDataReader, QuantFormat, QuantType, quantize_static
from onnxruntime.quantization.shape_inference import quant_pre_process

S = 100
m = onnx.load("cunet_noise3_x2.onnx")
d = m.graph.input[0].type.tensor_type.shape.dim
d[2].dim_value = S; d[3].dim_value = S
o = m.graph.output[0].type.tensor_type.shape.dim
o[2].dim_value = 2 * S - 72; o[3].dim_value = 2 * S - 72
onnx.save(m, "cunet_x2_100.onnx")
quant_pre_process("cunet_x2_100.onnx", "cunet_x2_100_pre.onnx", skip_symbolic_shape=True)

tiles = []
random.seed(1)
for f in sorted(glob.glob(sys.argv[1] + "/*.jpg")):
    im = np.asarray(Image.open(f).convert("RGB"), dtype=np.float32) / 255.0
    h, w, _ = im.shape
    for _ in range(12):
        y, x = random.randrange(0, h - S), random.randrange(0, w - S)
        tiles.append(im[y:y + S, x:x + S].transpose(2, 0, 1)[None].copy())
random.shuffle(tiles)
tiles = tiles[:200]
print("calibration tiles", len(tiles))

class R(CalibrationDataReader):
    def __init__(self): self.it = iter(tiles)
    def get_next(self):
        t = next(self.it, None)
        return None if t is None else {"Input1": t}

quantize_static("cunet_x2_100_pre.onnx", "cunet_x2_100_int8.onnx", R(), quant_format=QuantFormat.QDQ,
                activation_type=QuantType.QInt8, weight_type=QuantType.QInt8, per_channel=True,
                extra_options={"ActivationSymmetric": True, "WeightSymmetric": True})
np.save("sample_tiles.npy", np.concatenate(tiles[:32]))
print("done")
