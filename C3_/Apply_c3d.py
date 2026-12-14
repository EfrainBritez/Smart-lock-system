#!/usr/bin/env python3
"""
C3d - Eventos mas chicos: el firmware deja de enviar los 468 puntos del face mesh.

Por que: desde C3a el Grove se reinicia por watchdog despues de eventos con embedding valido
(en C3c: 12 reinicios en 13 arranques, cada 3 a 21 eventos; el firmware original, con eventos
de hasta 13.8 KB, no se reinicia). Los puntos del mesh son lo que mas pesa del evento (~4-5 KB
de texto) y ademas se construyen en el firmware con un struct grande en la pila y una copia en
el heap. Con C3c la alineacion ya ocurre dentro del firmware, asi que el PC no los necesita.

Que cambia (solo cvapp_fd_fm.cpp, sobre C3c ya aplicado):
  - no se construye el struct de puntos ni su lista (menos pila y heap);
  - "fm_points" sigue en el evento pero con la caja y sin puntos: [[caja, [], [], [[10 ceros]]]] (misma forma que antes, sin puntos ni iris);
  - interruptor EMB_SEND_MESH (por defecto 0): con -DEMB_SEND_MESH=1, o cambiando el
    #define, vuelve el comportamiento anterior.
  - el arranque dice "EMB: modelo listo C3d (...)".

Consecuencia: `Device_embeddings.py collect` ya no guarda puntos con este firmware (no hacen
falta para identificar). `realign` sigue sirviendo con los datos ya recolectados.

Uso (WSL):
  python3 apply_c3d.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2            # aplicar
  python3 apply_c3d.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2 --revert   # volver a C3c
"""
import argparse
import shutil
import sys
from pathlib import Path

APP = Path("EPII_CM55M_APP_S/app/scenario_app/tflm_fd_fm")
TARGET = "cvapp_fd_fm.cpp"
MARK = "C3D_NO_MESH"

DEFINE = '''#define EMB_DIM         512
// C3D_NO_MESH: 1 = enviar los 468 puntos del face mesh en cada evento (comportamiento antiguo)
#ifndef EMB_SEND_MESH
#define EMB_SEND_MESH   0
#endif
'''

STUB = '''\t// C3D_NO_MESH: sin los 468 puntos el evento pesa mucho menos
#if EMB_SEND_MESH
\tstd::string fm_pts_json = fm_point_results_2_json_str(el_fm_point_algo);
#else
\tstd::string fm_pts_json = std::string("\\"fm_points\\": [[[") +
\t\t\tstd::to_string((int)alg_fm_result->face_bbox[0].x) + ", " +
\t\t\tstd::to_string((int)alg_fm_result->face_bbox[0].y) + ", " +
\t\t\tstd::to_string((int)alg_fm_result->face_bbox[0].width) + ", " +
\t\t\tstd::to_string((int)alg_fm_result->face_bbox[0].height) + ", " +
\t\t\tstd::to_string((int)alg_fm_result->face_bbox[0].face_score) +
\t\t\t", 0], [], [], [[0, 0, 0, 0, 0, 0, 0, 0, 0, 0]]]]";
#endif
'''


def read(p):
    raw = p.read_bytes().decode("utf-8")
    nl = "\r\n" if "\r\n" in raw else "\n"
    return raw.replace("\r\n", "\n"), nl


def write(p, t, nl):
    p.write_bytes(t.replace("\n", nl).encode("utf-8"))


def once(t, old, new, what):
    n = t.count(old)
    if n != 1:
        sys.exit(f"[{TARGET}] el ancla '{what}' aparece {n} veces (se esperaba 1). "
                 "El SDK no es el esperado o C3c no esta aplicado.")
    return t.replace(old, new)


def patch_text(t):
    if MARK in t:
        sys.exit("El parche C3d ya esta aplicado (usa --revert para deshacerlo).")
    if "C3C_ALIGN" not in t:
        sys.exit("Falta C3c: aplica primero apply_c3c.py.")

    t = once(t, "#define EMB_DIM         512\n", DEFINE, "EMB_DIM")

    # no construir los puntos (struct grande en la pila + copia en el heap)
    t = once(t, "\tstd::forward_list<el_fm_point_t> el_fm_point_algo;\n",
             "#if EMB_SEND_MESH\n\tstd::forward_list<el_fm_point_t> el_fm_point_algo;\n", "inicio lista de puntos")
    t = once(t, "\tel_fm_point_algo.emplace_front(temp_el_fm_point_algo);\n",
             "\tel_fm_point_algo.emplace_front(temp_el_fm_point_algo);\n#endif // EMB_SEND_MESH\n",
             "fin lista de puntos")

    # texto de "fm_points" y uso en el evento
    t = once(t, "\tsend_device_id();\n\tevent_reply(concat_strings(\", \", fm_face_bbox_results_2_json_str",
             STUB + "\tsend_device_id();\n\tevent_reply(concat_strings(\", \", fm_face_bbox_results_2_json_str",
             "emision del evento")
    t = once(t, "fm_point_results_2_json_str(el_fm_point_algo), \", \", emb_2_json_str(",
             "fm_pts_json, \", \", emb_2_json_str(", "uso de fm_point_results_2_json_str")

    t = once(t, 'xprintf("EMB: modelo listo C3c (in scale', 'xprintf("EMB: modelo listo C3d (in scale', "mensaje de arranque")
    return t


def apply(sdk):
    app = sdk / APP
    f = app / TARGET
    if not f.exists():
        sys.exit(f"No encuentro {f}")
    t, nl = read(f)
    new = patch_text(t)
    bak = app / (TARGET + ".c3d.orig")
    if not bak.exists():
        shutil.copy2(f, bak)
    write(f, new, nl)
    print(f"C3d aplicado a {f}")
    print(f"Copia previa (C3c): {bak}")
    print("Siguiente: ./build_fd_fm.sh  y grabar output.img con --firmware-only")


def revert(sdk):
    app = sdk / APP
    bak = app / (TARGET + ".c3d.orig")
    if not bak.exists():
        sys.exit("No hay copia .c3d.orig: nada que deshacer.")
    shutil.copy2(bak, app / TARGET)
    bak.unlink()
    print("Restaurado cvapp_fd_fm.cpp a la version C3c.")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="C3d: eventos sin los 468 puntos del face mesh")
    ap.add_argument("--sdk", required=True, help="ruta del Seeed_Grove_Vision_AI_Module_V2")
    ap.add_argument("--revert", action="store_true")
    a = ap.parse_args()
    (revert if a.revert else apply)(Path(a.sdk).expanduser())
