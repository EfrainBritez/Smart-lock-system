#!/usr/bin/env python3
"""
C4 (v2) - El Grove entrega el embedding por I2C (esclavo 0x62, conector Grove) a un Wio Terminal.
El JSON por USB (UART0) sigue saliendo igual, sirve para depurar.

v2: usa DIRECTAMENTE el driver del esclavo I2C (hx_drv_i2cs_*, el ejemplo de hx_drv_iic.h). NO usa
el sistema de eventos ni evt_i2ccomm (la v1 dejaba la camara en bucle de reinicios: el sensor nunca
entregaba frames). La respuesta sale desde la interrupcion I2C, asi que no hay que esperar al evento
que este procesando el firmware.

Que cambia (sobre C3c/C3d ya aplicados):
  tflm_fd_fm.c         + include, pines PA2/PA3 como esclavo I2C 0 (se omite con --sin-pinmux),
                       + emb_i2c_init() justo despues de event_handler_init()
  cvapp_fd_fm.cpp      + emb_i2c_frame() al empezar cada frame y emb_i2c_publish() tras calcular el embedding
  emb_i2c.c / .h       NUEVOS: protocolo (ver abajo)
  (tflm_fd_fm.mk y event_handler NO se tocan)

Protocolo (el Wio es el maestro; direccion 0x62):
  Wio escribe  [0x80, cmd, 0, 0]  y luego lee (la respuesta ya esta lista; basta una espera de ~2 ms)
  Grove responde  [0x80, rcmd, lenLSB, lenMSB, payload..., sumLSB, sumMSB]
    cmd 0     estado, payload 12 B: seq(u32 LE), frames(u32 LE), valid(u8), face(u8), 0, 0
    cmd 1..4  trozo (cmd-1) del vector, 128 B cada uno (el Wio lee 134 B por transaccion)
              rcmd = (seq & 0x1F) << 3 | cmd   (los 3 bits bajos = 0 si no hay vector)
  seq sube con cada vector nuevo; frames sube en cada frame procesado (latido);
  face = 1 si en el ultimo frame se detecto una cara; valid = 1 si ese frame dio un vector.
  Los bytes son los int8 del modelo (scale 0.025761, zp -10); el Wio los normaliza.
  sum = suma de bytes (header + payload) & 0xFFFF.

Uso (WSL):
  python3 Apply_c4.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2            # aplicar
  python3 Apply_c4.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2 --revert   # volver a C3c/C3d
  (si ya tenias la v1 aplicada: primero --revert)
"""
import argparse
import shutil
import sys
from pathlib import Path

APP = Path("EPII_CM55M_APP_S/app/scenario_app/tflm_fd_fm")
EVT = Path("EPII_CM55M_APP_S/app/scenario_app/event_handler/evt_i2ccomm/evt_i2ccomm.c")  # solo v1 (revert)
MARK = "C4_I2C"
FILES = ["tflm_fd_fm.c", "cvapp_fd_fm.cpp"]
OLD_V1_FILES = ["tflm_fd_fm.mk"]          # la v1 tambien los toco; --revert los restaura si hay copia
NEW_FILES = ["emb_i2c.c", "emb_i2c.h"]
PINMUX = True

EMB_I2C_H = '''/* C4_I2C: embedding por I2C esclavo (0x62) hacia un Wio Terminal. Ver Apply_c4.py */
#ifndef EMB_I2C_H_
#define EMB_I2C_H_
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
void emb_i2c_init(void);                                   /* arma el esclavo I2C 0 */
void emb_i2c_frame(void);                                  /* un frame mas; face = 0 */
void emb_i2c_publish(const int8_t *vec512, int valid);     /* hay cara en este frame; vector si valid */
#ifdef __cplusplus
}
#endif
#endif
'''

