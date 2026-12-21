/*
  Wio Terminal - Smart Lock (face recognition + Wi-Fi events)
  ==========================================================================
  The Grove Vision AI Module V2 computes a 512-value face embedding on its NPU and serves it over
  I2C (slave address 0x62). This sketch reads that vector, compares it against the people enrolled
  on the Wio, shows the result on screen, and reports EVENTS over Wi-Fi to the Smart Lock server
  running on a PC (folder C4_/server). Images and embedding vectors never leave the Wio.

  Camera firmware required: tflm_fd_fm + C3c/C3d patches + Apply_c4.py (I2C slave 0x62).

  WIRING
    Wio I2C port (left Grove port: SDA = PA17, SCL = PA16) <-> camera Grove I2C (SDA, SCL, GND).
    Power: each board from its own USB-C, or the camera from the Wio's 5 V header pin
    (never both supplies at once). A USB power bank on the Wio makes it portable.

  FIRST TIME (see C4_/README_C4.md)
    1. Update the RTL8720DN Wi-Fi firmware of the Wio (one time).
    2. On the PC (folder C4_/server): python make_cert.py   -> creates server_ca.h and the token.
    3. Put your hotspot name/password in secrets.h (next to this file; never commit it).
    4. Start the server, join the same hotspot with the PC, upload this sketch.

  CONNECTION LIGHT (top-right corner of every screen)
    green = the server answered in the last 15 s, red = not connected.

  CONTROLS: the 5-way joystick only (the Wio can sit in a case that hides the three top buttons)
    Detection screen: PRESS = open the enrollment menu     UP / DOWN = threshold +0.01 / -0.01
    Enrollment menu:  LEFT / RIGHT = choose person         PRESS = start (about 20 samples, face the camera)
                      HOLD PRESS 1.5 s = delete that person     UP or DOWN = exit
                      Without any input for 3 s the Detection screen comes back.
    While sampling:   PRESS or UP = cancel

  FROM THE WEB PAGE (served by the PC)
    Rename or delete an enrolled user. The change reaches the Wio within a few seconds.
    Enrollment is only possible here on the Wio (the person must stand in front of the camera).

  STORAGE
    microSD card, file /fcdb.bin (people, names and threshold, ~16 KB). Format FCDB0002 stores the
    names; older FCDB0001 files are still read (names become "User N"). Without a card everything
    works, but enrolled people are forgotten at power-off.

  REQUIREMENTS
    Board package "Seeed SAMD Boards", board "Seeed Wio Terminal".
    Libraries: Seeed_Arduino_LCD (TFT_eSPI), Seeed_Arduino_FS, Seeed_Arduino_rpcWiFi,
    Seeed_Arduino_rpcUnified, Seeed_Arduino_mbedtls, Seeed_Arduino_SFUD.
    To build without SD support, set USE_SD to 0 below.
*/
#include <Wire.h>
#include <TFT_eSPI.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <Servo.h>

#ifndef USE_SD
#define USE_SD 1
#endif
#if USE_SD
#include <Seeed_FS.h>
#include "SD/Seeed_SD.h"
#endif

#include "smartlock_events.h"

// ====================================================================== configuration
#define CAM_ADDR      0x62
#define I2C_HZ        100000       // can be raised to 400000 once the link is stable
#define WAIT_MS       5            // pause between the command and the read
#define PART          128          // the vector is read in 4 parts (Wire RX buffer is 256 bytes)
#define PARTS         4
#define VEC_SCALE     0.025761f    // output quantization of the model (scale)
#define VEC_ZP        (-10)        // output quantization of the model (zero point)

#define POLL_MS       100          // camera status poll period
#define CAM_STALL_MS  3000         // frame counter frozen this long -> camera lost
#define CAM_FAILS     5            // consecutive I2C failures -> camera lost
#define FACELESS_MS   1200         // no face for this long -> NO FACE
#define TRK_MARGIN    0.04f        // minimum lead over the second-best person
#define TRK_NEED      3            // consecutive vectors needed to change what is shown
#define THR_DEFAULT   0.29f        // cosine threshold (reference value, calibrate on site)
#define THR_MIN       0.05f
#define THR_MAX       0.90f
#define ENROLL_N      20           // samples per person
#define ENROLL_TIMEOUT_MS 60000
#define SELECT_TIMEOUT_MS 5000       // menu without any joystick input for this long -> Detection screen
#define HOLD_DELETE_MS    1500
#define DB_PATH       "/fcdb.bin"
#ifndef HEARTBEAT_MS
#define HEARTBEAT_MS  60000        // heartbeat event period
#endif
#define FPS_WINDOW_MS 2000         // frame-rate measurement window
#define LIGHT_X       305          // connection light: 8x8 square (+1 px outline), top-right corner
#define LIGHT_Y       7

#define FC_DIM        512
#define FC_MAX_PEOPLE 8
#define FC_NAME_LEN   16

#define SERVO_PIN     D0

static const char *const PERSON_NAMES[FC_MAX_PEOPLE] = {
  "User 1", "User 2", "User 3", "User 4",
  "User 5", "User 6", "User 7", "User 8"
};

// ====================================================================== sprites
// Generated by gen_sprites.py. One byte per pixel: 0 = transparent, 1..n = index into the
// sprite's RGB565 palette.
#define SPR_CAM_W 16
#define SPR_CAM_H 12
static const uint16_t SPR_CAM_PAL[] = {0x0000, 0x0863, 0x6BD1, 0xB5F9, 0x2B7C, 0xFFFF, 0xF9E7};
static const uint8_t SPR_CAM[192] = {
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
  0,0,0,0,0,1,1,1,1,1,0,0,0,0,0,0,
  0,0,0,0,1,2,2,2,2,2,1,0,0,0,0,0,
  0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,
  0,1,3,3,3,3,3,3,3,3,3,3,6,6,1,0,
  0,1,3,3,1,1,1,1,1,1,3,3,3,3,1,0,
  0,1,3,1,4,4,4,4,4,4,1,3,3,3,1,0,
  0,1,3,1,4,5,4,4,4,4,1,3,3,3,1,0,
  0,1,3,1,4,4,4,4,4,4,1,3,3,3,1,0,
  0,1,3,3,1,1,1,1,1,1,3,3,3,3,1,0,
  0,1,2,2,2,2,2,2,2,2,2,2,2,2,1,0,
  0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,
};

#define SPR_SPY_W 16
#define SPR_SPY_H 16
static const uint16_t SPR_SPY_PAL[] = {0x0000, 0x0841, 0x7946, 0xEDF2, 0xFFFF};
static const uint8_t SPR_SPY[256] = {
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
  0,0,0,0,0,1,1,1,1,1,1,0,0,0,0,0,
  0,0,0,0,1,2,2,2,2,2,2,1,0,0,0,0,
  0,0,0,0,1,2,2,2,2,2,2,1,0,0,0,0,
  0,0,1,1,1,1,1,1,1,1,1,1,1,1,0,0,
  0,1,2,2,2,2,2,2,2,2,2,2,2,2,1,0,
  0,0,1,1,1,1,1,1,1,1,1,1,1,1,0,0,
  0,0,0,0,1,3,3,3,3,3,3,1,0,0,0,0,
  0,0,0,1,3,3,3,3,3,3,3,3,1,0,0,0,
  0,0,0,1,1,1,1,1,1,1,1,1,1,0,0,0,
  0,0,0,1,1,4,1,1,1,1,4,1,1,0,0,0,
  0,0,0,1,3,3,1,1,1,1,3,3,1,0,0,0,
  0,0,0,1,3,3,3,1,1,3,3,3,1,0,0,0,
  0,0,0,0,1,3,3,3,3,3,3,1,0,0,0,0,
  0,0,0,0,0,1,1,1,1,1,1,0,0,0,0,0,
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
};

