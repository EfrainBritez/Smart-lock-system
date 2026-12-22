# C1 purpose

C1, PC only: export the model, quantize it to int8, run it through Vela and evaluate it in Python. It needs no hardware and already tells us whether the model is viable.

# C1: embedding model for the Grove Vision AI V2 (PC only)

Pipeline: ONNX float32 -> TFLite int8 -> Vela (Ethos-U55 NPU) -> evaluation.

    pip install -r requirements_c1.txt        # recommended: Linux / WSL2, fresh venv

    python 01_get_model.py                    # copies MobileFaceNet (buffalo_s) to models/
    python 02_prepare_data.py --lfw           # or: --images dataset/  (dataset/<person>/*.jpg)
    python 03_quantize.py                     # work/tflite/*_full_integer_quant.tflite
    python 04_vela.py                         # work/vela/*_vela.tflite + summary
    python 05_evaluate.py                     # float32 vs int8

License: the InsightFace models are for non-commercial research only,
and the derived .onnx/.tflite files inherit that restriction (that is why models/ and work/
are in .gitignore).
