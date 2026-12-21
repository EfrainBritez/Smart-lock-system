/*
  Wio Terminal autonomo (etapa C4): reconoce caras solo, leyendo el vector del Grove Vision AI V2 por I2C.
  Sin PC. Firmware de la camara: C3c/C3d + Apply_c4.py (esclavo I2C 0x62).

  Cableado: SDA, SCL y GND entre el puerto I2C del Wio (Grove izquierdo) y la camara; cada placa con su USB-C.

  Pantallas: ESPERANDO CAMARA / SIN ROSTRO / DESCONOCIDO / PERSONA DETECTADA (pixel art) + registro.

  Botones (arriba del Wio):
    En marcha:   A = entrar al registro
    Registro:    B = cambiar de persona (1..8)     A = empezar (toma ~20 muestras, mirando a la camara)
                 C = salir   |   mantener C 1,5 s = borrar esa persona
    Durante la toma: C = cancelar
    Cruceta ARRIBA / ABAJO (en cualquier momento): umbral +0,01 / -0,01

  Persistencia: tarjeta SD (/fcdb.bin con personas y umbral). Sin SD funciona, pero olvida todo al apagar.

  Requisitos: placa "Seeed Wio Terminal"; librerias Seeed_Arduino_LCD (TFT_eSPI) y Seeed_Arduino_FS (SD).
  Para compilar sin SD:  #define USE_SD 0
*/
#include <Wire.h>
#include <TFT_eSPI.h>
#include "face_core.h"
#include "pixel_ui.h"
#include <Servo.h>

#ifndef USE_SD
#define USE_SD 1
#endif
#if USE_SD
#include <Seeed_FS.h>
#include "SD/Seeed_SD.h"
#endif

// ------------------------------------------------------------------ parametros
#define CAM_ADDR      0x62
#define I2C_HZ        100000       // subir a 400000 cuando todo funcione
#define WAIT_MS       5            // espera entre la orden y la lectura
#define PART          128
#define PARTS         4
#define VEC_SCALE     0.025761f    // cuantizacion de salida del modelo
#define VEC_ZP        (-10)
#define SERVO_PIN     D0

#define POLL_MS       100          // cada cuanto se pregunta el estado a la camara
#define CAM_STALL_MS  3000         // sin que suba "frames" -> camara perdida
#define CAM_FAILS     5            // lecturas I2C fallidas seguidas -> camara perdida
#define FACELESS_MS   1200         // sin cara este tiempo -> SIN ROSTRO
#define TRK_MARGIN    0.04f        // ventaja minima sobre la segunda persona
#define TRK_NEED      3            // vectores seguidos para cambiar lo mostrado
#define THR_DEFAULT   0.29f        // coseno minimo; REFERENCIA de float alineado, calibrar con el Grove (int8)
#define THR_MIN       0.05f
#define THR_MAX       0.90f
#define ENROLL_N      20           // muestras por persona
#define ENROLL_TIMEOUT_MS 60000
#define SELECT_TIMEOUT_MS 20000
#define HOLD_DELETE_MS    1500
#define DB_PATH       "/fcdb.bin"

// ------------------------------------------------------------------ estado
TFT_eSPI tft;
Servo lockServo;

static FcDb db;
static FcTracker trk;
static FcEvent ev;
static int8_t vec[FC_DIM];
static float thr = THR_DEFAULT;
static bool sdOk = false;

static const char *const NAMES[FC_MAX_PEOPLE] = {
  "User 1", "User 2", "User 3", "User 4",
  "User 5", "User 6", "User 7", "User 8"
};

enum Mode { M_RUN, M_SELECT, M_ENROLL, M_MSG };
enum Shown { S_WAITING, S_NO_FACE, S_KNOWN, S_UNKNOWN };
static Mode mode = M_RUN;
static Shown shown = S_WAITING;
static int shownIdx = -1;
static char scoreTxt[12] = "";

// camara
static uint8_t g_rcmd = 0;
static int camFails = 0;
static uint32_t lastPoll = 0, lastFramesMs = 0, lastFrames = 0xFFFFFFFF, lastSeq = 0xFFFFFFFF;
static uint32_t lastFaceMs = 0;
static bool camLive = false;

// registro
static int selIdx = 0;
static int enrollIdx = 0, enrollN = 0;
static float enrollSum[FC_DIM];
static uint32_t modeSince = 0, msgUntil = 0;

// botones
struct Btn { uint8_t pin; bool down; uint32_t since; bool fired; };
static Btn bA = {WIO_KEY_A, false, 0, false}, bB = {WIO_KEY_B, false, 0, false}, bC = {WIO_KEY_C, false, 0, false};
static Btn bU = {WIO_5S_UP, false, 0, false}, bD = {WIO_5S_DOWN, false, 0, false};