#define SPR_HAPPY_W 16
#define SPR_HAPPY_H 16
static const uint16_t SPR_HAPPY_PAL[] = {0x0000, 0x18A1, 0xFEA8, 0xFC0D};
static const uint8_t SPR_HAPPY[256] = {
  0,0,0,0,0,1,1,1,1,1,1,0,0,0,0,0,
  0,0,0,1,1,2,2,2,2,2,2,1,1,0,0,0,
  0,0,1,2,2,2,2,2,2,2,2,2,2,1,0,0,
  0,1,2,2,2,2,2,2,2,2,2,2,2,2,1,0,
  0,1,2,2,1,1,2,2,2,2,1,1,2,2,1,0,
  1,2,2,2,1,1,2,2,2,2,1,1,2,2,2,1,
  1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,
  1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,
  1,2,3,3,2,2,2,2,2,2,2,2,3,3,2,1,
  1,2,2,2,1,2,2,2,2,2,2,1,2,2,2,1,
  0,1,2,2,2,1,1,1,1,1,1,2,2,2,1,0,
  0,1,2,2,2,2,1,1,1,1,2,2,2,2,1,0,
  0,0,1,2,2,2,2,2,2,2,2,2,2,1,0,0,
  0,0,0,1,1,2,2,2,2,2,2,1,1,0,0,0,
  0,0,0,0,0,1,1,1,1,1,1,0,0,0,0,0,
  0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
};

#define SPR_CHECK_W 10
#define SPR_CHECK_H 10
static const uint16_t SPR_CHECK_PAL[] = {0x0000, 0x0142, 0x3E8C, 0xFFFF};
static const uint8_t SPR_CHECK[100] = {
  0,0,1,1,1,1,1,1,0,0,
  0,1,2,2,2,2,2,2,1,0,
  1,2,2,2,2,2,2,3,2,1,
  1,2,2,2,2,2,3,3,2,1,
  1,2,3,2,2,3,3,2,2,1,
  1,2,3,3,3,3,2,2,2,1,
  1,2,2,3,3,2,2,2,2,1,
  1,2,2,2,2,2,2,2,2,1,
  0,1,2,2,2,2,2,2,1,0,
  0,0,1,1,1,1,1,1,0,0,
};

#define SPR_SPARK_W 5
#define SPR_SPARK_H 5
static const uint16_t SPR_SPARK_PAL[] = {0x0000, 0xFFFF, 0xFF92};
static const uint8_t SPR_SPARK[25] = {
  0,0,1,0,0,
  0,1,2,1,0,
  1,2,2,2,1,
  0,1,2,1,0,
  0,0,1,0,0,
};

#define SPR_QMARK_W 7
#define SPR_QMARK_H 9
static const uint16_t SPR_QMARK_PAL[] = {0x0000, 0xFFFF};
static const uint8_t SPR_QMARK[63] = {
  0,1,1,1,1,1,0,
  1,1,0,0,0,1,1,
  0,0,0,0,0,1,1,
  0,0,0,0,1,1,0,
  0,0,0,1,1,0,0,
  0,0,0,1,1,0,0,
  0,0,0,0,0,0,0,
  0,0,0,1,1,0,0,
  0,0,0,1,1,0,0,
};

#define SPR_GHOST_W 14
#define SPR_GHOST_H 16
static const uint16_t SPR_GHOST_PAL[] = {0x0000, 0x7C74, 0x1946};
static const uint8_t SPR_GHOST[224] = {
  0,0,0,0,0,0,1,0,1,0,0,0,0,0,
  0,0,0,1,0,2,2,2,2,1,0,0,0,0,
  0,0,0,0,2,2,2,2,2,2,1,0,0,0,
  0,0,0,2,2,2,2,2,2,2,2,1,0,0,
  0,0,1,2,2,2,2,2,2,2,2,0,0,0,
  0,0,0,2,2,2,2,2,2,2,2,1,0,0,
  0,0,1,2,2,2,2,2,2,2,2,0,0,0,
  0,0,0,1,2,2,2,2,2,2,0,0,0,0,
  0,0,0,0,1,0,2,2,1,0,0,0,0,0,
  0,0,0,0,0,0,0,1,0,0,0,0,0,0,
  0,0,0,0,0,0,2,2,1,0,0,0,0,0,
  0,0,0,0,0,1,2,2,0,0,0,0,0,0,
  0,0,1,0,1,2,2,2,2,0,1,0,0,0,
  0,1,2,2,2,2,2,2,2,2,2,2,0,0,
  1,2,2,2,2,2,2,2,2,2,2,2,2,0,
  0,1,0,1,0,1,0,1,0,1,0,1,0,1,
};

// ====================================================================== types
// (all types come before any function so the Arduino prototype generator sees them)

// A received embedding, normalized to unit length.
struct FcEvent {
  bool valid;           // true when v holds a usable vector
  float v[FC_DIM];
};

// One enrolled person: the SUM of their normalized vectors (the template is that sum, normalized).
struct FcPerson {
  bool used;
  char name[FC_NAME_LEN];
  int n;                // samples added
  float sum[FC_DIM];
  float inv_norm;       // 1 / ||sum||
};

struct FcDb {
  FcPerson p[FC_MAX_PEOPLE];
};

enum FcShown { FC_SHOW_NONE = 0, FC_SHOW_FACELESS, FC_SHOW_KNOWN, FC_SHOW_UNKNOWN };

// Temporal smoothing: the result must repeat `need` times before the screen changes.
struct FcTracker {
  float thr;
  float margin;
  int need;
  FcShown shown;
  int shown_idx;
  float shown_score;
  FcShown cand;
  int cand_idx;
  int cand_count;
};

enum Mode { M_RUN, M_SELECT, M_ENROLL, M_MSG };
enum Shown { S_WAITING, S_NO_FACE, S_KNOWN, S_UNKNOWN };

struct Btn { uint8_t pin; bool down; uint32_t since; bool fired; };

// SD file layout (kept identical to the Spanish sketch)
struct DbHeader { char magic[8]; float thr; uint32_t reserved; };
struct DbRec { uint8_t used; uint8_t pad[3]; int32_t n; float sum[FC_DIM]; };                    // FCDB0001
struct DbRec2 { uint8_t used; uint8_t pad[3]; int32_t n; char name[FC_NAME_LEN]; float sum[FC_DIM]; };  // FCDB0002

// Statistics of one presence (from "face appeared" to "face left"), for the face_left event.
struct Presence { uint32_t startMs; float sum; float minScore; int n; };

// ====================================================================== globals
TFT_eSPI tft;
Servo lockServo;

static FcDb db;
static FcTracker trk;
static FcEvent ev;
static int8_t vec[FC_DIM];
static float thr = THR_DEFAULT;
static bool sdOk = false;

static Mode mode = M_RUN;
static Shown shown = S_WAITING;
static int shownIdx = -1;
static char scoreTxt[12] = "";

// camera link
static uint8_t g_rcmd = 0;
static int camFails = 0;
static uint32_t lastPoll = 0, lastFramesMs = 0, lastFrames = 0xFFFFFFFF, lastSeq = 0xFFFFFFFF;
static uint32_t lastFaceMs = 0;
static bool camLive = false;

// enrollment
static int selIdx = 0;
static int enrollIdx = 0, enrollN = 0;
static float enrollSum[FC_DIM];
static uint32_t modeSince = 0, msgUntil = 0;

// buttons
static Btn bU = {WIO_5S_UP, false, 0, false}, bD = {WIO_5S_DOWN, false, 0, false};
static Btn bL = {WIO_5S_LEFT, false, 0, false}, bR = {WIO_5S_RIGHT, false, 0, false}, bP = {WIO_5S_PRESS, false, 0, false};
static bool pArmed = false, pPrev = false;   // PRESS went down while the menu was open / was down on the last pass

// threshold overlay
static uint32_t thrShownUntil = 0;
static bool thrDirty = false;

// Smart Lock: events, statistics, connection light
static EventQueue eq;
static Presence pres;
static uint32_t i2cErrors = 0;
static bool camReported = false;               // last camera state announced as an event
static float camFps = 0;
static uint32_t fpsT0 = 0, fpsF0 = 0xFFFFFFFF;
static uint32_t hbMs = 0;
static uint32_t uiEpoch = 0, lightEpoch = 0xFFFFFFFF;   // uiEpoch changes whenever a screen is (re)drawn
static int8_t lightLast = -1;
static uint32_t doneCmd[4] = {0, 0, 0, 0};              // last applied command ids (ring of 4)
static uint8_t doneCmdN = 0;