EMB_I2C_C = '''/* C4_I2C: embedding por I2C esclavo (0x62) hacia un Wio Terminal. Ver Apply_c4.py
   Todo corre en la interrupcion del esclavo: sin xprintf, sin esperas, solo copias cortas. */
/* El makefile del SDK define -DIP_INST_IIIC_SLAVE0 (tres "I", error de Himax), asi que
   IP_INST_IIC_SLAVE0 no existe: nadie inicializa el esclavo ni declara HX_I2C_HOST_SLV_0_BASE.
   Se define aqui, antes de incluir nada, y el esclavo se inicializa en emb_i2c_init(). */
#ifndef IP_INST_IIC_SLAVE0
#define IP_INST_IIC_SLAVE0
#endif
#include <string.h>
#include <stdint.h>
#include "WE2_device.h"
#include "board.h"
#include "xprintf.h"
#include "hx_drv_iic.h"
#include "emb_i2c.h"

#define EMB_I2C_ADDR     0x62
#define EMB_I2C_DIM      512
#define EMB_I2C_PART     128
#define EMB_I2C_PARTS    4
#define EMB_I2C_FEATURE  0x80
#define EMB_I2C_RX_SZ    4
#define EMB_I2C_TX_SZ    (4 + EMB_I2C_PART + 2 + 26)   /* + relleno para linea de cache */

static int8_t s_vec[2][EMB_I2C_DIM];     /* doble buffer: la ISR lee el activo, publish escribe el otro */
static volatile uint8_t  s_cur = 0;
static volatile uint32_t s_seq = 0;
static volatile uint32_t s_frames = 0;
static volatile uint8_t  s_valid = 0;
static volatile uint8_t  s_face = 0;

static uint8_t s_rx[EMB_I2C_RX_SZ] __attribute__((aligned(32)));
static uint8_t s_tx[EMB_I2C_TX_SZ] __attribute__((aligned(32)));

void emb_i2c_frame(void)
{
	s_frames++;
	s_face = 0;
}

void emb_i2c_publish(const int8_t *vec512, int valid)
{
	s_face = 1;
	if (valid && vec512 != NULL) {
		uint8_t n = s_cur ^ 1;
		memcpy(s_vec[n], vec512, EMB_I2C_DIM);
		s_cur = n;
		s_valid = 1;
		s_seq++;
	} else {
		s_valid = 0;
	}
}

static void emb_i2c_rx_cb(void *param);
static void emb_i2c_tx_cb(void *param);
static void emb_i2c_err_cb(void *param);

static void emb_i2c_arm_read(void)
{
	memset(s_rx, 0xFF, 4);
	hx_drv_i2cs_interrupt_read(USE_DW_IIC_SLV_0, EMB_I2C_ADDR, s_rx, EMB_I2C_RX_SZ, (void *)emb_i2c_rx_cb);
}

static void emb_i2c_reply(uint8_t rcmd, const uint8_t *payload, uint16_t len)
{
	uint16_t sum = 0;
	s_tx[0] = EMB_I2C_FEATURE;
	s_tx[1] = rcmd;
	s_tx[2] = len & 0xFF;
	s_tx[3] = (len >> 8) & 0xFF;
	memcpy(s_tx + 4, payload, len);
	for (uint16_t i = 0; i < 4 + len; i++) {
		sum += s_tx[i];
	}
	s_tx[4 + len] = sum & 0xFF;
	s_tx[4 + len + 1] = (sum >> 8) & 0xFF;
	hx_drv_i2cs_interrupt_write(USE_DW_IIC_SLV_0, EMB_I2C_ADDR, s_tx, 4 + len + 2, (void *)emb_i2c_tx_cb);
}

/* hay una orden en s_rx */
static void emb_i2c_handle(void)
{
	uint8_t feature = s_rx[0];
	uint8_t cmd = s_rx[1];
	uint8_t pl[EMB_I2C_PART];
	uint32_t seq = s_seq;

	s_rx[0] = 0xFF;                       /* consumida */
	if (feature != EMB_I2C_FEATURE) {
		emb_i2c_arm_read();
		return;
	}
	if (cmd == 0) {
		uint32_t fr = s_frames;
		memset(pl, 0, sizeof(pl));
		pl[0] = seq & 0xFF; pl[1] = (seq >> 8) & 0xFF; pl[2] = (seq >> 16) & 0xFF; pl[3] = (seq >> 24) & 0xFF;
		pl[4] = fr & 0xFF;  pl[5] = (fr >> 8) & 0xFF;  pl[6] = (fr >> 16) & 0xFF;  pl[7] = (fr >> 24) & 0xFF;
		pl[8] = s_valid;
		pl[9] = s_face;
		emb_i2c_reply(0, pl, 12);
	} else if (cmd >= 1 && cmd <= EMB_I2C_PARTS) {
		uint8_t rcmd = (uint8_t)(((seq & 0x1F) << 3) | (s_valid ? cmd : 0));
		if (s_valid) {
			memcpy(pl, (const uint8_t *)s_vec[s_cur] + (cmd - 1) * EMB_I2C_PART, EMB_I2C_PART);
		} else {
			memset(pl, 0, EMB_I2C_PART);
		}
		emb_i2c_reply(rcmd, pl, EMB_I2C_PART);
	} else {
		emb_i2c_arm_read();
	}
}

static void emb_i2c_rx_cb(void *param)
{
	(void)param;
	emb_i2c_handle();
}

static void emb_i2c_tx_cb(void *param)
{
	(void)param;
	emb_i2c_arm_read();
}

static void emb_i2c_err_cb(void *param)
{
	HX_DRV_DEV_IIC *iic_obj = (HX_DRV_DEV_IIC *)param;
	HX_DRV_DEV_IIC_ERROR_STATE err = iic_obj->iic_info.err_state;

	if (err == DEV_IIC_ERR_MSTSTOP && s_rx[0] == EMB_I2C_FEATURE) {
		emb_i2c_handle();             /* el STOP llego sin pasar por rx_cb */
	} else if (err == DEV_IIC_ERR_TX_DATA_UNREADY || err == DEV_IIC_ERR_MSTSTOP) {
		/* nada que hacer */
	} else {
		emb_i2c_arm_read();
	}
}

void emb_i2c_init(void)
{
	hx_drv_i2cs_init(USE_DW_IIC_SLV_0, HX_I2C_HOST_SLV_0_BASE);
	hx_drv_i2cs_set_err_cb(USE_DW_IIC_SLV_0, (void *)emb_i2c_err_cb);
	emb_i2c_arm_read();
	xprintf("EMB: I2C esclavo 0x62 listo (C4 v2, driver directo)\\n");
}
'''


