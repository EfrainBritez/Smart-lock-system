#!/usr/bin/env python3
"""
C3a - Marcas de traza para localizar el cuelgue (watchdog) del firmware.

Se aplica DESPUES de Apply_c3a.py. Volver a ejecutarlo con otra variante reemplaza la anterior. Inserta xprintf("TRC: ...") dentro de emb_run()
en cvapp_fd_fm.cpp. En el log, la ULTIMA marca TRC antes de la cuenta atras del
watchdog ("CLI_WDG_Reset_ISR_CB") indica donde se queda el firmware.

Uso (en WSL):
  python3 Trace_c3a.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2            # marcas
  python3 Trace_c3a.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2 --no-data   # marcas + NPU SI corre, pero NO se envia el vector (JSON corto)
  python3 Trace_c3a.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2 --no-invoke # marcas + NO ejecutar la NPU
  python3 Trace_c3a.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2 --revert    # quita las marcas
"""
import argparse
import shutil
import sys
from pathlib import Path

REL = "EPII_CM55M_APP_S/app/scenario_app/tflm_fd_fm/cvapp_fd_fm.cpp"
BAK = ".trace.orig"
MARK = "TRC:"

INVOKE_BLOCK = "\tif (emb_int_ptr->Invoke() != kTfLiteOk) {\n\t\treturn;\n\t}\n"

# (ancla, texto a insertar ANTES de ella)
INSERTS = [
    ("\tif (emb_int_ptr == nullptr) {\n\t\treturn;\n\t}\n\n\tuint32_t st_1, lc_1, st_2, lc_2;",
     '\txprintf("TRC: emb_run entra box=%d,%d,%d,%d img=%dx%d\\n", bx, by, bw, bh, (int)img_w, (int)img_h);\n'),
    ("\thx_lib_image_copy_helium((uint8_t*)raw_addr, (uint8_t*)crop_img,",
     '\txprintf("TRC: recorte x0=%d y0=%d lado=%d\\n", x0, y0, side);\n'),
    ("\t// Y -> 3 canales int8",
     '\txprintf("TRC: reducido a 112x112\\n");\n'),
    (INVOKE_BLOCK,
     '\txprintf("TRC: invoke inicio\\n");\n'),
    ("\tmemcpy(emb_vec, emb_output->data.int8, EMB_DIM);",
     '\txprintf("TRC: invoke ok\\n");\n'),
]


def read(p):
    b = p.read_bytes().decode("utf-8", errors="surrogateescape")
    nl = "\r\n" if "\r\n" in b else "\n"
    return b.replace("\r\n", "\n"), nl


def write(p, t, nl):
    p.write_bytes(t.replace("\n", nl).encode("utf-8", errors="surrogateescape"))


def transform(t, no_invoke, no_data=False):
    """Devuelve el texto con las marcas (puro, para poder probarlo sin el SDK).
    Todo se busca SOLO dentro de emb_run(): el resto del archivo (codigo original del SDK)
    tiene llamadas parecidas y no debe tocarse."""
    if MARK in t:
        raise SystemExit("Las marcas TRC ya estan aplicadas (usa --revert para quitarlas).")
    if "C3A_EMBEDDING" not in t or "static void emb_run(" not in t:
        raise SystemExit("No veo el parche C3a en cvapp_fd_fm.cpp: aplica primero Apply_c3a.py.")
    start = t.index("static void emb_run(")
    end = t.find("// ===== fin C3A_EMBEDDING", start)
    if end < 0:
        raise SystemExit("No encuentro el final del bloque C3A_EMBEDDING.")
    body = t[start:end]
    bad = [(a, body.count(a)) for a, _ in INSERTS if body.count(a) != 1]
    if bad:
        msg = "\n".join(f"  {n} veces: {a[:70]!r}" for a, n in bad)
        raise SystemExit("Ancla(s) que no aparecen exactamente 1 vez dentro de emb_run():\n" + msg +
                         "\nEl codigo no coincide con el esperado; pasame esta salida.")
    for anchor, ins in INSERTS:
        if anchor.startswith("\tif (emb_int_ptr == nullptr)"):
            # la marca va tras el early-return, antes de leer el tick
            body = body.replace(anchor, anchor.replace("\n\n\tuint32_t", "\n\n" + ins + "\tuint32_t"), 1)
        else:
            body = body.replace(anchor, ins + anchor, 1)
    if no_invoke:
        body = body.replace(INVOKE_BLOCK,
                            '\txprintf("TRC: NPU omitida (--no-invoke)\\n");\n\treturn; // TRC_NOINVOKE\n', 1)
    if no_data:
        tail = "\temb_valid = 1;\n}\n"
        if body.count(tail) != 1:
            raise SystemExit("No encuentro 'emb_valid = 1;' al final de emb_run() (1 vez esperada).")
        body = body.replace(tail, "\temb_valid = 0; // TRC_NODATA: la NPU corre, pero no se envia el vector\n}\n", 1)
    return t[:start] + body + t[end:]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sdk", required=True)
    ap.add_argument("--revert", action="store_true")
    ap.add_argument("--no-data", action="store_true",
                    help="la NPU SI corre pero el evento sale con valid=0 (sin los 512 valores): separa 'NPU/tiempo' de 'tamano del JSON'")
    ap.add_argument("--no-invoke", action="store_true",
                    help="no ejecutar la NPU (solo recorte y reduccion): separa 'cuelgue por la NPU' de 'cuelgue por tiempo'")
    a = ap.parse_args()
    f = Path(a.sdk).expanduser() / REL
    if not f.exists():
        sys.exit(f"No encuentro {f}")
    bak = f.with_name(f.name + BAK)
    if a.revert:
        if not bak.exists():
            sys.exit("No hay copia de seguridad de las marcas (.trace.orig).")
        shutil.copy2(bak, f)
        bak.unlink()
        print("Marcas TRC quitadas.")
        return
    if a.no_invoke and a.no_data:
        sys.exit("Usa --no-invoke o --no-data, no ambos.")
    if bak.exists():          # ya habia marcas: se parte del original para cambiar de variante
        shutil.copy2(bak, f)
    else:
        shutil.copy2(f, bak)
    t, nl = read(f)
    new = transform(t, a.no_invoke, a.no_data)
    write(f, new, nl)
    var = " (NPU omitida)" if a.no_invoke else (" (NPU corre, vector NO enviado)" if a.no_data else "")
    print(f"Marcas aplicadas en {f}{var}")
    print("Ahora: ./build_fd_fm.sh (tarda segundos), copia output.img a Windows y graba.")


if __name__ == "__main__":
    main()