// hooks used by smartlock_net.h
static int buildSnapshot(char *out, int max, uint32_t seq, uint32_t t);
static void onServerCommand(const SrvCmd *c);
static bool netMayConnect();
static bool netMayJoin();
static void emitScreen();
static void netConfirmCommand(uint32_t id);

#define EV0(name)          eq_push(&eq, EK_NORMAL, millis(), name, NULL)
#define EVF(name, ...)     eq_push(&eq, EK_NORMAL, millis(), name, __VA_ARGS__)
#define EVH(...)           eq_push(&eq, EK_HEARTBEAT, millis(), "heartbeat", __VA_ARGS__)

// ---- Network switches: remove the // of a line to use it (they must stay ABOVE the include) ----
// #define SMARTLOCK_NET 0      // no Wi-Fi at all: to check that recognition is fast without the network
// #define SMARTLOCK_TLS 2      // default is 0 = plain HTTP (no certificates). 1/2 = HTTPS: server needs SMARTLOCK_HTTPS=1
// #define SERVER_HOST "192.168.43.10"   // PC address, used only if the beacon is never heard
#include "smartlock_net.h"

// ====================================================================== recognition core
// int8 vector from the camera -> dequantized, unit-length vector
static bool fc_from_raw(const int8_t *raw, float scale, int zp, FcEvent *e) {
  float norm = 0.0f;
  for (int i = 0; i < FC_DIM; i++) {
    float x = ((float)raw[i] - (float)zp) * scale;
    e->v[i] = x;
    norm += x * x;
  }
  e->valid = false;
  if (norm > 1e-12f) {
    float inv = 1.0f / sqrtf(norm);
    for (int i = 0; i < FC_DIM; i++) e->v[i] *= inv;
    e->valid = true;
  }
  return e->valid;
}

static void fc_db_init(FcDb *d) {
  memset(d, 0, sizeof(FcDb));
  for (int i = 0; i < FC_MAX_PEOPLE; i++) strncpy(d->p[i].name, PERSON_NAMES[i], FC_NAME_LEN - 1);
}

static void fc_person_update_norm(FcPerson *p) {
  float s = 0;
  for (int i = 0; i < FC_DIM; i++) s += p->sum[i] * p->sum[i];
  p->inv_norm = (s > 1e-12f) ? 1.0f / sqrtf(s) : 0.0f;
  p->used = (p->n > 0 && p->inv_norm > 0);
}

static void fc_enroll_reset(FcDb *d, int i) {
  char keep[FC_NAME_LEN];
  memcpy(keep, d->p[i].name, FC_NAME_LEN);
  memset(&d->p[i], 0, sizeof(FcPerson));
  memcpy(d->p[i].name, keep, FC_NAME_LEN);
}

static int fc_people_count(const FcDb *d) {
  int c = 0;
  for (int i = 0; i < FC_MAX_PEOPLE; i++) c += d->p[i].used ? 1 : 0;
  return c;
}

// best person and runner-up; best_idx = -1 when nobody is enrolled
static void fc_match(const FcDb *d, const float *v, int *best_idx, float *best, float *second) {
  *best_idx = -1;
  *best = -1.0f;
  *second = -1.0f;
  for (int i = 0; i < FC_MAX_PEOPLE; i++) {
    const FcPerson *p = &d->p[i];
    if (!p->used) continue;
    float s = 0;
    for (int k = 0; k < FC_DIM; k++) s += v[k] * p->sum[k];
    s *= p->inv_norm;
    if (s > *best) { *second = *best; *best = s; *best_idx = i; }
    else if (s > *second) { *second = s; }
  }
}

static void fc_tracker_init(FcTracker *t, float threshold, float margin, int need) {
  memset(t, 0, sizeof(*t));
  t->thr = threshold;
  t->margin = margin;
  t->need = need;
  t->shown = FC_SHOW_NONE;
  t->shown_idx = -1;
  t->cand_idx = -1;
}

