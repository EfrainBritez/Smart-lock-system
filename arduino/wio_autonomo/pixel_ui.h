/*
  Interfaz pixel art para el Wio Terminal (pantalla 320x240, rotacion 3).

  Cuatro estados, cada uno con una funcion de dibujo (se llama al cambiar de estado)
  y una de animacion (se llama en cada vuelta de loop(); solo redibuja lo que cambia):

    ui_waiting()  / ui_waiting_tick()   Esperando camara
    ui_no_face()  / ui_no_face_tick()   Sin rostro
    ui_unknown()  / ui_unknown_tick()   Desconocido
    ui_known()    / ui_known_tick()     Persona detectada

  Los dibujos son sprites de sprites.h (generado por gen_sprites.py) ampliados con
  fillRect, asi que no usan memoria de imagen ni librerias extra. Texto: fuente 1
  (6x8) ampliada, que se ve pixelada a proposito.
*/
#pragma once
#include <TFT_eSPI.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include "sprites.h"

#define UI_RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

// ------------------------------------------------------------------ utilidades
static void px_sprite(TFT_eSPI &tft, const uint8_t *s, int w, int h, const uint16_t *pal,
                      int x, int y, int sc) {
  for (int j = 0; j < h; j++) {
    int i = 0;
    while (i < w) {
      uint8_t c = s[j * w + i];
      if (c == 0) { i++; continue; }
      int k = i;
      while (k + 1 < w && s[j * w + k + 1] == c) k++;      // une pixeles iguales de la fila
      tft.fillRect(x + i * sc, y + j * sc, (k - i + 1) * sc, sc, pal[c]);
      i = k + 1;
    }
  }
}
#define PX_SPRITE(tft, NAME, x, y, sc) \
  px_sprite(tft, SPR_##NAME, SPR_##NAME##_W, SPR_##NAME##_H, SPR_##NAME##_PAL, x, y, sc)

// texto centrado en x, con sombra dura de 2 px (look de juego retro)
static void px_text(TFT_eSPI &tft, const char *s, int cx, int y, int size, uint16_t col,
                    uint16_t shadow) {
  tft.setTextFont(1);
  tft.setTextSize(size);
  tft.setTextDatum(TC_DATUM);
  if (shadow != 0xFFFF) {
    tft.setTextColor(shadow);
    tft.drawString(s, cx + 2, y + 2);
  }
  tft.setTextColor(col);
  tft.drawString(s, cx, y);
}

// marco de 2 colores (4 px en total)
static void px_frame(TFT_eSPI &tft, uint16_t outer, uint16_t inner) {
  tft.fillRect(0, 0, 320, 2, outer);   tft.fillRect(0, 238, 320, 2, outer);
  tft.fillRect(0, 0, 2, 240, outer);   tft.fillRect(318, 0, 2, 240, outer);
  tft.fillRect(2, 2, 316, 2, inner);   tft.fillRect(2, 236, 316, 2, inner);
  tft.fillRect(2, 2, 2, 236, inner);   tft.fillRect(316, 2, 2, 236, inner);
}

// cuatro esquinas de "visor" de camara
static void px_brackets(TFT_eSPI &tft, int x0, int y0, int x1, int y1, int arm, int t, uint16_t c) {
  tft.fillRect(x0, y0, arm, t, c);           tft.fillRect(x0, y0, t, arm, c);
  tft.fillRect(x1 - arm, y0, arm, t, c);     tft.fillRect(x1 - t, y0, t, arm, c);
  tft.fillRect(x0, y1 - t, arm, t, c);       tft.fillRect(x0, y1 - arm, t, arm, c);
  tft.fillRect(x1 - arm, y1 - t, arm, t, c); tft.fillRect(x1 - t, y1 - arm, t, arm, c);
}

// Copia el texto en mayusculas y ASCII (la fuente 1 no tiene acentos).
static void ui_clean(const char *in, char *out, int max) {
  int n = 0;
  for (const unsigned char *p = (const unsigned char *)in; *p && n < max - 1; p++) {
    char c = 0;
    if (*p == 0xC3 && p[1]) {                 // letras con acento en UTF-8
      p++;
      switch (*p) {
        case 0xA1: case 0x81: c = 'A'; break;
        case 0xA9: case 0x89: c = 'E'; break;
        case 0xAD: case 0x8D: c = 'I'; break;
        case 0xB3: case 0x93: c = 'O'; break;
        case 0xBA: case 0x9A: case 0xBC: case 0x9C: c = 'U'; break;
        case 0xB1: case 0x91: c = 'N'; break;
        default: c = '?';
      }
    } else if (*p >= 'a' && *p <= 'z') c = *p - 32;
    else if (*p >= 32 && *p < 127) c = *p;
    if (c) out[n++] = c;
  }
  out[n] = 0;
}

// ------------------------------------------------------------------ 1. ESPERANDO CAMARA
static const uint16_t WAIT_BG = UI_RGB(14, 22, 48);

static void ui_waiting_dyn(TFT_eSPI &tft, uint32_t frame) {
  // LED rojo de la camara (parpadea) y tres puntos de carga
  tft.fillRect(112 + 12 * 6, 44 + 4 * 6, 12, 6, ((frame / 2) % 2) ? UI_RGB(255, 60, 60) : UI_RGB(90, 20, 30));
  int active = frame % 4;
  for (int i = 0; i < 3; i++)
    tft.fillRect(131 + i * 24, 196, 10, 10, i < active ? UI_RGB(120, 190, 255) : UI_RGB(34, 52, 100));
}

static void ui_waiting(TFT_eSPI &tft) {
  tft.fillScreen(WAIT_BG);
  px_frame(tft, UI_RGB(70, 110, 220), UI_RGB(30, 50, 120));
  for (int i = 0; i < 14; i++)                                   // estrellitas de fondo
    tft.fillRect((i * 97 + 31) % 280 + 20, (i * 53 + 17) % 190 + 14, 3, 3, UI_RGB(60, 80, 150));
  PX_SPRITE(tft, CAM, 112, 44, 6);
  px_text(tft, "ESPERANDO", 160, 128, 3, UI_RGB(220, 235, 255), UI_RGB(20, 40, 110));
  px_text(tft, "CAMARA", 160, 158, 3, UI_RGB(120, 190, 255), UI_RGB(20, 40, 110));
  ui_waiting_dyn(tft, 0);
}

static void ui_waiting_tick(TFT_eSPI &tft, uint32_t now) {
  static uint32_t last = 0xFFFFFFFF;
  uint32_t f = now / 350;
  if (f == last) return;
  last = f;
  ui_waiting_dyn(tft, f);
}

// ------------------------------------------------------------------ 2. SIN ROSTRO
static const uint16_t NOFACE_BG = UI_RGB(20, 26, 38);

static void ui_no_face(TFT_eSPI &tft) {
  tft.fillScreen(NOFACE_BG);
  px_frame(tft, UI_RGB(70, 80, 100), UI_RGB(36, 44, 60));
  px_brackets(tft, 52, 22, 268, 178, 28, 6, UI_RGB(230, 235, 245));
  PX_SPRITE(tft, GHOST, 118, 40, 6);
  px_text(tft, "SIN ROSTRO", 160, 192, 3, UI_RGB(200, 210, 225), UI_RGB(8, 10, 16));
}

static void ui_no_face_tick(TFT_eSPI &tft, uint32_t now) {
  static uint32_t last = 0xFFFFFFFF;
  uint32_t f = now / 600;
  if (f == last) return;
  last = f;
  px_brackets(tft, 52, 22, 268, 178, 28, 6, (f % 2) ? UI_RGB(230, 235, 245) : UI_RGB(70, 80, 100));
}

// ------------------------------------------------------------------ 3. DESCONOCIDO
static const uint16_t UNK_BG = UI_RGB(48, 10, 18);

static void ui_unknown_bands(TFT_eSPI &tft, uint32_t frame) {
  // franjas diagonales tipo "peligro" que se desplazan arriba y abajo
  for (int band = 0; band < 2; band++) {
    int y0 = band ? 228 : 0;
    for (int r = 0; r < 3; r++) {
      int off = (r * 4 + (band ? -(int)frame : (int)frame) * 4) & 31;
      for (int x = -32; x < 320; x += 32) {
        int xa = x + off;
        tft.fillRect(xa, y0 + r * 4, 16, 4, UI_RGB(210, 40, 55));
        tft.fillRect(xa + 16, y0 + r * 4, 16, 4, UI_RGB(34, 6, 12));
      }
    }
  }
  // lo que se sale de la pantalla (x<0 o x>=320) lo recorta el controlador del TFT
}

static void ui_unknown(TFT_eSPI &tft, const char *score) {
  tft.fillScreen(UNK_BG);
  ui_unknown_bands(tft, 0);
  PX_SPRITE(tft, SPY, 100, 22, 6);
  PX_SPRITE(tft, QMARK, 222, 34, 5);
  px_text(tft, "DESCONOCIDO", 160, 130, 3, UI_RGB(255, 225, 225), UI_RGB(110, 10, 25));
  if (score && score[0]) {
    char buf[32];
    strcpy(buf, "SIMILITUD ");
    strncat(buf, score, 10);
    px_text(tft, buf, 160, 170, 2, UI_RGB(255, 150, 150), 0xFFFF);
  }
  px_text(tft, "NO REGISTRADO", 160, 198, 2, UI_RGB(255, 200, 80), 0xFFFF);
}

static void ui_unknown_tick(TFT_eSPI &tft, uint32_t now) {
  static uint32_t lastBand = 0xFFFFFFFF, lastQ = 0xFFFFFFFF;
  uint32_t fb = now / 150, fq = now / 500;
  if (fb != lastBand) {
    lastBand = fb;
    ui_unknown_bands(tft, fb);
  }
  if (fq != lastQ) {
    lastQ = fq;
    tft.fillRect(222, 34, 35, 45, UNK_BG);
    if (fq % 2) PX_SPRITE(tft, QMARK, 222, 34, 5);
  }
}

// ------------------------------------------------------------------ 4. PERSONA DETECTADA
static const uint16_t KNOWN_BG = UI_RGB(8, 38, 26);
static const int SPARK_X[3] = {88, 226, 96};
static const int SPARK_Y[3] = {50, 44, 100};

static void ui_known_sparkles(TFT_eSPI &tft, uint32_t frame) {
  for (int i = 0; i < 3; i++) {
    tft.fillRect(SPARK_X[i] - 3, SPARK_Y[i] - 3, 21, 21, KNOWN_BG);
    int phase = (frame + i) % 3;                      // 0 = apagada, 1 = chica, 2 = grande
    if (phase == 1) PX_SPRITE(tft, SPARK, SPARK_X[i] + 3, SPARK_Y[i] + 3, 2);
    if (phase == 2) PX_SPRITE(tft, SPARK, SPARK_X[i], SPARK_Y[i], 3);
  }
}

static void ui_known(TFT_eSPI &tft, const char *name, const char *score) {
  tft.fillScreen(KNOWN_BG);
  px_frame(tft, UI_RGB(60, 220, 110), UI_RGB(24, 110, 60));
  px_text(tft, "PERSONA DETECTADA", 160, 14, 2, UI_RGB(150, 255, 170), UI_RGB(4, 20, 12));
  PX_SPRITE(tft, HAPPY, 120, 36, 5);
  PX_SPRITE(tft, CHECK, 190, 92, 3);

  char nm[25];                              // maximo 24 caracteres (tamano de fuente 2 como minimo)
  ui_clean(name, nm, sizeof(nm));
  int len = (int)strlen(nm);
  if (len == 0) { strcpy(nm, "?"); len = 1; }
  int size = 296 / (6 * len);
  if (size > 4) size = 4;
  if (size < 1) size = 1;
  px_text(tft, nm, 160, 128 + (4 - size) * 4, size, UI_RGB(255, 255, 255), UI_RGB(10, 70, 40));

  // barra de similitud: 20 bloques
  float sc = score ? (float)atof(score) : 0.0f;
  if (sc < 0) sc = 0;
  if (sc > 1) sc = 1;
  int filled = (int)(sc * 20 + 0.5f);
  for (int i = 0; i < 20; i++)
    tft.fillRect(21 + i * 14, 174, 12, 14, i < filled ? UI_RGB(80, 255, 120) : UI_RGB(20, 70, 50));
  char buf[32];
  strcpy(buf, "SIMILITUD ");
  if (score) strncat(buf, score, 10);
  px_text(tft, buf, 160, 198, 2, UI_RGB(150, 255, 170), 0xFFFF);
  ui_known_sparkles(tft, 0);
}

static void ui_known_tick(TFT_eSPI &tft, uint32_t now) {
  static uint32_t last = 0xFFFFFFFF;
  uint32_t f = now / 300;
  if (f == last) return;
  last = f;
  ui_known_sparkles(tft, f);
}
