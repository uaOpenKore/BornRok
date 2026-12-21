# Прототип: апскейл на NPU (21.12.2026)

Замер скорости и качества модели апскейла клиента (waifu2x cunet noise3 x2) на CPU / GPU / NPU через Windows ML.

1. `ncnn2onnx.py <param> <bin> cunet_noise3_x2.onnx` — переводит `assets/upscale/noise3_scale2.0x_model.*` в ONNX с теми же весами (сверено с ncnn: разница не больше 0.001 уровня яркости из 255).
2. `make_models.py <папка с .jpg>` — статическая модель 100x100 (тайл 64 px + 18 px поля), INT8 QDQ-копия и `sample_tiles.npy`.
3. `bench_npu.py [--images <папка>] [--n 100]` — на Windows 11: ms на тайл и PSNR относительно CPU fp32 по каждому устройству Windows ML → `bench_npu_result.txt`.

Установка на Windows (Python 3.12, чистое окружение):
`py -3.12 -m pip install "wasdk-Microsoft.Windows.AI.MachineLearning[all]" wasdk-Microsoft.Windows.ApplicationModel.DynamicDependency.Bootstrap pillow`
