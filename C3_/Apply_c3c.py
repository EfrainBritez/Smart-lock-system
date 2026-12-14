#!/usr/bin/env python3
"""
C3c - El embedding del Grove pasa de "recorte cuadrado" a "cara alineada".

Que cambia en el firmware (solo cvapp_fd_fm.cpp, que ya debe tener el parche C3a v2):
  1. emb_run() se llama DESPUES del face mesh (antes se llamaba antes, asi que no habia puntos).
  2. Con 5 puntos del mesh (centro de cada ojo, nariz, comisuras de la boca) se calcula una
     transformacion de similitud (escala + giro + traslacion, minimos cuadrados) hacia la
     plantilla ArcFace de 112x112 y se muestrea el plano Y con interpolacion bilineal.
  3. Se usa pad_img (el recorte cuadrado de la caja que el SDK ya prepara para el face mesh),
     asi que no hace falta memoria extra ni copiar el frame completo.
  4. Si el mesh es dudoso (score < 0.35, distancia entre ojos fuera de 18..150 px o caja
     cuadrada exacta) el embedding sale con valid=0 en vez de un vector malo.
  5. El mensaje de arranque pasa a "EMB: modelo listo C3c (...)" para distinguir este firmware.

El campo "crop" del evento sigue informando el recorte antiguo (solo informativo), para que
`Device_embeddings.py realign` pueda seguir comparando.

Uso (WSL, igual que apply_c3a.py):
  python3 apply_c3c.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2            # aplicar
  python3 apply_c3c.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2 --revert   # volver a C3a
  ./build_fd_fm.sh        # y luego copiar output.img y grabar con --firmware-only
Requiere C3a v2 ya aplicado. Probado solo contra la copia de cvapp_fd_fm.cpp de C3_/sdk_ref
(no se pudo compilar con arm-none-eabi-gcc en el entorno donde se escribio).
"""
import argparse
import re
import shutil
import sys
from pathlib import Path

MARK = "C3C_ALIGN"
APP = Path("EPII_CM55M_APP_S/app/scenario_app/tflm_fd_fm")
TARGET = "cvapp_fd_fm.cpp"