// aviso del umbral
static uint32_t thrShownUntil = 0;
static bool thrDirty = false;

// ------------------------------------------------------------------ I2C con la camara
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

static bool readVector(int8_t *v) {
  int seq5 = -1;
  for (int p = 1; p <= PARTS; p++) {
    if (!camCmd(p, (uint8_t *)v + (p - 1) * PART, PART)) return false;
    if ((g_rcmd & 7) != p) return false;
    int s = g_rcmd >> 3;
    if (seq5 < 0) seq5 = s;
    else if (s != seq5) return false;          // el vector cambio a mitad de lectura
  }
  return true;
}

// Pregunta a la camara. Devuelve true si llego un vector nuevo (ev queda lleno y valido).
static bool cameraPoll(uint32_t now) {
  if (now - lastPoll < POLL_MS) return false;
  lastPoll = now;
  uint8_t st[12];
  if (!camCmd(0, st, 12)) {
    if (camFails < 100) camFails++;
    if (camFails >= CAM_FAILS) camLive = false;
    return false;
  }
  camFails = 0;
  uint32_t seq = u32(st), frames = u32(st + 4);
  if (frames != lastFrames) { lastFrames = frames; lastFramesMs = now; }
  camLive = (now - lastFramesMs) < CAM_STALL_MS;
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

// ------------------------------------------------------------------ persistencia (SD)
#if USE_SD
struct DbHeader { char magic[8]; float thr; uint32_t reserved; };
struct DbRec { uint8_t used; uint8_t pad[3]; int32_t n; float sum[FC_DIM]; };

static void dbSave() {
  if (!sdOk) return;
  SD.remove(DB_PATH);
  File f = SD.open(DB_PATH, FILE_WRITE);
  if (!f) { Serial.println("SD: no se pudo abrir para escribir"); return; }
  DbHeader h;
  memcpy(h.magic, "FCDB0001", 8);
  h.thr = thr;
  h.reserved = 0;
  f.write((const uint8_t *)&h, sizeof(h));
  static DbRec r;
  for (int i = 0; i < FC_MAX_PEOPLE; i++) {
    memset(&r, 0, sizeof(r));
    r.used = db.p[i].used ? 1 : 0;
    r.n = db.p[i].n;
    memcpy(r.sum, db.p[i].sum, sizeof(r.sum));
    f.write((const uint8_t *)&r, sizeof(r));
  }
  f.close();
  Serial.println("SD: base guardada");
}

static void dbLoad() {
  if (!sdOk || !SD.exists(DB_PATH)) return;
  File f = SD.open(DB_PATH, FILE_READ);
  if (!f) return;
  DbHeader h;
  if (f.read((uint8_t *)&h, sizeof(h)) != (int)sizeof(h) || memcmp(h.magic, "FCDB0001", 8) != 0) {
    f.close();
    Serial.println("SD: archivo de base no valido (se ignora)");
    return;
  }
  if (h.thr >= THR_MIN && h.thr <= THR_MAX) thr = h.thr;
  static DbRec r;
  for (int i = 0; i < FC_MAX_PEOPLE; i++) {
    if (f.read((uint8_t *)&r, sizeof(r)) != (int)sizeof(r)) break;
    if (!r.used || r.n <= 0) continue;
    db.p[i].n = r.n;
    memcpy(db.p[i].sum, r.sum, sizeof(r.sum));
    fc_person_update_norm(&db.p[i]);
  }
  f.close();
  Serial.print("SD: base cargada, personas="); Serial.println(fc_people_count(&db));
}
#else
static void dbSave() {}
static void dbLoad() {}
#endif

// ------------------------------------------------------------------ pantallas extra
static void ui_select_draw() {
  const uint16_t BG = UI_RGB(14, 22, 48);
  tft.fillScreen(BG);
  px_frame(tft, UI_RGB(90, 150, 255), UI_RGB(30, 60, 130));
  px_text(tft, "REGISTRAR PERSONA", 160, 14, 2, UI_RGB(170, 200, 255), UI_RGB(4, 8, 20));
  char b[24];
  snprintf(b, sizeof(b), "PERSONA %d", selIdx + 1);
  px_text(tft, b, 160, 52, 4, UI_RGB(255, 255, 255), UI_RGB(10, 30, 70));
  if (db.p[selIdx].used) snprintf(b, sizeof(b), "REGISTRADA (%d)", (int)db.p[selIdx].n);
  else snprintf(b, sizeof(b), "LIBRE");
  px_text(tft, b, 160, 106, 2, db.p[selIdx].used ? UI_RGB(255, 210, 90) : UI_RGB(120, 255, 160), 0xFFFF);
  px_text(tft, "A: EMPEZAR   B: CAMBIAR", 160, 146, 2, UI_RGB(170, 200, 255), 0xFFFF);
  px_text(tft, "C: SALIR", 160, 168, 2, UI_RGB(170, 200, 255), 0xFFFF);
  px_text(tft, "MANTENER C = BORRAR", 160, 190, 2, UI_RGB(255, 140, 140), 0xFFFF);
  if (!sdOk) px_text(tft, "SIN SD: NO SE GUARDA AL APAGAR", 160, 218, 1, UI_RGB(255, 200, 80), 0xFFFF);
}

static void ui_enroll_draw() {
  tft.fillScreen(UI_RGB(14, 22, 48));
  px_frame(tft, UI_RGB(255, 200, 60), UI_RGB(130, 90, 20));
  char b[32];
  snprintf(b, sizeof(b), "REGISTRANDO PERSONA %d", enrollIdx + 1);
  px_text(tft, b, 160, 14, 2, UI_RGB(255, 225, 140), UI_RGB(30, 20, 4));
  PX_SPRITE(tft, CAM, 112, 50, 6);
  px_text(tft, "MIRA A LA CAMARA", 160, 140, 2, UI_RGB(255, 255, 255), 0xFFFF);
  px_text(tft, "GIRA UN POCO LA CABEZA", 160, 162, 2, UI_RGB(170, 200, 255), 0xFFFF);
  px_text(tft, "C: CANCELAR", 160, 216, 1, UI_RGB(255, 140, 140), 0xFFFF);
}

static void ui_enroll_bar() {
  for (int i = 0; i < ENROLL_N; i++) {
    int w = 296 / ENROLL_N;
    tft.fillRect(12 + i * w, 188, w - 2, 14,
                 i < enrollN ? UI_RGB(255, 200, 60) : UI_RGB(50, 44, 24));
  }
}

static void ui_msg_draw(const char *l1, const char *l2, uint16_t col) {
  tft.fillScreen(UI_RGB(14, 22, 48));
  px_frame(tft, col, UI_RGB(30, 40, 70));
  px_text(tft, l1, 160, 90, 3, UI_RGB(255, 255, 255), UI_RGB(4, 8, 20));
  if (l2) px_text(tft, l2, 160, 136, 2, col, 0xFFFF);
}

static void showMsg(const char *l1, const char *l2, uint16_t col, uint32_t ms) {
  ui_msg_draw(l1, l2, col);
  mode = M_MSG;
  msgUntil = millis() + ms;
}

// ------------------------------------------------------------------ pantalla de marcha
static void drawRun() {
  switch (shown) {
    case S_WAITING:  ui_waiting(tft); break;
    case S_NO_FACE:  ui_no_face(tft); break;
    case S_KNOWN:    ui_known(tft, shownIdx >= 0 ? db.p[shownIdx].name : "?", scoreTxt); break;
    case S_UNKNOWN:  ui_unknown(tft, scoreTxt); break;
  }
}

static void animateRun() {
  uint32_t now = millis();
  switch (shown) {
    case S_WAITING:  ui_waiting_tick(tft, now); break;
    case S_NO_FACE:  ui_no_face_tick(tft, now); break;
    case S_KNOWN:    ui_known_tick(tft, now); break;
    case S_UNKNOWN:  ui_unknown_tick(tft, now); break;
  }
}

static void setShown(Shown s, int idx, bool beep) {
  bool changed = (s != shown) || (idx != shownIdx);
  shown = s;
  shownIdx = idx;
  if (!changed) return;
  drawRun();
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
  if (shown == S_WAITING) {          // la camara acaba de aparecer
    resetTracker();
    cameraLock.close();
    lastFaceMs = now;
    setShown(S_NO_FACE, -1, false);
  }
  if (gotVec) {
    if (fc_tracker_feed(&trk, &db, &ev)) applyTracker();
  } else if (now - lastFaceMs > FACELESS_MS && trk.shown != FC_SHOW_FACELESS) {
    FcEvent none;
    memset(&none, 0, sizeof(none));    // valid = false
    for (int i = 0; i < TRK_NEED; i++) fc_tracker_feed(&trk, &db, &none);
    applyTracker();
  }
}

// ------------------------------------------------------------------ registro
static void enterSelect() {
  mode = M_SELECT;
  modeSince = millis();
  ui_select_draw();
}

static void startEnroll() {
  mode = M_ENROLL;
  modeSince = millis();
  enrollIdx = selIdx;
  enrollN = 0;
  memset(enrollSum, 0, sizeof(enrollSum));
  lastSeq = 0xFFFFFFFF;               // aceptar el siguiente vector aunque sea el mismo numero
  ui_enroll_draw();
  ui_enroll_bar();
}

static void finishEnroll() {
  fc_enroll_reset(&db, enrollIdx);
  FcPerson *p = &db.p[enrollIdx];
  memcpy(p->sum, enrollSum, sizeof(enrollSum));
  p->n = enrollN;
  fc_person_update_norm(p);
  dbSave();
  tone(WIO_BUZZER, 1800, 250);
  char b[24];
  snprintf(b, sizeof(b), "PERSONA %d", enrollIdx + 1);
  showMsg("REGISTRADO", b, UI_RGB(120, 255, 160), 1800);
}

static void enrollStep(uint32_t now, bool gotVec) {
  if (gotVec) {
    for (int k = 0; k < FC_DIM; k++) enrollSum[k] += ev.v[k];
    enrollN++;
    tone(WIO_BUZZER, 2200, 40);
    ui_enroll_bar();
    if (enrollN >= ENROLL_N) { finishEnroll(); return; }
  }
  if (!camLive) {
    showMsg("SIN CAMARA", "REGISTRO CANCELADO", UI_RGB(255, 200, 80), 1800);
  } else if (now - modeSince > ENROLL_TIMEOUT_MS) {
    showMsg("TIEMPO AGOTADO", "REGISTRO CANCELADO", UI_RGB(255, 200, 80), 1800);
  }
}

// ------------------------------------------------------------------ botones
static bool pressed(Btn &b, uint32_t now) {            // flanco de bajada con antirrebote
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
  snprintf(b, sizeof(b), "UMBRAL %.2f", thr);
  tft.fillRect(60, 200, 200, 30, UI_RGB(0, 0, 0));
  px_text(tft, b, 160, 207, 2, UI_RGB(255, 255, 255), 0xFFFF);
}

static void buttons(uint32_t now) {
  bool a = pressed(bA, now), b = pressed(bB, now), c = pressed(bC, now);
  bool up = pressed(bU, now), dn = pressed(bD, now);

  if (up) thrChange(+0.01f);
  if (dn) thrChange(-0.01f);

  switch (mode) {
    case M_RUN:
      if (a) enterSelect();
      break;
    case M_SELECT:
      if (a || b || c) modeSince = now;
      if (b) { selIdx = (selIdx + 1) % FC_MAX_PEOPLE; ui_select_draw(); }
      if (a) startEnroll();
      // C: salir al soltar; mantener 1,5 s = borrar
      if (bC.down && !bC.fired && now - bC.since >= HOLD_DELETE_MS) {
        bC.fired = true;
        if (db.p[selIdx].used) {
          fc_enroll_reset(&db, selIdx);
          dbSave();
          tone(WIO_BUZZER, 300, 300);
        }
        ui_select_draw();
      }
      break;
    case M_ENROLL:
      if (c) showMsg("CANCELADO", NULL, UI_RGB(255, 200, 80), 1000);
      break;
    case M_MSG:
      break;
  }
}

// salir de SELECT al soltar C sin haber borrado
static bool cReleasedShort() {
  static bool wasDown = false;
  bool r = wasDown && !bC.down && !bC.fired;
  wasDown = bC.down;
  return r;
}

// ------------------------------------------------------------------ arranque
void setup() {
  Serial.begin(115200);
  pinMode(WIO_BUZZER, OUTPUT);
  pinMode(WIO_KEY_A, INPUT_PULLUP);
  pinMode(WIO_KEY_B, INPUT_PULLUP);
  pinMode(WIO_KEY_C, INPUT_PULLUP);
  pinMode(WIO_5S_UP, INPUT_PULLUP);
  pinMode(WIO_5S_DOWN, INPUT_PULLUP);
  lockServo.attach(SERVO_PIN);  // need to include  the servo.attach() in setup;

  tft.begin();
  tft.setRotation(3);

  fc_db_init(&db, NAMES);
#if USE_SD
  sdOk = SD.begin(SDCARD_SS_PIN, SDCARD_SPI, 4000000UL);
  Serial.println(sdOk ? "SD: lista" : "SD: no encontrada (funciona sin guardar)");
#endif
  dbLoad();

  Wire.begin();
  Wire.setClock(I2C_HZ);

  resetTracker();
  lastFramesMs = millis();
  shown = S_WAITING;
  drawRun();
  Serial.print("Wio autonomo: personas="); Serial.print(fc_people_count(&db));
  Serial.print(" umbral="); Serial.println(thr);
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
      if (cReleasedShort() || now - modeSince > SELECT_TIMEOUT_MS) enterRun();
      break;
    case M_ENROLL:
      cameraLock.close();
      enrollStep(now, gotVec);
      break;
    case M_MSG:
      if (now > msgUntil) enterRun();
      break;
  }
  cReleasedShort();   // mantiene su estado al día en los otros modos (no consume el evento en SELECT)

  if (thrShownUntil && now > thrShownUntil) {
    thrShownUntil = 0;
    if (mode == M_RUN) drawRun();
    if (thrDirty) { thrDirty = false; dbSave(); }
  }
}
