# C3a: face embedding computed inside the Grove Vision AI V2

The `tflm_fd_fm` firmware already detects faces. This patch adds a fourth model,
the int8 MobileFaceNet compiled with Vela, which runs on the NPU and returns an
int8 vector of 512 values per face.

    Y plane (gray 320x240) -> SQUARE crop around the detector box (1.25x)
    -> 112x112 -> Y replicated to 3 channels -> NPU -> int8[512] vector -> JSON "embedding"

No landmark alignment: this is the baseline. C3b measures how much that costs.
**Update (15 Dec):** alignment and smaller events are in patches C3c and C3d (sections 8 and 9 at the end).
The face mesh and the iris keep running as before (so the JSON keeps its shape).

## What is verified and what is not

- Verified: the patch applies on commit `d3265e20...`, the firmware builds and links,
  the image is 393 KB (limit 1 MB) and the model in flash ends up at 0x400000-0x718280.
  The Python tool was tested with synthetic events.
- NOT verified (the module was not available at that time): that the model runs on the NPU, that the firmware's crop and
  downscale match the Python replica, the real time per face
  (Vela estimates ~177 ms) and that the SRAM is enough (my estimate leaves ~360 KiB free).

## Steps

### 1. Rebuild the model with the official Vela configuration (C1 folder, Windows or WSL)

    python 04_vela.py

It uses the new `vela_config.ini` (the official one from Seeed). The result is
`work/vela/embedding_fp32_full_integer_quant_vela.tflite` (~3.24 MB).

### 2. Apply the patch and build (WSL)

    python3 apply_c3a.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2
    ./build_fd_fm.sh

If the patch says an anchor appears 0 times, your SDK is not the tested commit: report it.
To undo it: `python3 apply_c3a.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2 --revert`.

### 3. Bring the firmware and the model to Windows

The model must be named with its flash address so that `flash_fd_fm.py` detects it:

    S=~/Seeed_Grove_Vision_AI_Module_V2
    D=/mnt/c/himax/Seeed_Grove_Vision_AI_Module_V2
    cp $S/we2_image_gen_local/output_case1_sec_wlcsp/output.img $D/we2_image_gen_local/output_case1_sec_wlcsp/
    cp "/mnt/c/Users/Efrain/Documents/Casptone/Wio terminal/C1_/work/vela/embedding_fp32_full_integer_quant_vela.tflite" \
       $D/model_zoo/tflm_fd_fm/3_embedding_0x400000.tflite

(Adjust the model path to wherever your C1 folder is.)

### 4. Flash (Windows)

    python flash_fd_fm.py COM7 --sdk C:\himax\Seeed_Grove_Vision_AI_Module_V2 --dry-run

It must list **4** models (the usual 3 + `3_embedding_0x400000.tflite`). Then run it
without `--dry-run`. The transfer takes longer than before because the model is 3.2 MB.
Press RESET when it finishes.

### 5. Check the boot (PuTTY, 921600 baud, BEFORE pressing RESET)

Look for a line that starts with `EMB:`. The messages below are printed by the firmware, in Spanish:

| Line | Meaning |
|---|---|
| `EMB: modelo listo (in scale=7843 e-6, zp=-1 \| out scale=... e-6, zp=...)` | All good ("model ready"). |
| `EMB: no hay modelo TFLite en 0x400000; embeddings desactivados` | The model was not flashed ("no TFLite model at 0x400000; embeddings disabled"): check step 4. The rest of the firmware works. |
| `EMB: AllocateTensors fallo (arena insuficiente?)` | AllocateTensors failed (arena too small?). Report the full message. |
| `EMB: tipo o tamano de tensores inesperado (...)` | The model is not the expected one (112x112x3 -> 512 int8). |
| Prints nothing or restarts in a loop | Report what you see; restore with `--restore`. |

### 6. Validate the vectors (close PuTTY first)

    python device_embeddings.py watch COM7 --onnx C:\path\C1_\models\embedding_fp32.onnx

Put a face 40-60 cm from the camera. Each line compares the module's vector with the one Python
computes (float32) on the SAME crop. Expected: a high cosine (~0.9 or more). Below
~0.8 means a problem (channel order, quantization, crop...). At the end it shows the mean
embedding tick in CPU cycles.

### 7. C3b: real accuracy (same person vs different person)

    python device_embeddings.py collect COM7 Ana --count 30
    python device_embeddings.py collect COM7 Luis --count 30
    python device_embeddings.py evaluate

Vary the angle and the distance while capturing. Compare with `05_evaluate.py` from stage A.

## 8. C3c: face aligned with the face mesh (`Apply_c3c.py`)

It aligns the face using 5 face-mesh points (eyes, nose, mouth) before the embedding. In Python (float32, 4 people) it raised
TPR@FAR=1 % from 0.23 to 0.76. It requires C3a v2 to be applied already. It only touches `cvapp_fd_fm.cpp`.

    # WSL
    cp "/mnt/c/Users/Efrain/Documents/Casptone/Wio terminal/C3_/Apply_c3c.py" ~/
    python3 ~/Apply_c3c.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2
    cd "/mnt/c/Users/Efrain/Documents/Casptone/Wio terminal/C2_" && ./build_fd_fm.sh
    # copy output.img to C:\himax\...\we2_image_gen_local\output_case1_sec_wlcsp\ (as in step 3)

    # Windows
    python flash_fd_fm.py COM7 --sdk C:\himax\Seeed_Grove_Vision_AI_Module_V2 --firmware-only

Expected boot line: `EMB: modelo listo C3c (...)`. To undo: `--revert` and rebuild.
If the embedding almost always comes out with `valid=0`: mesh score < 0.35, eye distance outside 18–150 px, or an exactly square box.
On its own, this version restarted through the watchdog every 3 to 21 events (see C3d).

## 9. C3d: events without the 468 mesh points (`Apply_c3d.py`)

It removes the 468 points from the event (and the struct that builds them). Result: events of 3–7 KB instead of 13–16 KB and
**no restarts in a 7 min 25 s test** (2118 events, 557 with a valid embedding). It requires C3c to be applied.

    python3 ~/Apply_c3d.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2     # then build, copy and --firmware-only as above

Expected boot line: `EMB: modelo listo C3d (...)`. Undo: `--revert`. Switch `EMB_SEND_MESH` (0 by default) to send the points again.
With C3d, `collect` no longer stores points (they are not needed); `Device_embeddings.py realign` is only useful with data collected before.

### What is missing

- Collect with C3d from ≥ 5 people (`collect COM7 <name> --count 30`) and run `evaluate` to set the threshold.
- Patches C3c and C3d were tested on a copy of the SDK code (apply, revert, C function against Python);
  the build and the test on the Grove were done by the team with the Arm toolchain.
