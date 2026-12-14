/*
  Nucleo de reconocimiento del Wio Terminal (sin dependencias de Arduino: se prueba en el PC).

  Recibe las lineas JSON que el Grove envia por UART (evento INVOKE con el campo "embedding"),
  decodifica el vector (512 int8 en base64), lo compara contra las plantillas de las personas
  registradas (coseno) y decide con suavizado temporal.

    fc_parse_event()   linea JSON -> vector normalizado + si hay cara
    FcDb               hasta FC_MAX_PEOPLE personas; cada una guarda la SUMA de sus vectores
                       (la plantilla es esa suma normalizada)
    fc_match()         mejor persona, su puntaje y el de la segunda
    FcTracker          exige varios frames seguidos antes de cambiar lo que se muestra
*/
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define FC_DIM          512
#define FC_MAX_PEOPLE   8
#define FC_NAME_LEN     16

// ------------------------------------------------------------------ decodificacion de eventos
struct FcEvent {
  bool is_event;        // la linea es un evento INVOKE
  bool face;            // el Grove reporta una cara (caja con ancho > 0) o un embedding valido
  bool valid;           // hay embedding valido
  float v[FC_DIM];      // embedding normalizado (solo si valid)
};

static int fc_b64val(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

// Decodifica base64 en out (hasta max bytes). Devuelve cuantos bytes salieron, o -1 si hay un caracter invalido.
static int fc_b64decode(const char *s, size_t n, uint8_t *out, int max) {
  int o = 0;
  uint32_t acc = 0;
  int bits = 0;
  for (size_t i = 0; i < n; i++) {
    if (s[i] == '=') break;
    int d = fc_b64val(s[i]);
    if (d < 0) return -1;
    acc = (acc << 6) | (uint32_t)d;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (o >= max) return -1;
      out[o++] = (uint8_t)((acc >> bits) & 0xFF);
    }
  }
  return o;
}

// entero que sigue a la clave (p. ej. "\"valid\": "); devuelve false si no la encuentra
static bool fc_find_int(const char *s, const char *key, long *val) {
  const char *p = strstr(s, key);
  if (!p) return false;
  p += strlen(key);
  *val = strtol(p, NULL, 10);
  return true;
}

// line debe terminar en '\0'
static int fc_parse_event(const char *line, FcEvent *ev) {
  ev->is_event = false;
  ev->face = false;
  ev->valid = false;
  if (!strstr(line, "\"name\": \"INVOKE\"")) return 0;
  ev->is_event = true;

  const char *emb = strstr(line, "\"embedding\": {");
  if (emb) {
    long valid = 0, zp = 0;
    unsigned long sbits = 0;
    const char *p;
    if (fc_find_int(emb, "\"valid\": ", &valid) && valid == 1 &&
        fc_find_int(emb, "\"zp\": ", &zp) && (p = strstr(emb, "\"scale_bits\": ")) != NULL) {
      sbits = strtoul(p + 14, NULL, 10);
      const char *d = strstr(emb, "\"data_b64\": \"");
      if (d) {
        d += 13;
        const char *e = strchr(d, '"');
        uint8_t raw[FC_DIM + 4];
        if (e && fc_b64decode(d, (size_t)(e - d), raw, sizeof(raw)) == FC_DIM) {
          uint32_t bits = (uint32_t)sbits;
          float scale;
          memcpy(&scale, &bits, sizeof(scale));
          float norm = 0.0f;
          for (int i = 0; i < FC_DIM; i++) {
            float x = ((float)(int8_t)raw[i] - (float)zp) * scale;
            ev->v[i] = x;
            norm += x * x;
          }
          if (norm > 1e-12f) {
            float inv = 1.0f / sqrtf(norm);
            for (int i = 0; i < FC_DIM; i++) ev->v[i] *= inv;
            ev->valid = true;
          }
        }
      }
    }
  }
  // caja de cara: "fm_points": [[[x, y, w, h, score, ...
  const char *fp = strstr(line, "\"fm_points\": [[[");
  if (fp) {
    long x, y, w = 0;
    char *q;
    x = strtol(fp + 16, &q, 10);
    y = strtol(q + 1, &q, 10);
    w = strtol(q + 1, &q, 10);
    (void)x; (void)y;
    ev->face = (w > 0);
  }
  if (ev->valid) ev->face = true;
  return 1;
}

// Vector int8 crudo (lo que entrega el Grove por I2C) -> vector normalizado
static bool fc_from_raw(const int8_t *raw, float scale, int zp, FcEvent *ev) {
  float norm = 0.0f;
  for (int i = 0; i < FC_DIM; i++) {
    float x = ((float)raw[i] - (float)zp) * scale;
    ev->v[i] = x;
    norm += x * x;
  }
  ev->is_event = true;
  ev->valid = false;
  if (norm > 1e-12f) {
    float inv = 1.0f / sqrtf(norm);
    for (int i = 0; i < FC_DIM; i++) ev->v[i] *= inv;
    ev->valid = true;
  }
  ev->face = true;
  return ev->valid;
}