def read(p):
    raw = p.read_bytes().decode("utf-8")
    nl = "\r\n" if "\r\n" in raw else "\n"
    return raw.replace("\r\n", "\n"), nl


def write(p, t, nl):
    p.write_bytes(t.replace("\n", nl).encode("utf-8"))


def once(t, old, new, what, name):
    n = t.count(old)
    if n != 1:
        sys.exit(f"[{name}] el ancla '{what}' aparece {n} veces (se esperaba 1). El SDK no es el esperado.")
    return t.replace(old, new)


def patch_main(t):
    n = "tflm_fd_fm.c"
    t = once(t, '#include "hx_drv_watchdog.h"\n',
             '#include "hx_drv_watchdog.h"\n#include "emb_i2c.h"   // C4_I2C\n', "include watchdog", n)
    if PINMUX:
        t = once(t, "\tspi_m_pinmux_cfg(&pinmux_cfg);\n",
                 "\tspi_m_pinmux_cfg(&pinmux_cfg);\n"
                 "\t/* C4_I2C: esclavo I2C 0 en el conector Grove (PA2 = SCL, PA3 = SDA) */\n"
                 "\tpinmux_cfg.pin_pa2 = SCU_PA2_PINMUX_SB_I2C_S_SCL_0;\n"
                 "\tpinmux_cfg.pin_pa3 = SCU_PA3_PINMUX_SB_I2C_S_SDA_0;\n", "pinmux spi", n)
    t = once(t, "\tevent_handler_init();\n",
             "\tevent_handler_init();\n\temb_i2c_init();   // C4_I2C: arma el esclavo I2C (driver directo)\n",
             "event_handler_init", n)
    return t


