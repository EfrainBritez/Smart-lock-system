/*
  Wio Terminal - receptor de resultados de reconocimiento facial (interfaz pixel art)

  Recibe por USB serial lineas (de face_system.py o, en C4, del Grove):
    OK,<nombre>,<score>     persona reconocida      -> PERSONA DETECTADA
    UNKNOWN,,<score>        rostro no registrado    -> DESCONOCIDO
    NONE                    no hay rostro en cuadro -> SIN ROSTRO
  Al encender, y mientras no llega ninguna linea, muestra ESPERANDO CAMARA.

  Archivos del sketch:
    pixel_ui.h   dibujo y animacion de las 4 pantallas
    sprites.h    sprites (generado por gen_sprites.py; ver ese archivo para editarlos)

  Requisitos:
    - Placa: "Seeed Wio Terminal" (paquete Seeed SAMD Boards)
    - Libreria: Seeed_Arduino_LCD (incluye TFT_eSPI)
*/
#include <TFT_eSPI.h>
#include "pixel_ui.h"

TFT_eSPI tft;

enum State { WAITING, NO_FACE, KNOWN, UNKNOWN_FACE };
State state = WAITING;
String currentName = "";
String currentScore = "";
String line = "";

void drawScreen() {
  switch (state) {
    case WAITING:      ui_waiting(tft); break;
    case NO_FACE:      ui_no_face(tft); break;
    case KNOWN:        ui_known(tft, currentName.c_str(), currentScore.c_str()); break;
    case UNKNOWN_FACE: ui_unknown(tft, currentScore.c_str()); break;
  }
}

void animateScreen() {
  uint32_t now = millis();
  switch (state) {
    case WAITING:      ui_waiting_tick(tft, now); break;
    case NO_FACE:      ui_no_face_tick(tft, now); break;
    case KNOWN:        ui_known_tick(tft, now); break;
    case UNKNOWN_FACE: ui_unknown_tick(tft, now); break;
  }
}

void handleLine(const String &msg) {
  State previous = state;
  String previousName = currentName;

  if (msg.startsWith("OK,")) {
    int c1 = msg.indexOf(',');
    int c2 = msg.indexOf(',', c1 + 1);
    if (c2 < 0) return;
    currentName = msg.substring(c1 + 1, c2);
    currentScore = msg.substring(c2 + 1);
    state = KNOWN;
  } else if (msg.startsWith("UNKNOWN,")) {
    int c2 = msg.indexOf(',', msg.indexOf(',') + 1);
    currentScore = (c2 >= 0) ? msg.substring(c2 + 1) : "";
    currentName = "";
    state = UNKNOWN_FACE;
  } else if (msg == "NONE") {
    state = NO_FACE;
    currentName = "";
  } else {
    return;  // linea no reconocida
  }

  if (state != previous || currentName != previousName) {
    drawScreen();
    if (state == KNOWN) {
      tone(WIO_BUZZER, 1500, 150);
    } else if (state == UNKNOWN_FACE) {
      tone(WIO_BUZZER, 400, 400);
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(WIO_BUZZER, OUTPUT);
  tft.begin();
  tft.setRotation(3);
  drawScreen();
}

void loop() {
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n') {
      line.trim();
      if (line.length() > 0) handleLine(line);
      line = "";
    } else if (c != '\r' && line.length() < 64) {
      line += c;
    }
  }
  animateScreen();
}