# ---------------------------------------------------------------- codigo C que se inserta
# Parte pura (sin TFLite): alinea la cara y escribe 112x112 en out. La probamos en el PC.
ALIGN_FN = r'''// ===== C3C_ALIGN: cara alineada con los puntos del face mesh ================
#define EMB_EYE_MIN     18.0f
#define EMB_EYE_MAX     150.0f
static const int EMB_EYE_L[12] = {33, 133, 160, 159, 158, 157, 173, 153, 144, 145, 154, 155};
static const int EMB_EYE_R[12] = {362, 263, 387, 386, 385, 384, 398, 373, 374, 380, 381, 382};
// Plantilla ArcFace 112x112: ojo izq. (de la imagen), ojo der., nariz, boca izq., boca der.
static const float EMB_TPL[5][2] = {{38.2946f, 51.6963f}, {73.5318f, 51.5014f}, {56.0252f, 71.7366f},
                                    {41.5493f, 92.3655f}, {70.7299f, 92.2041f}};

// pad = recorte cuadrado (pad_sz x pad_sz) de la caja bx,by,bw,bh con el relleno del SDK.
// Escribe la cara alineada (112x112, 1 byte por pixel) en out. Devuelve 0 si no es fiable.
static int emb_align_face(const struct_fm_algoResult_with_fps *fm, const uint8_t *pad, int pad_sz,
		int bx, int by, int bw, int bh, uint8_t *out)
{
	if (bw == bh || pad_sz < bw || pad_sz < bh) {
		return 0;   // con caja cuadrada exacta el SDK no deja pad_img valido
	}
	float pts[5][2];
	float sx = 0, sy = 0;
	for (int i = 0; i < 12; i++) { sx += fm->fmr[EMB_EYE_L[i]].x; sy += fm->fmr[EMB_EYE_L[i]].y; }
	pts[0][0] = sx / 12.0f; pts[0][1] = sy / 12.0f;
	sx = 0; sy = 0;
	for (int i = 0; i < 12; i++) { sx += fm->fmr[EMB_EYE_R[i]].x; sy += fm->fmr[EMB_EYE_R[i]].y; }
	pts[1][0] = sx / 12.0f; pts[1][1] = sy / 12.0f;
	pts[2][0] = fm->fmr[1].x;   pts[2][1] = fm->fmr[1].y;
	pts[3][0] = fm->fmr[61].x;  pts[3][1] = fm->fmr[61].y;
	pts[4][0] = fm->fmr[291].x; pts[4][1] = fm->fmr[291].y;

	float ex = pts[1][0] - pts[0][0], ey = pts[1][1] - pts[0][1];
	float eye = sqrtf(ex * ex + ey * ey);
	if (!(eye >= EMB_EYE_MIN && eye <= EMB_EYE_MAX)) {
		return 0;
	}

	// similitud (a, b, tx, ty) por minimos cuadrados: dst = [a -b; b a] * src + t
	float csx = 0, csy = 0, ctx = 0, cty = 0;
	for (int i = 0; i < 5; i++) { csx += pts[i][0]; csy += pts[i][1]; ctx += EMB_TPL[i][0]; cty += EMB_TPL[i][1]; }
	csx /= 5.0f; csy /= 5.0f; ctx /= 5.0f; cty /= 5.0f;
	float d = 0, na = 0, nb = 0;
	for (int i = 0; i < 5; i++) {
		float px = pts[i][0] - csx, py = pts[i][1] - csy;
		float qx = EMB_TPL[i][0] - ctx, qy = EMB_TPL[i][1] - cty;
		d += px * px + py * py;
		na += px * qx + py * qy;
		nb += px * qy - py * qx;
	}
	if (d < 1e-3f) {
		return 0;
	}
	float a = na / d, b = nb / d;
	float tx = ctx - (a * csx - b * csy);
	float ty = cty - (b * csx + a * csy);
	float det = a * a + b * b;
	if (det < 1e-8f) {
		return 0;
	}
	float ia = a / det, ib = b / det;   // inversa de la rotacion-escala

	// coordenadas de la imagen -> pad_img
	int padx = (bh > bw) ? (bh - bw) / 2 : 0;
	int pady = (bw > bh) ? (bw - bh) / 2 : 0;
	float ox = (float)(padx - bx), oy = (float)(pady - by);
	int x_lo = padx, x_hi = padx + bw - 1, y_lo = pady, y_hi = pady + bh - 1;

	for (int v = 0; v < EMB_INPUT_H; v++) {
		for (int u = 0; u < EMB_INPUT_W; u++) {
			float rx = (float)u - tx, ry = (float)v - ty;
			float fx = ia * rx + ib * ry + ox;
			float fy = -ib * rx + ia * ry + oy;
			if (fx < (float)x_lo) fx = (float)x_lo;
			if (fx > (float)x_hi) fx = (float)x_hi;
			if (fy < (float)y_lo) fy = (float)y_lo;
			if (fy > (float)y_hi) fy = (float)y_hi;
			int x0 = (int)fx, y0 = (int)fy;
			int x1 = (x0 + 1 > x_hi) ? x0 : x0 + 1;
			int y1 = (y0 + 1 > y_hi) ? y0 : y0 + 1;
			float wx = fx - (float)x0, wy = fy - (float)y0;
			float p00 = pad[y0 * pad_sz + x0], p10 = pad[y0 * pad_sz + x1];
			float p01 = pad[y1 * pad_sz + x0], p11 = pad[y1 * pad_sz + x1];
			float top = p00 + (p10 - p00) * wx;
			float bot = p01 + (p11 - p01) * wx;
			float val = top + (bot - top) * wy + 0.5f;
			out[v * EMB_INPUT_W + u] = (uint8_t)(val > 255.0f ? 255.0f : (val < 0.0f ? 0.0f : val));
		}
	}
	return 1;
}

'''

RUN_FN = r'''static void emb_run(uint32_t raw_addr, uint32_t img_w, uint32_t img_h,
		const struct_fm_algoResult_with_fps *fm, int pad_sz)
{
	emb_valid = 0;
	if (emb_int_ptr == nullptr) {
		return;
	}
	int bx = fm->face_bbox[0].x, by = fm->face_bbox[0].y;
	int bw = fm->face_bbox[0].width, bh = fm->face_bbox[0].height;

	// recorte antiguo: ya no se aplica, solo se informa en "crop" (para comparar en el PC)
	int big = (bw > bh) ? bw : bh;
	int side = (big * EMB_CROP_NUM) / EMB_CROP_DEN;
	int max_side = (int)((img_w < img_h) ? img_w : img_h);
	if (side > max_side) side = max_side;
	side &= ~1;
	int x0 = bx + bw / 2 - side / 2;
	int y0 = by + bh / 2 - side / 2;
	if (x0 + side > (int)img_w) x0 = (int)img_w - side;
	if (y0 + side > (int)img_h) y0 = (int)img_h - side;
	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	x0 &= ~1;
	y0 &= ~1;

	if (fm->score < 0.35f) {
		return;     // el mesh no confia en esta cara
	}
	uint32_t st_1, lc_1, st_2, lc_2;
	SystemGetTick(&st_1, &lc_1);

	if (!emb_align_face(fm, (const uint8_t*)pad_img, pad_sz, bx, by, bw, bh, (uint8_t*)resized_img)) {
		return;
	}

	// Y -> 3 canales int8 (tabla de 256 entradas calculada al iniciar)
	int8_t *dst = emb_input->data.int8;
	const uint8_t *src = (const uint8_t*)resized_img;
	for (int i = 0; i < EMB_INPUT_W * EMB_INPUT_H; i++) {
		int8_t q = emb_lut[src[i]];
		dst[3 * i] = q;
		dst[3 * i + 1] = q;
		dst[3 * i + 2] = q;
	}

	if (emb_int_ptr->Invoke() != kTfLiteOk) {
		return;
	}
	memcpy(emb_vec, emb_output->data.int8, EMB_DIM);
	emb_crop_x = x0;
	emb_crop_y = y0;
	emb_crop_side = side;
	SystemGetTick(&st_2, &lc_2);
	emb_tick = (lc_2 - lc_1) * CPU_CLK + (st_1 - st_2);
	emb_valid = 1;
}
'''

