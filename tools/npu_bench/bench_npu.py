# BornRok upscale on NPU -- prototype benchmark (Windows 11).
# Runs the client's own waifu2x cunet (noise3, x2; converted from the client's ncnn files, same weights) on 64-px tiles
# (100x100 in, 128x128 out, as the client cuts them) through every device Windows ML offers: CPU, GPU, NPU --
# fp32 and INT8 -- and writes speed + picture difference to bench_npu_result.txt and compare_*.png.
#
#   py -3.12 -m pip install "wasdk-Microsoft.Windows.AI.MachineLearning[all]" wasdk-Microsoft.Windows.ApplicationModel.DynamicDependency.Bootstrap pillow
#   py -3.12 bench_npu.py                 (built-in sample tiles)
#   py -3.12 bench_npu.py --images D:\shots   (tiles cut from your own screenshots / textures: png jpg bmp)
import argparse
import glob
import os
import random
import sys
import time
import traceback
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
LOG = []


def out(*a):
    s = " ".join(str(x) for x in a)
    print(s)
    LOG.append(s)


def winml_register():
    # As Microsoft's Windows ML Python tutorial: the App SDK bootstrap, then each provider's library into ORT
    try:
        from importlib import metadata
        p = Path(str(metadata.distribution("winrt-runtime").locate_file(""))) / "winrt" / "msvcp140.dll"
        if p.exists():
            p.unlink()
    except Exception:
        pass
    import onnxruntime as ort
    from winui3.microsoft.windows.applicationmodel.dynamicdependency.bootstrap import InitializeOptions, initialize
    import winui3.microsoft.windows.ai.machinelearning as winml
    h = initialize(options=InitializeOptions.ON_NO_MATCH_SHOW_UI)
    h.__enter__()
    catalog = winml.ExecutionProviderCatalog.get_default()
    provs = catalog.find_all_providers()
    out(f"  catalog offers {len(provs)} provider(s)")
    for prov in provs:
        try:
            st = getattr(prov, "ready_state", "?")
            out(f"  catalog: {prov.name} ready_state={st}")
        except Exception:
            pass
        try:
            prov.ensure_ready_async().get()
            if prov.library_path:
                ort.register_execution_provider_library(prov.name, prov.library_path)
                out(f"  provider registered: {prov.name}")
        except Exception as e:
            out(f"  provider {prov.name} failed: {e}")
    return h


def load_tiles(folder, n):
    S = 100
    tiles = []
    if folder:
        from PIL import Image
        files = []
        for ext in ("png", "jpg", "jpeg", "bmp", "webp"):
            files += glob.glob(os.path.join(folder, "**", "*." + ext), recursive=True)
        random.seed(1)
        random.shuffle(files)
        for f in files:
            try:
                im = np.asarray(Image.open(f).convert("RGB"), dtype=np.float32) / 255.0
            except Exception:
                continue
            h, w, _ = im.shape
            if h < S or w < S:
                continue
            for _ in range(4):
                y, x = random.randrange(0, h - S + 1), random.randrange(0, w - S + 1)
                tiles.append(im[y:y + S, x:x + S].transpose(2, 0, 1)[None].copy())
            if len(tiles) >= n:
                break
    if not tiles:
        t = np.load(HERE / "sample_tiles.npy")
        tiles = [t[i:i + 1] for i in range(len(t))]
    while len(tiles) < n:
        tiles += tiles
    return tiles[:n]


def psnr(a, b):
    mse = float(((np.clip(a, 0, 1) - np.clip(b, 0, 1)) ** 2).mean())
    return 99.0 if mse <= 1e-12 else 10 * np.log10(1.0 / mse)


def save_png(name, arr):
    try:
        from PIL import Image
        img = (np.clip(arr[0].transpose(1, 2, 0), 0, 1) * 255 + 0.5).astype(np.uint8)
        Image.fromarray(img).resize((img.shape[1] * 3, img.shape[0] * 3), Image.NEAREST).save(HERE / name)
    except Exception as e:
        out(f"  (png {name}: {e})")


def run(label, sess, tiles, ref):
    name = sess.get_inputs()[0].name
    for t in tiles[:3]:  # warm-up (first runs compile / upload)
        sess.run(None, {name: t})
    outs, t0 = [], time.perf_counter()
    for t in tiles:
        outs.append(sess.run(None, {name: t})[0])
    ms = (time.perf_counter() - t0) * 1000.0 / len(tiles)
    q = [psnr(o, r) for o, r in zip(outs, ref)] if ref else [99.0]
    out(f"  {label:<28} {ms:7.1f} ms/tile   picture vs CPU fp32: PSNR min {min(q):.1f} dB, mean {np.mean(q):.1f} dB")
    save_png("compare_" + label.replace(" ", "_").replace("/", "-") + ".png", outs[0])
    return outs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--images", default="")
    ap.add_argument("--n", type=int, default=100)
    a = ap.parse_args()
    out(f"python {sys.version.split()[0]}, {sys.platform}")
    import onnxruntime as ort
    out(f"onnxruntime {ort.__version__}")
    try:
        handle = winml_register()  # noqa: F841 (kept alive)
    except Exception:
        out("Windows ML init failed:\n" + traceback.format_exc())
    devs = []
    try:
        devs = ort.get_ep_devices()
        for d in devs:
            out(f"  device: ep={d.ep_name} type={d.device.type} vendor={d.device.vendor} id={d.device.device_id}")
    except Exception as e:
        out(f"get_ep_devices failed: {e}")
    tiles = load_tiles(a.images, a.n)
    out(f"{len(tiles)} tiles of 100x100 -> 128x128 ({'from ' + a.images if a.images else 'built-in sample'})")
    fp32, int8 = str(HERE / "cunet_x2_100.onnx"), str(HERE / "cunet_x2_100_int8.onnx")

    ref = run("CPU fp32", ort.InferenceSession(fp32, providers=["CPUExecutionProvider"]), tiles, None)
    run("CPU int8", ort.InferenceSession(int8, providers=["CPUExecutionProvider"]), tiles, ref)

    def by_type(kind):
        return [d for d in devs if str(d.device.type).upper().endswith(kind) and d.ep_name != "CPUExecutionProvider"]

    for kind in ("GPU", "NPU"):
        for d in by_type(kind):
            for model, mname in ((fp32, "fp32"), (int8, "int8")):
                label = f"{kind} {d.ep_name.replace('ExecutionProvider', '')} {mname}"
                try:
                    so = ort.SessionOptions()
                    so.add_provider_for_devices([d], {})
                    sess = ort.InferenceSession(model, sess_options=so)
                    run(label, sess, tiles, ref)
                except Exception as e:
                    out(f"  {label:<28} FAILED: {str(e).splitlines()[0][:200]}")
    if not by_type("NPU"):
        out("  no NPU device offered by Windows ML (driver / Windows 11 24H2+ / Adrenalin 25.6.3+ needed)")
    (HERE / "bench_npu_result.txt").write_text("\n".join(LOG), encoding="utf-8")
    out(f"\nwritten {HERE / 'bench_npu_result.txt'}")


if __name__ == "__main__":
    main()