// ------------------------------------------------------------------ base de personas
struct FcPerson {
  bool used;
  char name[FC_NAME_LEN];
  int n;                    // muestras sumadas
  float sum[FC_DIM];        // suma de vectores normalizados
  float inv_norm;           // 1/||sum||
};

struct FcDb {
  FcPerson p[FC_MAX_PEOPLE];
};

static void fc_db_clear_person(FcDb *db, int i) {
  memset(&db->p[i], 0, sizeof(FcPerson));
}

static void fc_db_init(FcDb *db, const char *const *names) {
  memset(db, 0, sizeof(FcDb));
  for (int i = 0; i < FC_MAX_PEOPLE; i++) {
    strncpy(db->p[i].name, names[i], FC_NAME_LEN - 1);
  }
}

static void fc_person_update_norm(FcPerson *p) {
  float s = 0;
  for (int i = 0; i < FC_DIM; i++) s += p->sum[i] * p->sum[i];
  p->inv_norm = (s > 1e-12f) ? 1.0f / sqrtf(s) : 0.0f;
  p->used = (p->n > 0 && p->inv_norm > 0);
}

static void fc_enroll_add(FcDb *db, int i, const float *v) {
  FcPerson *p = &db->p[i];
  for (int k = 0; k < FC_DIM; k++) p->sum[k] += v[k];
  p->n++;
  fc_person_update_norm(p);
}

static void fc_enroll_reset(FcDb *db, int i) {
  char keep[FC_NAME_LEN];
  memcpy(keep, db->p[i].name, FC_NAME_LEN);
  fc_db_clear_person(db, i);
  memcpy(db->p[i].name, keep, FC_NAME_LEN);
}

static int fc_people_count(const FcDb *db) {
  int c = 0;
  for (int i = 0; i < FC_MAX_PEOPLE; i++) c += db->p[i].used ? 1 : 0;
  return c;
}

// mejor persona y la segunda; best_idx = -1 si no hay nadie registrado
static void fc_match(const FcDb *db, const float *v, int *best_idx, float *best, float *second) {
  *best_idx = -1;
  *best = -1.0f;
  *second = -1.0f;
  for (int i = 0; i < FC_MAX_PEOPLE; i++) {
    const FcPerson *p = &db->p[i];
    if (!p->used) continue;
    float d = 0;
    for (int k = 0; k < FC_DIM; k++) d += v[k] * p->sum[k];
    d *= p->inv_norm;
    if (d > *best) {
      *second = *best;
      *best = d;
      *best_idx = i;
    } else if (d > *second) {
      *second = d;
    }
  }
}

// ------------------------------------------------------------------ decision con suavizado
enum FcShown { FC_SHOW_NONE = 0, FC_SHOW_FACELESS, FC_SHOW_KNOWN, FC_SHOW_UNKNOWN };

struct FcTracker {
  float thr;        // puntaje minimo (coseno con la plantilla)
  float margin;     // ventaja minima sobre la segunda persona (si hay mas de una)
  int need;         // frames seguidos para cambiar lo mostrado
  // estado
  FcShown shown;
  int shown_idx;
  float shown_score;
  FcShown cand;
  int cand_idx;
  int cand_count;
};

static void fc_tracker_init(FcTracker *t, float thr, float margin, int need) {
  memset(t, 0, sizeof(*t));
  t->thr = thr;
  t->margin = margin;
  t->need = need;
  t->shown = FC_SHOW_NONE;
  t->shown_idx = -1;
  t->cand_idx = -1;
}

// Devuelve true si lo mostrado cambio (estado o persona). Tambien actualiza shown_score en cada frame valido.
static bool fc_tracker_feed(FcTracker *t, const FcDb *db, const FcEvent *ev) {
  FcShown c;
  int idx = -1;
  float best = -1, second = -1;
  if (!ev->valid) {
    c = FC_SHOW_FACELESS;
  } else {
    fc_match(db, ev->v, &idx, &best, &second);
    bool ok = (idx >= 0) && (best >= t->thr) && (second < 0 || best - second >= t->margin);
    c = ok ? FC_SHOW_KNOWN : FC_SHOW_UNKNOWN;
    if (!ok) idx = -1;
    if (c == t->shown && idx == t->shown_idx) t->shown_score = best;
  }
  if (c == t->cand && idx == t->cand_idx) {
    if (t->cand_count < 1000) t->cand_count++;
  } else {
    t->cand = c;
    t->cand_idx = idx;
    t->cand_count = 1;
  }
  if (t->cand_count >= t->need && (t->shown != c || t->shown_idx != idx)) {
    t->shown = c;
    t->shown_idx = idx;
    t->shown_score = best;
    return true;
  }
  return false;
}