def patch_cvapp(t):
    n = "cvapp_fd_fm.cpp"
    if "C3C_ALIGN" not in t:
        sys.exit("Falta C3c: aplica primero apply_c3c.py.")
    t = once(t, '#include "cvapp_fd_fm.h"\n', '#include "cvapp_fd_fm.h"\n#include "emb_i2c.h"   // C4_I2C\n',
             "include cvapp", n)
    t = once(t, "int cv_fd_fm_run(struct_algoResult *alg_result, struct_fm_algoResult_with_fps *alg_fm_result) {\n",
             "int cv_fd_fm_run(struct_algoResult *alg_result, struct_fm_algoResult_with_fps *alg_fm_result) {\n"
             "\temb_i2c_frame();   // C4_I2C: latido\n", "cv_fd_fm_run", n)
    t = once(t, "\t\temb_run(raw_addr, img_w, img_h, alg_fm_result, pad_sz);\n",
             "\t\temb_run(raw_addr, img_w, img_h, alg_fm_result, pad_sz);\n"
             "\t\temb_i2c_publish(emb_vec, emb_valid);   // C4_I2C\n", "llamada emb_run", n)
    return t


PATCHERS = {"tflm_fd_fm.c": patch_main, "cvapp_fd_fm.cpp": patch_cvapp}


def main():
    global PINMUX
    ap = argparse.ArgumentParser()
    ap.add_argument("--sdk", required=True)
    ap.add_argument("--revert", action="store_true")
    ap.add_argument("--sin-pinmux", action="store_true", help="no reasignar PA2/PA3 (por si el valor por defecto ya sirve)")
    a = ap.parse_args()
    PINMUX = not a.sin_pinmux
    root = Path(a.sdk).expanduser()
    d = root / APP
    if not d.is_dir():
        sys.exit(f"No existe {d}")

    if a.revert:
        hecho = False
        cands = [(root / EVT)] + [d / f for f in OLD_V1_FILES + FILES]
        for p in cands:
            bak = p.parent / (p.name + ".c4.orig")
            if bak.exists():
                shutil.copyfile(bak, p)
                print(f"restaurado {p.name}")
                hecho = True
        for f in NEW_FILES:
            p = d / f
            if p.exists():
                p.unlink()
                print(f"borrado {f}")
                hecho = True
        if not hecho:
            sys.exit("No hay nada que revertir.")
        return

    texts = {}
    for f in FILES:
        p = d / f
        if not p.exists():
            sys.exit(f"Falta {p}")
        t, nl = read(p)
        if MARK in t:
            sys.exit("El parche C4 ya esta aplicado (usa --revert para deshacerlo).")
        texts[f] = (PATCHERS[f](t), nl)
    if (d / "emb_i2c.c").exists():
        sys.exit("Hay un emb_i2c.c de una version anterior: ejecuta primero --revert.")
    for f, (t, nl) in texts.items():
        shutil.copyfile(d / f, d / (f + ".c4.orig"))
        write(d / f, t, nl)
        print(f"parcheado {f}  (copia: {f}.c4.orig)")
    (d / "emb_i2c.h").write_text(EMB_I2C_H)
    (d / "emb_i2c.c").write_text(EMB_I2C_C)
    print("creados emb_i2c.c y emb_i2c.h")
    print("Siguiente: ./build_fd_fm.sh  y  flash con --firmware-only")


if __name__ == "__main__":
    main()
