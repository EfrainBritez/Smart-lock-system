# C2: build and load the base example (`tflm_fd_fm`) on the Grove Vision AI V2

Goal: confirm that your environment can **build and flash** custom firmware and
see the face detection example running, WITHOUT touching our model yet. If this
works, C3 is "just" swapping a model.

> This replaces the module's SSCMA/SenseCraft firmware. While the Himax firmware is
> loaded, `face_system.py --source grove` will NOT work (it uses the SSCMA AT
> commands). It can be restored at any time (see below).

## Recommended flow on Windows (build in WSL2, flash from Windows)

WSL2 does not see COM ports without extra setup (usbipd), so:
**build in WSL2 and flash from Windows**.

### 1. Build (in WSL2 / Ubuntu)

    sudo apt update && sudo apt install -y git make python3
    cd $HOME
    wget https://developer.arm.com/-/media/Files/downloads/gnu/13.2.rel1/binrel/arm-gnu-toolchain-13.2.rel1-x86_64-arm-none-eabi.tar.xz
    tar -xvf arm-gnu-toolchain-13.2.rel1-x86_64-arm-none-eabi.tar.xz
    export PATH="$HOME/arm-gnu-toolchain-13.2.Rel1-x86_64-arm-none-eabi/bin/:$PATH"

    ./build_fd_fm.sh        # clones the SDK, builds (~10-30 min) and produces output.img

Use the Arm toolchain listed above and not the `gcc-arm-none-eabi` from `apt`: in my
tests the Ubuntu one failed with a `PRIx64` error (a different newlib version).

### 2. Bring the SDK to Windows

Copy the folder `~/Seeed_Grove_Vision_AI_Module_V2` to Windows (for example
`C:\himax\Seeed_Grove_Vision_AI_Module_V2`), or clone it on Windows as well and
copy only `we2_image_gen_local/output_case1_sec_wlcsp/output.img`.

### 3. Flash (on Windows, with Python)

    pip install -r C:\himax\Seeed_Grove_Vision_AI_Module_V2\xmodem\requirements.txt
    python flash_fd_fm.py COM5 --sdk C:\himax\Seeed_Grove_Vision_AI_Module_V2 --dry-run   # check the command
    python flash_fd_fm.py COM5 --sdk C:\himax\Seeed_Grove_Vision_AI_Module_V2

- Close Tera Term, the Arduino Serial Monitor and the SenseCraft tab first.
- It flashes the firmware and the 3 models (detection, face mesh, iris).
- When it finishes it asks whether to reset: press the **RESET** button on the module.

### 4. Check that it works

Open a serial terminal on the module's port at **921600** baud (Tera Term,
PuTTY or minicom). You should see log lines for every frame, and results
when a face is in front of the camera.

## Restore the factory firmware

    python flash_fd_fm.py COM5 --sdk C:\himax\Seeed_Grove_Vision_AI_Module_V2 --restore

This flashes the `Seeed_SenseCraft_AI*.img` image included in the SDK (from Dec 2023).
Afterwards you can use the SenseCraft Web Toolkit as before.

## Memory budget

    python memory_budget.py              # our design without pad_img
    python memory_budget.py --keep-pad   # keeping pad_img

It is an estimate made by reading the SDK code, not a measurement on the module.
