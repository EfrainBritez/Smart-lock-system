/*
  Prueba C4: el Wio Terminal lee por I2C (Grove, puerto IZQUIERDO) el estado y el vector del Grove Vision AI V2.
  Firmware de la camara: C3c/C3d + Apply_c4.py.  Resultado por el USB del Wio (Serial Monitor, 115200).

  Cableado: cable Grove del puerto I2C del Wio (el de la izquierda, junto al USB-C) al conector Grove de la camara.
  La camara se alimenta tambien por ese cable; si se reinicia, alimentala por su USB-C.

  Imprime cada ~1 s:  frames (latido), seq (vectores nuevos), valid, face
  y, cuando hay un vector nuevo: sus 8 primeros valores y una suma de verificacion.
  Compara esos 8 valores con "data_b64" del mismo evento en el log USB de la camara.
*/
#include <Wire.h>
#include "face_core.h"

#define CAM_ADDR   0x62
#define WAIT_MS    5       // la camara responde desde la interrupcion I2C (C4 v2); 5 ms bastan. Si falla, subir a 50
#define PART       128
#define PARTS      4
#define VEC_SCALE  0.025761f
#define VEC_ZP     (-10)

static uint8_t g_rcmd = 0;
static int g_wr = 0;      // codigo de endTransmission: 0 ok, 2 NACK en la direccion, 3 NACK en datos, 4 otro, 5 timeout
static int g_rd = 0;      // bytes recibidos en requestFrom

static bool camCmd(uint8_t cmd, uint8_t *payload, int plen) {
  Wire.beginTransmission(CAM_ADDR);
  Wire.write((uint8_t)0x80);
  Wire.write(cmd);
  Wire.write((uint8_t)0);
  Wire.write((uint8_t)0);
  g_wr = Wire.endTransmission();
  if (g_wr != 0) return false;
  delay(WAIT_MS);
  int n = plen + 6;
  g_rd = Wire.requestFrom((uint8_t)CAM_ADDR, (uint8_t)n);
  if (g_rd != n) return false;
  uint8_t h[4];
  for (int i = 0; i < 4; i++) h[i] = Wire.read();
  for (int i = 0; i < plen; i++) payload[i] = Wire.read();
  Wire.read();
  Wire.read();                       // CRC de la libreria de Himax: no se verifica
  g_rcmd = h[1];
  return h[0] == 0x80 && (h[2] | (h[3] << 8)) == plen;
}

static uint32_t u32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static bool readVector(int8_t *vec) {
  int seq5 = -1;
  for (int p = 1; p <= PARTS; p++) {
    if (!camCmd(p, (uint8_t *)vec + (p - 1) * PART, PART)) return false;
    if ((g_rcmd & 7) != p) return false;          // la camara no tiene vector
    int s = g_rcmd >> 3;
    if (seq5 < 0) seq5 = s;
    else if (s != seq5) return false;             // cambio de vector a mitad de lectura
  }
  return true;
}

static void probe() {
  // prueba de escrituras a 0x62 con distinto largo, para ver donde se rechaza
  const uint8_t d[4] = {0x80, 0, 0, 0};
  int lens[4] = {0, 1, 2, 4};
  Serial.print("probe 0x62 (largo:codigo)");
  for (int i = 0; i < 4; i++) {
    Wire.beginTransmission(CAM_ADDR);
    if (lens[i]) Wire.write(d, lens[i]);
    int r = Wire.endTransmission();
    Serial.print(" "); Serial.print(lens[i]); Serial.print(":"); Serial.print(r);
    delay(20);
  }
  Serial.println();
  Serial.print("lectura directa 0x62:");
  int n = Wire.requestFrom((uint8_t)CAM_ADDR, (uint8_t)8);
  Serial.print(" bytes="); Serial.print(n);
  while (Wire.available()) { Serial.print(" "); Serial.print(Wire.read(), HEX); }
  Serial.println();
}

static void scan() {
  Serial.print("escaneo I2C:");
  int n = 0;
  for (uint8_t a = 8; a < 120; a++) {
    Wire.beginTransmission(a);
    if (Wire.endTransmission() == 0) { Serial.print(" 0x"); Serial.print(a, HEX); n++; }
  }
  if (!n) Serial.print(" (ningun dispositivo)");
  Serial.println();
}

static int lvl(int pin) { pinMode(pin, INPUT_PULLUP); delay(2); return digitalRead(pin); }

void setup() {
  Serial.begin(115200);
  while (!Serial && millis() < 3000) {}
  Serial.println("Wio vivo: arranque");
  // Antes de usar Wire: con el bus libre ambas lineas deben leerse en ALTO (1).
  // Si alguna lee 0, hay un corto, un cable mal puesto o la camara la mantiene baja.
  Serial.print("SDA="); Serial.print(lvl(PIN_WIRE_SDA));
  Serial.print(" SCL="); Serial.println(lvl(PIN_WIRE_SCL));
  Wire.begin();
  Wire.setClock(100000);             // empezar lento; subir a 400000 cuando funcione
  Serial.println("C4: prueba I2C Wio <- Grove (0x62)");
}

static uint32_t lastSeq = 0xFFFFFFFF;

void loop() {
  uint8_t st[12];
  Serial.println("pidiendo estado a la camara...");
  if (!camCmd(0, st, 12)) {
    Serial.print("sin respuesta: escritura="); Serial.print(g_wr);
    Serial.print(" (0 ok, 2 nadie contesta en 0x62, 3 NACK datos, 4 otro, 5 timeout)  bytes leidos=");
    Serial.println(g_rd);
    scan();
    probe();
    delay(1000);
    return;
  }
  uint32_t seq = u32(st), frames = u32(st + 4);
  Serial.print("frames="); Serial.print(frames);
  Serial.print(" seq="); Serial.print(seq);
  Serial.print(" valid="); Serial.print(st[8]);
  Serial.print(" face="); Serial.println(st[9]);

  if (st[8] && seq != lastSeq) {
    static int8_t vec[FC_DIM];
    if (readVector(vec)) {
      lastSeq = seq;
      long sum = 0;
      for (int i = 0; i < FC_DIM; i++) sum += vec[i];
      Serial.print("vector: ");
      for (int i = 0; i < 8; i++) { Serial.print((int)vec[i]); Serial.print(' '); }
      Serial.print(" suma="); Serial.println(sum);
      static FcEvent ev;
      fc_from_raw(vec, VEC_SCALE, VEC_ZP, &ev);
      Serial.print("norma tras normalizar ok: "); Serial.println(ev.valid ? "si" : "no");
    } else {
      Serial.println("vector: lectura incompleta (se reintenta)");
    }
  }
  delay(200);
}