// Returns true when what should be shown changed (state or person).
static bool fc_tracker_feed(FcTracker *t, const FcDb *d, const FcEvent *e) {
  FcShown c;
  int idx = -1;
  float best = -1, second = -1;
  if (!e->valid) {
    c = FC_SHOW_FACELESS;
  } else {
    fc_match(d, e->v, &idx, &best, &second);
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

// ====================================================================== pixel-art UI
#define UI_RGB(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define PX_SPRITE(NAME, x, y, sc) \
  px_sprite(SPR_##NAME, SPR_##NAME##_W, SPR_##NAME##_H, SPR_##NAME##_PAL, x, y, sc)

static void px_sprite(const uint8_t *s, int w, int h, const uint16_t *pal, int x, int y, int sc) {
  for (int j = 0; j < h; j++) {
    int i = 0;
    while (i < w) {
      uint8_t c = s[j * w + i];
      if (c == 0) { i++; continue; }
      int k = i;
      while (k + 1 < w && s[j * w + k + 1] == c) k++;      // merge equal pixels in the row
      tft.fillRect(x + i * sc, y + j * sc, (k - i + 1) * sc, sc, pal[c]);
      i = k + 1;
    }
  }
}

// text centred on cx, with a hard 2 px shadow (retro game look); shadow 0xFFFF = none
static void px_text(const char *s, int cx, int y, int size, uint16_t col, uint16_t shadow) {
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

// two-colour 4 px frame
static void px_frame(uint16_t outer, uint16_t inner) {
  tft.fillRect(0, 0, 320, 2, outer);   tft.fillRect(0, 238, 320, 2, outer);
  tft.fillRect(0, 0, 2, 240, outer);   tft.fillRect(318, 0, 2, 240, outer);
  tft.fillRect(2, 2, 316, 2, inner);   tft.fillRect(2, 236, 316, 2, inner);
  tft.fillRect(2, 2, 2, 236, inner);   tft.fillRect(316, 2, 2, 236, inner);
}

// four viewfinder corners
static void px_brackets(int x0, int y0, int x1, int y1, int arm, int t, uint16_t c) {
  tft.fillRect(x0, y0, arm, t, c);           tft.fillRect(x0, y0, t, arm, c);
  tft.fillRect(x1 - arm, y0, arm, t, c);     tft.fillRect(x1 - t, y0, t, arm, c);
  tft.fillRect(x0, y1 - t, arm, t, c);       tft.fillRect(x0, y1 - arm, t, arm, c);
  tft.fillRect(x1 - arm, y1 - t, arm, t, c); tft.fillRect(x1 - t, y1 - arm, t, arm, c);
}

// Upper-case ASCII copy (font 1 has no accents); accented UTF-8 letters become plain letters.
static void ui_clean(const char *in, char *out, int max) {
  int n = 0;
  for (const unsigned char *p = (const unsigned char *)in; *p && n < max - 1; p++) {
    char c = 0;
    if (*p == 0xC3 && p[1]) {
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

// ---------------------------------------------------------------------- connection light
// Drawn last, on top of every screen. Redrawn only when its colour changes or a screen was redrawn.
static void lightTick(uint32_t now) {
  int8_t st = netLightOn(now) ? 1 : 0;
  if (st == lightLast && uiEpoch == lightEpoch) return;
  lightLast = st;
  lightEpoch = uiEpoch;
  tft.fillRect(LIGHT_X - 1, LIGHT_Y - 1, 10, 10, UI_RGB(8, 10, 20));
  tft.fillRect(LIGHT_X, LIGHT_Y, 8, 8, st ? UI_RGB(60, 220, 110) : UI_RGB(255, 75, 92));
}

// ---------------------------------------------------------------------- 1. WAITING FOR CAMERA
static const uint16_t WAIT_BG = UI_RGB(14, 22, 48);

static void ui_waiting_dyn(uint32_t frame) {
  // blinking camera LED and three loading dots
  tft.fillRect(112 + 12 * 6, 44 + 4 * 6, 12, 6, ((frame / 2) % 2) ? UI_RGB(255, 60, 60) : UI_RGB(90, 20, 30));
  int active = frame % 4;
  for (int i = 0; i < 3; i++)
    tft.fillRect(131 + i * 24, 196, 10, 10, i < active ? UI_RGB(120, 190, 255) : UI_RGB(34, 52, 100));
}

static void ui_waiting() {
  uiEpoch++;
  tft.fillScreen(WAIT_BG);
  px_frame(UI_RGB(70, 110, 220), UI_RGB(30, 50, 120));
  for (int i = 0; i < 14; i++)                                   // background stars
    tft.fillRect((i * 97 + 31) % 280 + 20, (i * 53 + 17) % 190 + 14, 3, 3, UI_RGB(60, 80, 150));
  PX_SPRITE(CAM, 112, 44, 6);
  px_text("WAITING FOR", 160, 128, 3, UI_RGB(220, 235, 255), UI_RGB(20, 40, 110));
  px_text("CAMERA", 160, 158, 3, UI_RGB(120, 190, 255), UI_RGB(20, 40, 110));
  ui_waiting_dyn(0);
}

static void ui_waiting_tick(uint32_t now) {
  static uint32_t last = 0xFFFFFFFF;
  uint32_t f = now / 350;
  if (f == last) return;
  last = f;
  ui_waiting_dyn(f);
}

// ---------------------------------------------------------------------- 2. NO FACE
static const uint16_t NOFACE_BG = UI_RGB(20, 26, 38);

static void ui_no_face() {
  uiEpoch++;
  tft.fillScreen(NOFACE_BG);
  px_frame(UI_RGB(70, 80, 100), UI_RGB(36, 44, 60));
  px_brackets(52, 22, 268, 178, 28, 6, UI_RGB(230, 235, 245));
  PX_SPRITE(GHOST, 118, 40, 6);
  px_text("NO FACE", 160, 192, 3, UI_RGB(200, 210, 225), UI_RGB(8, 10, 16));
}

static void ui_no_face_tick(uint32_t now) {
  static uint32_t last = 0xFFFFFFFF;
  uint32_t f = now / 600;
  if (f == last) return;
  last = f;
  px_brackets(52, 22, 268, 178, 28, 6, (f % 2) ? UI_RGB(230, 235, 245) : UI_RGB(70, 80, 100));
}

// ---------------------------------------------------------------------- 3. UNKNOWN
static const uint16_t UNK_BG = UI_RGB(48, 10, 18);

static void ui_unknown_bands(uint32_t frame) {
  uiEpoch++;                                  // the stripes cross the light: redraw it afterwards
  // scrolling "hazard" stripes at the top and bottom (off-screen pixels are clipped by the TFT)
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
}

static void ui_unknown(const char *score) {
  uiEpoch++;
  tft.fillScreen(UNK_BG);
  ui_unknown_bands(0);
  PX_SPRITE(SPY, 100, 22, 6);
  PX_SPRITE(QMARK, 222, 34, 5);
  px_text("UNKNOWN", 160, 130, 3, UI_RGB(255, 225, 225), UI_RGB(110, 10, 25));
  if (score && score[0]) {
    char buf[32];
    strcpy(buf, "SIMILARITY ");
    strncat(buf, score, 10);
    px_text(buf, 160, 170, 2, UI_RGB(255, 150, 150), 0xFFFF);
  }
  px_text("NOT ENROLLED", 160, 198, 2, UI_RGB(255, 200, 80), 0xFFFF);
}

static void ui_unknown_tick(uint32_t now) {
  static uint32_t lastBand = 0xFFFFFFFF, lastQ = 0xFFFFFFFF;
  uint32_t fb = now / 150, fq = now / 500;
  if (fb != lastBand) { lastBand = fb; ui_unknown_bands(fb); }
  if (fq != lastQ) {
    lastQ = fq;
    tft.fillRect(222, 34, 35, 45, UNK_BG);
    if (fq % 2) PX_SPRITE(QMARK, 222, 34, 5);
  }
}

// ---------------------------------------------------------------------- 4. PERSON DETECTED
static const uint16_t KNOWN_BG = UI_RGB(8, 38, 26);
static const int SPARK_X[3] = {88, 226, 96};
static const int SPARK_Y[3] = {50, 44, 100};

static void ui_known_sparkles(uint32_t frame) {
  for (int i = 0; i < 3; i++) {
    tft.fillRect(SPARK_X[i] - 3, SPARK_Y[i] - 3, 21, 21, KNOWN_BG);
    int phase = (frame + i) % 3;                      // 0 = off, 1 = small, 2 = large
    if (phase == 1) PX_SPRITE(SPARK, SPARK_X[i] + 3, SPARK_Y[i] + 3, 2);
    if (phase == 2) PX_SPRITE(SPARK, SPARK_X[i], SPARK_Y[i], 3);
  }
}

static void ui_known(const char *name, const char *score) {
  uiEpoch++;
  tft.fillScreen(KNOWN_BG);
  px_frame(UI_RGB(60, 220, 110), UI_RGB(24, 110, 60));
  px_text("PERSON DETECTED", 160, 14, 2, UI_RGB(150, 255, 170), UI_RGB(4, 20, 12));
  PX_SPRITE(HAPPY, 120, 36, 5);
  PX_SPRITE(CHECK, 190, 92, 3);

  char nm[25];                              // up to 24 characters (font size 2 at least)
  ui_clean(name, nm, sizeof(nm));
  int len = (int)strlen(nm);
  if (len == 0) { strcpy(nm, "?"); len = 1; }
  int size = 296 / (6 * len);
  if (size > 4) size = 4;
  if (size < 1) size = 1;
  px_text(nm, 160, 128 + (4 - size) * 4, size, UI_RGB(255, 255, 255), UI_RGB(10, 70, 40));

  // similarity bar: 20 blocks
  float sc = score ? (float)atof(score) : 0.0f;
  if (sc < 0) sc = 0;
  if (sc > 1) sc = 1;
  int filled = (int)(sc * 20 + 0.5f);
  for (int i = 0; i < 20; i++)
    tft.fillRect(21 + i * 14, 174, 12, 14, i < filled ? UI_RGB(80, 255, 120) : UI_RGB(20, 70, 50));
  char buf[32];
  strcpy(buf, "SIMILARITY ");
  if (score) strncat(buf, score, 10);
  px_text(buf, 160, 198, 2, UI_RGB(150, 255, 170), 0xFFFF);
  ui_known_sparkles(0);
}

static void ui_known_tick(uint32_t now) {
  static uint32_t last = 0xFFFFFFFF;
  uint32_t f = now / 300;
  if (f == last) return;
  last = f;
  ui_known_sparkles(f);
}

// ---------------------------------------------------------------------- enrollment screens
static void ui_select_draw() {
  uiEpoch++;
  tft.fillScreen(UI_RGB(14, 22, 48));
  px_frame(UI_RGB(90, 150, 255), UI_RGB(30, 60, 130));
  px_text("ENROLL PERSON", 160, 14, 2, UI_RGB(170, 200, 255), UI_RGB(4, 8, 20));
  char b[24];
  char nm[25];
  ui_clean(db.p[selIdx].name, nm, sizeof(nm));
  int size = (int)strlen(nm) <= 12 ? 4 : 2;
  px_text(nm, 160, 52, size, UI_RGB(255, 255, 255), UI_RGB(10, 30, 70));
  if (db.p[selIdx].used) snprintf(b, sizeof(b), "ENROLLED (%d)", (int)db.p[selIdx].n);
  else snprintf(b, sizeof(b), "EMPTY SLOT");
  px_text(b, 160, 106, 2, db.p[selIdx].used ? UI_RGB(255, 210, 90) : UI_RGB(120, 255, 160), 0xFFFF);
  px_text("LEFT/RIGHT: Select USER", 160, 146, 2, UI_RGB(170, 200, 255), 0xFFFF);
  px_text("PRESS: REGISTER | UP: EXIT", 160, 168, 2, UI_RGB(170, 200, 255), 0xFFFF);
  px_text("HOLD PRESS = DELETE", 160, 190, 2, UI_RGB(255, 140, 140), 0xFFFF);
  if (!sdOk) px_text("NO SD CARD: NOT SAVED AT POWER-OFF", 160, 218, 1, UI_RGB(255, 200, 80), 0xFFFF);
  emitScreen();
}

static void ui_enroll_draw() {
  uiEpoch++;
  tft.fillScreen(UI_RGB(14, 22, 48));
  px_frame(UI_RGB(255, 200, 60), UI_RGB(130, 90, 20));
  char nm[25], b[40];
  ui_clean(db.p[enrollIdx].name, nm, sizeof(nm));
  snprintf(b, sizeof(b), "ENROLLING %s", nm);
  px_text(b, 160, 14, 2, UI_RGB(255, 225, 140), UI_RGB(30, 20, 4));
  PX_SPRITE(CAM, 112, 50, 6);
  px_text("LOOK AT THE CAMERA", 160, 140, 2, UI_RGB(255, 255, 255), 0xFFFF);
  px_text("TURN YOUR HEAD SLIGHTLY", 160, 162, 2, UI_RGB(170, 200, 255), 0xFFFF);
  px_text("PRESS: CANCEL", 160, 216, 1, UI_RGB(255, 140, 140), 0xFFFF);
}

static void ui_enroll_bar() {
  int w = 296 / ENROLL_N;
  for (int i = 0; i < ENROLL_N; i++)
    tft.fillRect(12 + i * w, 188, w - 2, 14, i < enrollN ? UI_RGB(255, 200, 60) : UI_RGB(50, 44, 24));
}

static void ui_msg_draw(const char *l1, const char *l2, uint16_t col) {
  uiEpoch++;
  tft.fillScreen(UI_RGB(14, 22, 48));
  px_frame(col, UI_RGB(30, 40, 70));
  px_text(l1, 160, 90, 3, UI_RGB(255, 255, 255), UI_RGB(4, 8, 20));
  if (l2) px_text(l2, 160, 136, 2, col, 0xFFFF);
}

static char msgL1[24] = "", msgL2[26] = "";
static bool msgOk = false;

static void showMsg(const char *l1, const char *l2, uint16_t col, uint32_t ms) {
  ui_msg_draw(l1, l2, col);
  mode = M_MSG;
  msgUntil = millis() + ms;
  strncpy(msgL1, l1 ? l1 : "", sizeof(msgL1) - 1); msgL1[sizeof(msgL1) - 1] = 0;
  strncpy(msgL2, l2 ? l2 : "", sizeof(msgL2) - 1); msgL2[sizeof(msgL2) - 1] = 0;
  msgOk = (col == UI_RGB(120, 255, 160));
  emitScreen();
}

// What the Wio shows now, as a hidden event: the web page redraws the same screen with the same sprites.
// Only the newest unsent state is kept (EK_SCREEN). No image and no vector is ever sent, only names and scores.
static void jsSafe(char *t) { for (; *t; t++) if (*t == '"' || *t == '\\') *t = '_'; }

static void emitScreen() {
  static char last[150] = "";
  char b[150], nm[25];
  switch (mode) {
    case M_RUN:
      if (shown == S_KNOWN) {
        ui_clean(shownIdx >= 0 ? db.p[shownIdx].name : "?", nm, sizeof(nm)); jsSafe(nm);
        snprintf(b, sizeof(b), "\"screen\":\"known\",\"name\":\"%s\",\"score\":%s", nm, scoreTxt[0] ? scoreTxt : "0");
      } else if (shown == S_UNKNOWN) {
        snprintf(b, sizeof(b), "\"screen\":\"unknown\",\"score\":%s", scoreTxt[0] ? scoreTxt : "0");
      } else if (shown == S_NO_FACE) {
        snprintf(b, sizeof(b), "\"screen\":\"no_face\"");
      } else {
        snprintf(b, sizeof(b), "\"screen\":\"waiting\"");
      }
      break;
    case M_SELECT:
      ui_clean(db.p[selIdx].name, nm, sizeof(nm)); jsSafe(nm);
      snprintf(b, sizeof(b), "\"screen\":\"menu\",\"user\":%d,\"name\":\"%s\",\"enrolled\":%d,\"samples\":%d,\"sd\":%d",
               selIdx + 1, nm, db.p[selIdx].used ? 1 : 0, db.p[selIdx].used ? (int)db.p[selIdx].n : 0, sdOk ? 1 : 0);
      break;
    case M_ENROLL:
      ui_clean(db.p[enrollIdx].name, nm, sizeof(nm)); jsSafe(nm);
      snprintf(b, sizeof(b), "\"screen\":\"enrolling\",\"name\":\"%s\",\"n\":%d,\"of\":%d", nm, enrollN, ENROLL_N);
      break;
    default: {                                    // M_MSG
      char l1[24], l2[26];
      ui_clean(msgL1, l1, sizeof(l1)); jsSafe(l1);
      ui_clean(msgL2, l2, sizeof(l2)); jsSafe(l2);
      snprintf(b, sizeof(b), "\"screen\":\"message\",\"l1\":\"%s\",\"l2\":\"%s\",\"ok\":%d", l1, l2, msgOk ? 1 : 0);
    }
  }
  if (strcmp(b, last) == 0) return;               // nothing new
  strcpy(last, b);
  eq_push(&eq, EK_SCREEN, millis(), "screen_changed", "%s", b);
}

// ====================================================================== I2C link with the camera
// Command: [0x80, cmd, 0, 0]. Reply: [0x80, rcmd, lenLSB, lenMSB, payload..., sumLSB, sumMSB],
// where sum is the 16-bit byte sum of header + payload.
static bool camCmd(uint8_t cmd, uint8_t *payload, int plen) {
  Wire.beginTransmission(CAM_ADDR);
  Wire.write((uint8_t)0x80);
  Wire.write(cmd);
  Wire.write((uint8_t)0);
  Wire.write((uint8_t)0);
  if (Wire.endTransmission() != 0) return false;
  delay(WAIT_MS);
  int n = plen + 6;
  if (Wire.requestFrom((uint8_t)CAM_ADDR, (uint8_t)n) != n) return false;
  uint8_t h[4];
  for (int i = 0; i < 4; i++) h[i] = Wire.read();
  uint16_t sum = h[0] + h[1] + h[2] + h[3];
  for (int i = 0; i < plen; i++) { payload[i] = Wire.read(); sum += payload[i]; }
  uint16_t rx = Wire.read();
  rx |= (uint16_t)Wire.read() << 8;
  g_rcmd = h[1];
  return h[0] == 0x80 && (h[2] | (h[3] << 8)) == plen && rx == sum;
}

static uint32_t u32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

// Reads the 4 parts; all of them must carry the same sequence number.
static bool readVector(int8_t *v) {
  int seq5 = -1;
  for (int p = 1; p <= PARTS; p++) {
    if (!camCmd(p, (uint8_t *)v + (p - 1) * PART, PART)) { i2cErrors++; return false; }
    if ((g_rcmd & 7) != p) { i2cErrors++; return false; }
    int s = g_rcmd >> 3;
    if (seq5 < 0) seq5 = s;
    else if (s != seq5) return false;          // the vector changed mid-read (not an error)
  }
  return true;
}

// Announces camera_online / camera_lost once per change.
static void camTransition() {
  if (camLive && !camReported) {
    camReported = true;
    if (camFps > 0) EVF("camera_online", "\"fps\":%.1f", camFps);
    else EV0("camera_online");                   // frame rate not measured yet
  } else if (!camLive && camReported) {
    camReported = false;
    EVF("camera_lost", "\"reason\":\"%s\"", camFails >= CAM_FAILS ? "no_reply" : "frozen");
  }
}

// Polls the camera. Returns true when a new vector arrived (ev holds it, normalized).
// Status payload (cmd 0): seq u32, frames u32, valid u8, face u8, 2 padding bytes.
static bool cameraPoll(uint32_t now) {
  if (now - lastPoll < POLL_MS) return false;
  lastPoll = now;
  uint8_t st[12];
  if (!camCmd(0, st, 12)) {
    i2cErrors++;
    if (camFails < 100) camFails++;
    if (camFails >= CAM_FAILS) camLive = false;
    camTransition();
    return false;
  }
  camFails = 0;
  uint32_t seq = u32(st), frames = u32(st + 4);
  if (frames != lastFrames) { lastFrames = frames; lastFramesMs = now; }
  camLive = (now - lastFramesMs) < CAM_STALL_MS;
  if (fpsF0 == 0xFFFFFFFF || frames < fpsF0) { fpsF0 = frames; fpsT0 = now; }      // first reading / camera reboot
  else if (now - fpsT0 >= FPS_WINDOW_MS) {
    camFps = (frames - fpsF0) * 1000.0f / (float)(now - fpsT0);
    fpsF0 = frames;
    fpsT0 = now;
  }
  camTransition();
  bool valid = st[8], face = st[9];
  if (face) lastFaceMs = now;
  if (valid && face && seq != lastSeq) {
    if (readVector(vec)) {
      lastSeq = seq;
      fc_from_raw(vec, VEC_SCALE, VEC_ZP, &ev);
      return ev.valid;
    }
  }
  return false;
}
struct servoLock{
  bool _open;
  void open(){
    if(!_open) {
      lockServo.write(180);
      _open = true;
    }
  }
  void close(){
    if(_open) {
      lockServo.write(0);
      _open = false;
    }
  }
  servoLock(){
    _open = true;
    lockServo.write(180);
  }
};
servoLock cameraLock;

// ====================================================================== storage (SD card)
#if USE_SD
static DbRec2 rec2;                                // one record at a time (2 KB)

static void dbSave() {
  if (!sdOk) return;
  SD.remove(DB_PATH);
  File f = SD.open(DB_PATH, FILE_WRITE);
  if (!f) { Serial.println("SD: cannot open file for writing"); return; }
  DbHeader h;
  memcpy(h.magic, "FCDB0002", 8);
  h.thr = thr;
  h.reserved = 0;
  f.write((const uint8_t *)&h, sizeof(h));
  for (int i = 0; i < FC_MAX_PEOPLE; i++) {
    memset(&rec2, 0, sizeof(rec2));
    rec2.used = db.p[i].used ? 1 : 0;
    rec2.n = db.p[i].n;
    memcpy(rec2.name, db.p[i].name, FC_NAME_LEN);
    memcpy(rec2.sum, db.p[i].sum, sizeof(rec2.sum));
    f.write((const uint8_t *)&rec2, sizeof(rec2));
  }
  f.close();
  Serial.println("SD: database saved");
  EVF("storage", "\"status\":\"saved\"");
}

static void dbLoad() {
  if (!sdOk || !SD.exists(DB_PATH)) return;
  File f = SD.open(DB_PATH, FILE_READ);
  if (!f) return;
  DbHeader h;
  if (f.read((uint8_t *)&h, sizeof(h)) != (int)sizeof(h)) {
    f.close();
    Serial.println("SD: database file not valid (ignored)");
    EVF("storage", "\"status\":\"load error\"");
    return;
  }
  bool v2 = memcmp(h.magic, "FCDB0002", 8) == 0;
  bool v1 = memcmp(h.magic, "FCDB0001", 8) == 0;
  if (!v1 && !v2) {
    f.close();
    Serial.println("SD: database file not valid (ignored)");
    EVF("storage", "\"status\":\"load error\"");
    return;
  }
  if (h.thr >= THR_MIN && h.thr <= THR_MAX) thr = h.thr;
  for (int i = 0; i < FC_MAX_PEOPLE; i++) {
    if (v2) {
      if (f.read((uint8_t *)&rec2, sizeof(rec2)) != (int)sizeof(rec2)) break;
      if (!rec2.used || rec2.n <= 0) continue;
      db.p[i].n = rec2.n;
      memcpy(db.p[i].sum, rec2.sum, sizeof(rec2.sum));
      rec2.name[FC_NAME_LEN - 1] = 0;
      char nm[FC_NAME_LEN];
      sanitize_name(rec2.name, nm, sizeof(nm));
      if (nm[0]) memcpy(db.p[i].name, nm, FC_NAME_LEN);          // an empty name keeps "User N"
    } else {
      static DbRec r1;
      if (f.read((uint8_t *)&r1, sizeof(r1)) != (int)sizeof(r1)) break;
      if (!r1.used || r1.n <= 0) continue;
      db.p[i].n = r1.n;
      memcpy(db.p[i].sum, r1.sum, sizeof(r1.sum));
    }
    fc_person_update_norm(&db.p[i]);
  }
  f.close();
  Serial.print("SD: database loaded ("); Serial.print(v2 ? "FCDB0002" : "FCDB0001 upgraded on next save");
  Serial.print("), people="); Serial.println(fc_people_count(&db));
}
#else
static void dbSave() {}
static void dbLoad() {}
#endif

// ====================================================================== run mode
static void drawRun() {
  switch (shown) {
    case S_WAITING:  ui_waiting(); break;
    case S_NO_FACE:  ui_no_face(); break;
    case S_KNOWN:    ui_known(shownIdx >= 0 ? db.p[shownIdx].name : "?", scoreTxt); break;
    case S_UNKNOWN:  ui_unknown(scoreTxt); break;
  }
}

static void animateRun() {
  uint32_t now = millis();
  switch (shown) {
    case S_WAITING:  ui_waiting_tick(now); break;
    case S_NO_FACE:  ui_no_face_tick(now); break;
    case S_KNOWN:    ui_known_tick(now); break;
    case S_UNKNOWN:  ui_unknown_tick(now); break;
  }
}

// best and second-best person for the vector v (index -1 when there is nobody)
static void matchTop2(const float *v, int *i1, float *s1, int *i2, float *s2) {
  *i1 = *i2 = -1;
  *s1 = *s2 = -1.0f;
  for (int i = 0; i < FC_MAX_PEOPLE; i++) {
    const FcPerson *p = &db.p[i];
    if (!p->used) continue;
    float s = 0;
    for (int k = 0; k < FC_DIM; k++) s += v[k] * p->sum[k];
    s *= p->inv_norm;
    if (s > *s1) { *i2 = *i1; *s2 = *s1; *i1 = i; *s1 = s; }
    else if (s > *s2) { *i2 = i; *s2 = s; }
  }
}

static const char *personName(int idx) {
  return (idx >= 0 && idx < FC_MAX_PEOPLE) ? db.p[idx].name : "?";
}

// Turns a change of what is shown into events: face_appeared, person_recognized / person_changed /
// unknown_face, face_left. `ev` still holds the vector that caused the change.
static void presenceEvents(Shown oldS, int oldIdx, Shown s, int idx) {
  uint32_t now = millis();
  bool wasFace = (oldS == S_KNOWN || oldS == S_UNKNOWN);
  bool isFace = (s == S_KNOWN || s == S_UNKNOWN);
  if (!wasFace && isFace) {
    EV0("face_appeared");
    pres.startMs = now;
    pres.sum = 0;
    pres.minScore = 9;
    pres.n = 0;
  }
  if (wasFace && !isFace) {
    float avg = pres.n ? pres.sum / pres.n : 0.0f;
    float mn = pres.n ? pres.minScore : 0.0f;
    EVF("face_left", "\"name\":\"%s\",\"duration_s\":%.1f,\"avg_score\":%.2f,\"min_score\":%.2f",
        oldS == S_KNOWN ? personName(oldIdx) : "unknown", (now - pres.startMs) / 1000.0f, avg, mn);
  }
  if (isFace && ev.valid) {
    int i1, i2;
    float s1, s2;
    matchTop2(ev.v, &i1, &s1, &i2, &s2);
    if (s == S_KNOWN) {
      if (oldS == S_KNOWN && oldIdx != idx)
        EVF("person_changed", "\"from\":\"%s\",\"to\":\"%s\"", personName(oldIdx), personName(idx));
      else
        EVF("person_recognized", "\"user\":%d,\"name\":\"%s\",\"score\":%.2f,\"second_name\":\"%s\",\"second_score\":%.2f",
            idx + 1, personName(idx), s1, i2 >= 0 ? personName(i2) : "none", i2 >= 0 ? s2 : 0.0f);
    } else {
      EVF("unknown_face", "\"score\":%.2f,\"closest_name\":\"%s\"", s1, i1 >= 0 ? personName(i1) : "none");
    }
  }
}

static void setShown(Shown s, int idx, bool beep) {
  Shown oldS = shown;
  int oldIdx = shownIdx;
  bool changed = (s != shown) || (idx != shownIdx);
  shown = s;
  shownIdx = idx;
  if (!changed) return;
  presenceEvents(oldS, oldIdx, s, idx);
  drawRun();
  emitScreen();
  if (s == S_KNOWN) {
    Serial.print("MATCH,"); Serial.print(db.p[idx].name); Serial.print(","); Serial.println(scoreTxt);
  } else if (s == S_UNKNOWN) {
    Serial.print("UNKNOWN,,"); Serial.println(scoreTxt);
  } else if (s == S_NO_FACE) {
    Serial.println("NONE");
  } else {
    Serial.println("WAITING_FOR_CAMERA");
  }
  if (!beep) return;
  if (s == S_KNOWN) tone(WIO_BUZZER, 1500, 150);
  else if (s == S_UNKNOWN) tone(WIO_BUZZER, 400, 400);
}

static void resetTracker() {
  fc_tracker_init(&trk, thr, TRK_MARGIN, TRK_NEED);
}

static void enterRun() {
  mode = M_RUN;
  resetTracker();
  lastFaceMs = millis();
  shown = camLive ? S_NO_FACE : S_WAITING;
  shownIdx = -1;
  drawRun();
  emitScreen();
}

static void applyTracker() {
  switch (trk.shown) {
    case FC_SHOW_KNOWN:
      cameraLock.open();
      snprintf(scoreTxt, sizeof(scoreTxt), "%.2f", trk.shown_score);
      setShown(S_KNOWN, trk.shown_idx, true);
      break;
    case FC_SHOW_UNKNOWN:
      cameraLock.close();
      snprintf(scoreTxt, sizeof(scoreTxt), "%.2f", trk.shown_score);
      setShown(S_UNKNOWN, -1, true);
      break;
    case FC_SHOW_FACELESS:
      cameraLock.close();
      setShown(S_NO_FACE, -1, false);
      break;
    default:
      break;
  }
}

static void runStep(uint32_t now, bool gotVec) {
  if (!camLive) {
    if (shown != S_WAITING) {
      cameraLock.close();
      resetTracker();
      setShown(S_WAITING, -1, false);
    }
    return;
  }
  if (shown == S_WAITING) {          // the camera has just appeared
    resetTracker();
    lastFaceMs = now;
    setShown(S_NO_FACE, -1, false);
  }
  if (gotVec) {
    if (fc_tracker_feed(&trk, &db, &ev)) applyTracker();
    if (trk.shown == FC_SHOW_KNOWN || trk.shown == FC_SHOW_UNKNOWN) {     // statistics for face_left
      pres.sum += trk.shown_score;
      pres.n++;
      if (trk.shown_score < pres.minScore) pres.minScore = trk.shown_score;
    }
  } else if (now - lastFaceMs > FACELESS_MS && trk.shown != FC_SHOW_FACELESS) {
    static FcEvent none;
    none.valid = false;
    for (int i = 0; i < TRK_NEED; i++) fc_tracker_feed(&trk, &db, &none);
    applyTracker();
  }
}

// ====================================================================== enrollment
static void enterSelect() {
  mode = M_SELECT;
  modeSince = millis();
  ui_select_draw();
  emitScreen();
}

static void enrollCancelled(const char *reason) {
  EVF("enroll_cancelled", "\"user\":%d,\"name\":\"%s\",\"reason\":\"%s\"", enrollIdx + 1,
      personName(enrollIdx), reason);
}

static void queueSnapshot() {
  if (!eq_has_kind(&eq, EK_SNAPSHOT)) eq_push(&eq, EK_SNAPSHOT, millis(), "users_snapshot", NULL);
}

static void startEnroll() {
  mode = M_ENROLL;
  modeSince = millis();
  enrollIdx = selIdx;
  EVF("enroll_started", "\"user\":%d,\"name\":\"%s\"", enrollIdx + 1, personName(enrollIdx));
  enrollN = 0;
  memset(enrollSum, 0, sizeof(enrollSum));
  lastSeq = 0xFFFFFFFF;               // accept the next vector even if its number repeats
  ui_enroll_draw();
  ui_enroll_bar();
  emitScreen();
}

static void finishEnroll() {
  fc_enroll_reset(&db, enrollIdx);
  FcPerson *p = &db.p[enrollIdx];
  memcpy(p->sum, enrollSum, sizeof(enrollSum));
  p->n = enrollN;
  fc_person_update_norm(p);
  dbSave();
  EVF("enroll_done", "\"user\":%d,\"name\":\"%s\",\"samples\":%d", enrollIdx + 1, p->name, enrollN);
  queueSnapshot();
  tone(WIO_BUZZER, 1800, 250);
  Serial.print("Enrolled: "); Serial.println(p->name);
  char nm[25];
  ui_clean(p->name, nm, sizeof(nm));
  showMsg("ENROLLED", nm, UI_RGB(120, 255, 160), 1800);
}

static void enrollStep(uint32_t now, bool gotVec) {
  if (gotVec) {
    for (int k = 0; k < FC_DIM; k++) enrollSum[k] += ev.v[k];
    enrollN++;
    tone(WIO_BUZZER, 2200, 40);
    ui_enroll_bar();
    if (enrollN >= ENROLL_N) { finishEnroll(); return; }
    if (enrollN % 4 == 0) emitScreen();                  // progress for the web page, every 4 samples
  }
  if (!camLive) {
    enrollCancelled("no_camera");
    showMsg("NO CAMERA", "ENROLLMENT CANCELLED", UI_RGB(255, 200, 80), 1800);
  } else if (now - modeSince > ENROLL_TIMEOUT_MS) {
    enrollCancelled("timeout");
    showMsg("TIMED OUT", "ENROLLMENT CANCELLED", UI_RGB(255, 200, 80), 1800);
  }
}

// ====================================================================== users: delete / rename / web commands
// What is on screen may belong to a user that was just changed.
static void refreshAfterUserChange(int i, bool deleted) {
  if (mode == M_SELECT) { ui_select_draw(); emitScreen(); return; }
  if (mode != M_RUN) return;
  if (deleted && shownIdx == i) {
    resetTracker();
    setShown(S_NO_FACE, -1, false);
  } else if (shown == S_KNOWN && shownIdx == i) {
    drawRun();                                   // show the new name
    emitScreen();
  }
}

// source: "wio" or "web". cmdId 0 = no command involved.
static void deleteUser(int i, const char *source, uint32_t cmdId) {
  char old[FC_NAME_LEN];
  memcpy(old, db.p[i].name, FC_NAME_LEN);
  fc_enroll_reset(&db, i);
  memset(db.p[i].name, 0, FC_NAME_LEN);
  strncpy(db.p[i].name, PERSON_NAMES[i], FC_NAME_LEN - 1);     // back to "User N"
  dbSave();
  if (cmdId)
    EVF("user_deleted", "\"user\":%d,\"name\":\"%s\",\"source\":\"%s\",\"cmd\":%lu", i + 1, old, source,
        (unsigned long)cmdId);
  else
    EVF("user_deleted", "\"user\":%d,\"name\":\"%s\",\"source\":\"%s\"", i + 1, old, source);
  queueSnapshot();
  tone(WIO_BUZZER, 300, 300);
  Serial.print("Deleted: "); Serial.print(old); Serial.print(" ("); Serial.print(source); Serial.println(")");
  refreshAfterUserChange(i, true);
}

static bool cmdSeen(uint32_t id) {
  for (int i = 0; i < 4; i++) if (doneCmd[i] == id) return true;
  return false;
}

// A command from the server (rename or delete a user). Each id is applied once.
static void onServerCommand(const SrvCmd *c) {
  netConfirmCommand(c->id);                      // always confirm, even when it is a repeat or cannot apply
  if (cmdSeen(c->id)) return;
  doneCmd[doneCmdN++ & 3] = c->id;
  int i = c->user - 1;
  if (i < 0 || i >= FC_MAX_PEOPLE || !db.p[i].used) return;      // nothing to do (the user is not enrolled)
  if (c->op == CMD_RENAME) {
    char nn[FC_NAME_LEN];
    sanitize_name(c->name, nn, sizeof(nn));
    if (nn[0] == 0) return;
    char old[FC_NAME_LEN];
    memcpy(old, db.p[i].name, FC_NAME_LEN);
    memset(db.p[i].name, 0, FC_NAME_LEN);
    strncpy(db.p[i].name, nn, FC_NAME_LEN - 1);
    dbSave();
    EVF("user_renamed", "\"user\":%d,\"old_name\":\"%s\",\"new_name\":\"%s\",\"cmd\":%lu", i + 1, old, nn,
        (unsigned long)c->id);
    queueSnapshot();
    Serial.print("Renamed: "); Serial.print(old); Serial.print(" -> "); Serial.println(nn);
    refreshAfterUserChange(i, false);
  } else if (c->op == CMD_DELETE) {
    deleteUser(i, "web", c->id);
  }
}

// The full user list, built when it is sent so it is always current.
static int buildSnapshot(char *out, int max, uint32_t seq, uint32_t t) {
  int n = snprintf(out, max, "{\"seq\":%lu,\"t\":%lu,\"ev\":\"users_snapshot\",\"users\":[",
                   (unsigned long)seq, (unsigned long)t);
  for (int i = 0; i < FC_MAX_PEOPLE && n < max; i++)
    n += snprintf(out + n, max - n, "%s{\"user\":%d,\"name\":\"%s\",\"enrolled\":%d,\"samples\":%d}",
                  i ? "," : "", i + 1, db.p[i].name, db.p[i].used ? 1 : 0, db.p[i].used ? (int)db.p[i].n : 0);
  if (n < max) n += snprintf(out + n, max - n, "]}");
  return n;
}

// Joining the hotspot and opening a new TLS connection both block the sketch (the Seeed library waits inside
// the call). Do them only while the Detection screen shows no face, never while enrolling or in the menu.
static bool netMayJoin() {
  return mode == M_RUN && (shown == S_NO_FACE || shown == S_WAITING);
}
static bool netMayConnect() {
  return netMayJoin();
}

// ====================================================================== buttons
static bool pressed(Btn &b, uint32_t now) {            // falling edge with debounce
  bool dn = digitalRead(b.pin) == LOW;
  bool edge = false;
  if (dn && !b.down && now - b.since > 40) { edge = true; b.since = now; b.fired = false; }
  if (dn != b.down) { b.down = dn; if (!dn) b.since = now; }
  return edge;
}

static void thrChange(float d) {
  thr += d;
  if (thr < THR_MIN) thr = THR_MIN;
  if (thr > THR_MAX) thr = THR_MAX;
  trk.thr = thr;
  thrShownUntil = millis() + 1500;
  thrDirty = true;
  char b[24];
  snprintf(b, sizeof(b), "THRESHOLD %.2f", thr);
  tft.fillRect(50, 200, 220, 30, UI_RGB(0, 0, 0));
  px_text(b, 160, 207, 2, UI_RGB(255, 255, 255), 0xFFFF);
  Serial.print("Threshold: "); Serial.println(thr);
}

static void buttons(uint32_t now) {
  bool up = pressed(bU, now), dn = pressed(bD, now);
  bool lf = pressed(bL, now), rt = pressed(bR, now);
  bool pr = pressed(bP, now);
  bool released = pPrev && !bP.down;             // PRESS let go on this pass
  pPrev = bP.down;

  switch (mode) {
    case M_RUN:
      if (pr) { pArmed = false; enterSelect(); }
      else if (up) thrChange(+0.01f);
      else if (dn) thrChange(-0.01f);
      break;
    case M_SELECT:
      if (up || dn || lf || rt || pr || bP.down) modeSince = now;     // any input restarts the 3 s countdown
      if (up || dn) { pArmed = false; enterRun(); break; }            // exit
      if (lf) { selIdx = (selIdx + FC_MAX_PEOPLE - 1) % FC_MAX_PEOPLE; ui_select_draw(); }
      if (rt) { selIdx = (selIdx + 1) % FC_MAX_PEOPLE; ui_select_draw(); }
      if (pr) pArmed = true;                                          // ignores the press that opened the menu
      if (pArmed && bP.down && !bP.fired && now - bP.since >= HOLD_DELETE_MS) {   // hold PRESS = delete
        bP.fired = true;
        if (db.p[selIdx].used) deleteUser(selIdx, "wio", 0);
        ui_select_draw();
      }
      if (released) {
        bool start = pArmed && !bP.fired;                             // a short press, released: start
        pArmed = false;
        if (start) startEnroll();
      }
      break;
    case M_ENROLL:
      if (pr || up) { enrollCancelled("button"); showMsg("CANCELLED", NULL, UI_RGB(255, 200, 80), 1000); }
      break;
    case M_MSG:
      break;
  }
}

// ====================================================================== setup / loop
void setup() {
  Serial.begin(115200);
  netBegin();                                    // event queue + Wi-Fi radio (joins the hotspot in loop())
  pinMode(WIO_BUZZER, OUTPUT);
  pinMode(WIO_5S_UP, INPUT_PULLUP);
  pinMode(WIO_5S_DOWN, INPUT_PULLUP);
  pinMode(WIO_5S_LEFT, INPUT_PULLUP);
  pinMode(WIO_5S_RIGHT, INPUT_PULLUP);
  pinMode(WIO_5S_PRESS, INPUT_PULLUP);
  lockServo.attach(SERVO_PIN); 

  tft.begin();
  tft.setRotation(3);

  fc_db_init(&db);
#if USE_SD
  sdOk = SD.begin(SDCARD_SS_PIN, SDCARD_SPI, 4000000UL);
  Serial.println(sdOk ? "SD: ready" : "SD: not found (running without saving)");
#endif
  dbLoad();

  Wire.begin();
  Wire.setClock(I2C_HZ);

  resetTracker();
  lastFramesMs = millis();
  shown = S_WAITING;
  drawRun();
  emitScreen();
  Serial.print("Smart Lock: people="); Serial.print(fc_people_count(&db));
  Serial.print(" threshold="); Serial.println(thr);

  EVF("boot", "\"users_enrolled\":%d,\"threshold\":%.2f,\"sd\":%s", fc_people_count(&db), thr,
      sdOk ? "true" : "false");
  if (!sdOk) EVF("storage", "\"status\":\"missing\"");
  queueSnapshot();
  hbMs = millis();
}

void loop() {
  uint32_t now = millis();
  buttons(now);

  bool gotVec = false;
  if (mode == M_RUN || mode == M_ENROLL) gotVec = cameraPoll(now);

  switch (mode) {
    case M_RUN:
      runStep(now, gotVec);
      animateRun();
      break;
    case M_SELECT:
      cameraLock.close();
      if (now - modeSince > SELECT_TIMEOUT_MS) enterRun();
      break;
    case M_ENROLL:
      cameraLock.close();
      enrollStep(now, gotVec);
      break;
    case M_MSG:
      if (now > msgUntil) enterRun();
      break;
  }
  netStep(millis());                  // Wi-Fi: at most one short request per pass

  if (now - hbMs >= HEARTBEAT_MS) {
    hbMs = now;
    const char *scr = mode == M_RUN ? "detection" : mode == M_SELECT ? "enroll" : mode == M_ENROLL ? "enrolling" : "message";
    EVH("\"uptime_s\":%lu,\"fps\":%.1f,\"screen\":\"%s\",\"i2c_errors\":%lu", (unsigned long)(now / 1000), camFps,
        scr, (unsigned long)i2cErrors);
    Serial.print("NET: ok="); Serial.print((unsigned long)netReqOk);
    Serial.print(" failed="); Serial.print((unsigned long)netReqFail);
    Serial.print(" longest request="); Serial.print((unsigned long)netMaxBlockMs);
    Serial.print(" ms, queue="); Serial.print(eq_pending(&eq));
    Serial.print(" dropped="); Serial.println((unsigned long)eq.dropped);
    netMaxBlockMs = 0;
  }

  if (thrShownUntil && now > thrShownUntil) {
    thrShownUntil = 0;
    if (mode == M_RUN) drawRun();
    if (thrDirty) {
      thrDirty = false;
      EVF("threshold_changed", "\"threshold\":%.2f", thr);
      dbSave();
    }
  }

  lightTick(millis());
}