CALL_NEW = '''
\t\t// C3C_ALIGN: embedding de la cara alineada; usa los puntos del face mesh de ESTE frame
\t\temb_run(raw_addr, img_w, img_h, alg_fm_result, pad_sz);
'''

OLD_CALL = (
    "\n\t\t// C3A_EMBEDDING: embedding del rostro (recorte cuadrado desde el plano Y)\n"
    "\t\temb_run(raw_addr, img_w, img_h,\n"
    "\t\t\t\talg_fm_result->face_bbox[0].x, alg_fm_result->face_bbox[0].y,\n"
    "\t\t\t\talg_fm_result->face_bbox[0].width, alg_fm_result->face_bbox[0].height);\n"
)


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
                 "El SDK no es el esperado o C3a no esta aplicado en su version v2.")
    return t.replace(old, new)


def patch_text(t):
    """Aplica C3c a un texto ya normalizado a LF. Devuelve el texto nuevo."""
    if MARK in t:
        sys.exit("El parche C3c ya esta aplicado (usa --revert para deshacerlo).")
    if "static void emb_run(uint32_t raw_addr" not in t:
        sys.exit("No encuentro emb_run(): aplica primero apply_c3a.py (v2).")

    # 1) reemplazar emb_run() entera por la funcion de alineacion + emb_run nueva
    start = t.index("static void emb_run(uint32_t raw_addr")
    end = t.index("// ===== fin C3A_EMBEDDING")
    t = t[:start] + ALIGN_FN + RUN_FN + t[end:]

    # 2) quitar la llamada antigua (antes del face mesh)
    t = once(t, OLD_CALL, "\n", "llamada antigua de emb_run")

    # 3) llamar despues del post-proceso del face mesh
    pat = re.compile(r"(blazeface_mesh_post_procees\(fm_output,fm_output2,alg_fm_result\);[ \t]*\n#endif\n)")
    if len(pat.findall(t)) != 1:
        sys.exit(f"[{TARGET}] no encuentro (1 vez) la llamada a blazeface_mesh_post_procees(...) sin iris.")
    t = pat.sub(lambda m: m.group(1) + CALL_NEW, t)

    # 4) distintivo en el log de arranque
    t = once(t, 'xprintf("EMB: modelo listo (in scale', 'xprintf("EMB: modelo listo C3c (in scale', "mensaje de arranque")

    # 5) necesita sqrtf
    if "#include <math.h>" not in t and "#include <cmath>" not in t:
        t = once(t, "// ===== C3C_ALIGN", "#include <math.h>\n// ===== C3C_ALIGN", "include math")
    return t


def apply(sdk):
    app = sdk / APP
    f = app / TARGET
    if not f.exists():
        sys.exit(f"No encuentro {f}")
    t, nl = read(f)
    bak = app / (TARGET + ".c3c.orig")
    if not bak.exists():
        shutil.copy2(f, bak)
    write(f, patch_text(t), nl)
    print(f"C3c aplicado a {f}")
    print(f"Copia previa (C3a): {bak}")
    print("Siguiente: ./build_fd_fm.sh  y grabar output.img con --firmware-only")


def revert(sdk):
    app = sdk / APP
    bak = app / (TARGET + ".c3c.orig")
    if not bak.exists():
        sys.exit("No hay copia .c3c.orig: nada que deshacer.")
    shutil.copy2(bak, app / TARGET)
    bak.unlink()
    print("Restaurado cvapp_fd_fm.cpp a la version C3a.")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description="C3c: embedding con la cara alineada (face mesh)")
    ap.add_argument("--sdk", required=True, help="ruta del Seeed_Grove_Vision_AI_Module_V2")
    ap.add_argument("--revert", action="store_true")
    a = ap.parse_args()
    (revert if a.revert else apply)(Path(a.sdk).expanduser())
