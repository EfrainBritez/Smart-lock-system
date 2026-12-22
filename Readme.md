# Embedded Face Recognition

Face recognition for registered people using a **Seeed Wio Terminal** and a
**Grove Vision AI Module V2** (Himax WiseEye2, Cortex-M55 + Ethos-U55).

## Link to Github
The full repository and the development of the system is on GitHub
https://github.com/EfrainBritez/Smart-lock-system

## Stages

- **Stage A (done):** the Grove module streams frames to the PC, which
  extracts face embeddings with InsightFace and compares them against a local
  database. The result is sent to the Wio Terminal, which shows it on screen
  and beeps.
- **Stage C (in progress):** run the embedding model (quantized MobileFaceNet)
  on the Grove's NPU, and move the database and matching to the Wio Terminal
  so the PC is no longer needed.
  Plan by sub-stage:

  - **C1, PC only:** export the model, quantize it to int8, run it through Vela and evaluate it in Python.
    It needs no hardware and already tells us whether the model is viable.
  - **C2, toolchain:** build and load the `tflm_fd_fm` example unmodified, to confirm that the
    build and flashing environment works.
  - **C3, embedding in the Grove:** integrate the model, make the module send the vector over serial to the PC
    and compare it with the C1 reference.
  - **C4, standalone Wio:** connect the Grove and the Wio directly over a cable, move the database and the
    comparison to the Wio, and remove the PC.
  - **C5, polish:** threshold, performance and, if the system controls access, fake-photo (spoof) detection.

## Structure

- `face_system.py`: register, list, delete and recognize people (Python)
- `wio_terminal/wio_terminal.ino`: display and buzzer receiver (Arduino)

## Quick start (specific to C1, see C2-C4 for Wio standalone functionality)

    pip install -r requirements.txt
    python face_system.py register Ana --samples 5
    python face_system.py --source grove --grove-port COM5 recognize --wio-port COM7

## License

The source code in this repository is released under the MIT License.

This project uses pretrained models from [InsightFace](https://github.com/deepinsight/insightface)
(e.g. `buffalo_l`), which are **not included** in this repo. These models are
available for **non-commercial research purposes only**. Any commercial use
requires a separate license from InsightFace.
