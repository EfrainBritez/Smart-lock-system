# Reconocimiento facial embebido — Wio Terminal + Grove Vision AI V2

> Documento de contexto del proyecto. Resume todo lo decidido, construido y medido hasta ahora,
> y define las etapas pendientes. Sirve para retomar el desarrollo en cualquier chat o sesión nueva.

**Última actualización:** 15 dic 2026 (última actividad en hardware: 15 dic 2026)
**Estado actual:** Etapa A ✅ · C1 ✅ · C2 ✅ · C3a ✅ · C3b ✅ (diagnosticada) · **C3c ✅** (cara alineada con el face mesh, en el Grove) · **C3d ✅** (eventos chicos: sin reinicios en una prueba de 7 min 25 s) · **Pendiente:** medir la precisión real del Grove con el firmware C3d (≥ 5 personas) y recalibrar el umbral

---

## 1. Objetivo

Sistema que reconoce el rostro de personas previamente registradas.

- **Meta final:** todo corre en el sistema embebido (sin PC).
- **Camino elegido:** empezar con una arquitectura *edge* (la PC reconoce) y migrar después
  el cálculo de embeddings al módulo de visión, manteniendo el mismo protocolo hacia el Wio.

---

## 2. Hardware

| Pieza | Chip / specs | Rol en el sistema |
|---|---|---|
| **Seeed Wio Terminal** | SAMD51, Cortex-M4F @120 MHz, 192 KB RAM, 4 MB flash externa, pantalla, buzzer, botones, WiFi/BLE | Interfaz (pantalla, pitido), base de datos de embeddings y comparación (etapa C4) |
| **Grove Vision AI Module V2** | Himax HX6538 (WiseEye2), Cortex-M55 + NPU Arm Ethos-U55 (config. 64 MACs), hasta ~2.4 MB SRAM, 16 MB flash, cámara | Captura, detección facial y (en etapa C) cálculo del embedding en la NPU |
| **PC** | Windows (+ WSL2 para compilar) | Etapa A: reconocimiento con InsightFace. Etapa C: herramientas de conversión y compilación |

---

## 3. Conceptos clave

- **Detección vs. identificación:** detectar = ¿hay una cara y dónde?; identificar = convertir la
  cara en un vector (*embedding*) y compararlo con los registrados.
- **Embedding:** vector de 512 números que representa un rostro. Dos fotos de la misma persona
  dan vectores parecidos.
- **Similitud coseno:** mide el parecido entre dos vectores (−1 a 1). Con vectores normalizados es
  un producto punto. Dos usos distintos:
  - comparar personas → "misma persona" suele ser ≥ ~0.4;
  - validar la cuantización (misma imagen, modelo float vs int8) → meta > 0.95.
- **ArcFace:** método de entrenamiento que separa bien a las personas por ángulo; los modelos de
  InsightFace lo usan. Esperan el rostro **alineado con 5 puntos y escalado a 112×112**.
- **ONNX:** formato estándar de redes neuronales (punto de partida, así vienen los modelos de InsightFace).
- **TFLite int8:** formato para microcontroladores, con pesos y activaciones en enteros de 8 bits
  (≈4× más pequeño, mucho más rápido en la NPU, pierde algo de precisión).
- **Vela:** compilador de Arm para la NPU Ethos-U. Reporta qué capas van a la NPU y cuáles a la CPU.
- **PReLU:** activación tipo ReLU con pendiente aprendida para negativos. Era un riesgo para la NPU;
  quedó resuelto (onnx2tf la descompone en ABS, SUB, MUL, RELU, ADD, todas soportadas).
- **Himax SDK / `EPII_CM55M_APP_S`:** kit de desarrollo del chip del Grove; esa carpeta es donde se
  compila la aplicación (`make`) y se elige el ejemplo con `APP_TYPE`.
- **SSCMA:** firmware de fábrica (SenseCraft) que habla por comandos AT. Al cargar firmware propio
  deja de existir (es reversible).

---

## 4. Arquitectura por etapas

```
ETAPA A (hecha)                               ETAPA C (objetivo)

Grove ──imagen──► PC ──resultado──► Wio       Grove ──vector 512 int8──► Wio
                  (detecta, embedding,        (detecta, alinea,           (compara con su BD,
                   compara)                    embedding en NPU)            muestra, pitido)
```

Pipeline objetivo dentro del Grove:
1. La cámara captura un frame.
2. Un modelo de detección localiza el rostro.
3. Se recorta y alinea a 112×112.
4. MobileFaceNet int8 en la NPU produce el vector de 512.
5. El vector sale por UART (o I2C) al Wio.

---

## 5. Etapa A — Reconocimiento edge en PC ✅ TERMINADA

**Funcionó "espectacular"** según las pruebas del usuario.

### Archivos
- `face_system.py` — registrar, listar, borrar y reconocer personas (Python + InsightFace).
- `requirements.txt`
- `wio_terminal/wio_terminal.ino` — receptor serial con pantalla y buzzer (Arduino).

### Diseño
- Fuente de video intercambiable: `--source webcam` o `--source grove --grove-port COMx`
  (usa el comando AT `AT+INVOKE=1,0,0` de SSCMA, imagen base64 en JSON, 921600 baudios).
- Modelo por defecto `buffalo_l` (~300 MB, se descarga solo); `--model buffalo_s` para PCs lentas.
- Base de datos `faces_db.json`: varios embeddings por persona; puntaje = mejor similitud coseno.
- Confirmación por frames (`--confirm 3`) para evitar falsos positivos.
- Salida al Wio (`--wio-port COMx`): líneas `OK,Ana,0.62`, `UNKNOWN,,0.21`, `NONE`,
  solo cuando cambia el estado.
- Wio: verde + nombre + pitido corto (reconocido), rojo "Desconocido" + pitido grave, negro "Sin rostro".

### Comandos
```bash
pip install -r requirements.txt
python face_system.py register Ana --samples 5        # ESPACIO captura, Q termina
python face_system.py list
python face_system.py delete Ana
python face_system.py recognize --threshold 0.40

# Grove + Wio al mismo tiempo (opciones globales ANTES del subcomando)
python face_system.py --source grove --grove-port COM5 recognize --wio-port COM7 --threshold 0.45 --confirm 3
```

### Cargar el sketch en el Wio
1. Arduino IDE → Preferencias → URL de tarjetas:
   `https://files.seeedstudio.com/arduino/package_seeeduino_boards_index.json`
2. Instalar **Seeed SAMD Boards**, elegir **Seeed Wio Terminal**.
3. Instalar biblioteca **Seeed_Arduino_LCD**.
4. Subir `wio_terminal.ino`. Si no se detecta: deslizar el interruptor dos veces hacia abajo (bootloader).

### Lecciones
- Registrar y reconocer **con la misma cámara** (webcam y Grove dan embeddings distintos).
- Variar pose, distancia y luz al registrar; 5–10 muestras por persona.
- Cerrar Monitor Serie / SenseCraft antes de usar los puertos.
- Con el Grove los puntajes salen más bajos → recalibrar el umbral.
- Pendiente opcional: *heartbeat* para que el Wio detecte que la PC se desconectó.

### Tamaño de embeddings
| Formato | 1 muestra | 5 muestras |
|---|---|---|
| 512-d float32 (memoria) | 2 KB | 10 KB |
| 512-d en JSON (disco) | ~10–11 KB | ~50–55 KB |
| 512-d int8 | 0.5 KB | 2.5 KB |
| 128-d int8 | 0.125 KB | 0.6 KB |

---

## 6. Etapa C — Todo embebido 🚧 EN CURSO

### Sub-etapas
| # | Qué | Hardware | Estado |
|---|---|---|---|
| **C1** | Exportar, cuantizar a int8, pasar por Vela y evaluar en Python | No | ✅ Hecha |
| **C2** | Compilar y grabar el ejemplo `tflm_fd_fm` sin cambios; medir memoria | Sí | ✅ Grabado y funcionando (`C2_/Grove.log`, 3 nov) |
| **C3** | Integrar MobileFaceNet al firmware; enviar el vector por serial y compararlo con la referencia de C1 | Sí | 🟡 C3a ✅ · C3b ✅ (TPR@FAR=1 % 0.196 sin alinear) · C3c ✅ alineación (float32: TPR 0.76) · C3d ✅ estable (7 min, 0 reinicios) · falta medir la precisión en el Grove (int8) |
| **C4** | Grove ↔ Wio por **I2C** (esclavo `0x62` en la cámara); BD y comparación en el Wio; quitar la PC | Sí | 🟡 Enlace I2C ✅ · sketch autónomo ✅ (funciona en hardware, portátil con power bank) · **C4b** conectividad Wi-Fi 🟡 en curso (`C4_/`) |
| **C5** | Pulido: umbral, rendimiento, *liveness* (anti-foto) | Sí | ⏳ Pendiente |

### C1 — Modelo de embeddings ✅

**Carpeta:** `C1_/`
`01_get_model.py`, `02_prepare_data.py`, `03_quantize.py`, `04_vela.py`, `05_evaluate.py`,
`06 gray vs color.py`, `common.py`, `capture_faces.py`, `vela_config.ini`, `requirements_c1.txt`, `README.md`

```bash
cd C1_
pip install -r requirements_c1.txt        # mejor en Linux/WSL2, venv nuevo
python capture_faces.py Ana --auto --count 30     # rostros alineados 112x112 → dataset/Ana/
python 01_get_model.py                    # copia w600k_mbf.onnx de buffalo_s a models/
python 02_prepare_data.py --images dataset   # o --lfw
python 03_quantize.py                     # onnx2tf -tb tf_converter, batch fijado a 1
python 04_vela.py                         # ethos-u55-64
python 05_evaluate.py
```

**Modelo:** MobileFaceNet `w600k_mbf.onnx` (de `buffalo_s`), 13.6 MB, entrada 112×112×3, salida 512.

**Problemas resueltos:**
- El backend por defecto de onnx2tf falla en la última capa → usar `-tb tf_converter` (requiere `tf_keras`).
- Batch dinámico en el ONNX → fijado a 1.
- Vela no acepta comentarios en la misma línea del `.ini`.

**Archivos de 03:** se usa **`embedding_fp32_full_integer_quant.tflite` (3.77 MB)**.
Plan B si faltara precisión: `*_with_int16_act` (3.93 MB).

**Resultado de Vela (en la PC del usuario):**
| Medida | Valor |
|---|---|
| Operadores en NPU | 297 / 297 (100 %) |
| Operadores en CPU | 0 |
| SRAM | 1176 KiB (igual con `--optimise Size`) |
| Flash | 3137 KiB |
| MACs | 443.6 M |
| Tiempo estimado | ~162 ms/rostro (~6.2 inf/s) — estimación, `vela_config.ini` no oficial |

Archivo a grabar: `work/vela/embedding_fp32_full_integer_quant_vela.tflite`

**Cuantización del modelo (anotar, la necesita el Wio en C4):**
- Entrada: `[1,112,112,3]` int8, `scale=0.007843`, `zp=-1`
- Salida: `[1,512]` int8, **`scale=0.025761`, `zp=-10`**
- Si se re-cuantiza el modelo, estos valores cambian.

**Evaluación con fotos reales (05):**
- [A] Similitud float32 vs int8 (N=20): media **0.9623**, mínimo 0.9354 → ✅ ≥ 0.95
- [B] Verificación (90 pares misma persona / 90 distintas, probablemente 2 personas × 10 fotos):

| Modelo | Mejor umbral | Exactitud | TPR@FAR=1% | Sim. misma | Sim. distinta |
|---|---|---|---|---|---|
| float32 | 0.232 | 0.911 | 0.833 | 0.474 | 0.124 |
| int8 | 0.258 | 0.906 | 0.811 | 0.450 | 0.123 |

**Veredicto:** la cuantización pasa; no hace falta `--per-tensor` ni int16.
**Pendiente opcional:** repetir con ≥ 5 personas × ≥ 10 fotos; revisar `work/crops/` (sim. misma
persona de 0.47 es baja, probablemente por calidad de fotos); el umbral se recalibra en C3.

### C2 — Toolchain del SDK de Himax ✅

**Carpeta:** `C2_/` — `README.md`, `build_fd_fm.sh`, `flash_fd_fm.py`, `memory_budget.py`

**Verificado en entorno de prueba (sin módulo):**
- `tflm_fd_fm` compila hasta el `.elf`; `output.img` = 389 KB (límite 1 MB).
- `flash_fd_fm.py` genera los mismos comandos de la documentación, en modo `--dry-run`.
- Modelos del ejemplo y su dirección en flash: detección 470 KB @ `0x200000`,
  malla facial 688 KB @ `0x280000`, iris 789 KB @ `0x32A000`.
- El gcc de apt (Ubuntu) falla con `PRIx64` → usar el **toolchain oficial Arm 13.2.Rel1**.

**Presupuesto de SRAM (estimado leyendo el código, no medido):**
| Escenario | SRAM usada | Libre (de ~1924 KiB) |
|---|---|---|
| Ejemplo `tflm_fd_fm` actual | ~1345 KiB | ~579 KiB |
| Nuestro diseño tal cual | ~2091 KiB | **−167 KiB (no cabe)** |
| Nuestro diseño sin `pad_img` (320×320, ~300 KB) | ~1791 KiB | ~133 KiB |

- El arena compartido del ejemplo es de 460 KB; el embedding necesita 1176 KiB (+716 KiB).
- La región de datos (heap + pila + variables) ya ocupa ~247 de 256 KiB.
- Palancas si no alcanza: un único arena compartido, quitar `pad_img`, bajar resolución, ajustar el modelo.


**Resultado en hardware (3 nov 2026, `C2_/Grove.log`):** el firmware arranca
(`Ethos-U55 device initialised`, modelos FD/FM/IL cargados, cámara OV5647 iniciada) y emite eventos
JSON `INVOKE` por serial a 921600 baudios (~800 eventos en el log). Se añadió `C2_/Grove viewer.py`
para visualizar los frames y resultados. Puerto actual del módulo: **COM7**.

**Hallazgo clave:** en modo UART el firmware entrega al algoritmo **solo el plano Y (gris) de 320×240**
(sensor en YUV 640×480 con subsample 2×). Por eso:
- `C1_/06 gray vs color.py` mide cuánto pierde el modelo si recibe gris replicado en 3 canales (YYY).
- El presupuesto de memoria se recalculó con buffers de 1 canal (`C3_/memory budget.py`).

**Procedimiento (ya ejecutado):**
1. En WSL2: instalar Arm GNU Toolchain 13.2.Rel1 y ejecutar `./build_fd_fm.sh` (10–30 min).
2. Copiar el SDK (o al menos `output.img` y los modelos) a Windows.
3. Cerrar Tera Term, Monitor Serie y SenseCraft.
4. `python flash_fd_fm.py COM5 --sdk <ruta> --dry-run`, y luego sin `--dry-run`.
5. Pulsar RESET y abrir un terminal serial a **921600** baudios.
6. Restaurar fábrica cuando se quiera: `python flash_fd_fm.py COM5 --sdk <ruta> --restore`.

**Información a reportar para cerrar C2:**
- Salida de `arm-none-eabi-size`.
- Si compiló y grabó sin errores (o el primer error).
- Lo que aparece en el terminal serial tras RESET.

> ⚠️ Mientras el módulo tenga firmware de Himax, `face_system.py --source grove` **no funciona**
> (depende de los comandos AT de SSCMA).

### C3 — Embedding en el Grove 🟡

**Carpeta:** `C3_/` — `Readme.md`, `Apply_c3a.py` (v2), `Device_embeddings.py`, `Trace_c3a.py`,
`memory budget.py`, `vela.ini`, `device_db/` (capturas de C3b)

#### C3a — el Grove calcula el embedding ✅ (24 nov 2026)

```
plano Y (gris 320x240) -> recorte CUADRADO alrededor de la caja del detector (1.25x)
-> 112x112 -> Y replicado a 3 canales -> NPU -> vector int8[512] -> JSON "embedding" (base64)
```
- El parche se aplica sobre el SDK (commit `d3265e20...`) como 4º modelo; malla facial e iris siguen igual.
- **Modelo que se graba:** `C1_/work/vela/embedding_fp32_full_integer_quant_vela.tflite` (3,244,672 B), copiado como
  `model_zoo/tflm_fd_fm/3_embedding_0x400000.tflite`. El diagrama `embedding_fp32_integer_quant.tflite` que se revisó
  es otra variante (entrada/salida float con `Quantize`/`Dequantize`) y **no** es la del módulo.
  Descripción técnica: `C1_/work/vela/description needtocheck.md` (pendiente de revisar).
- Arranque correcto: `EMB: modelo listo (in scale=7843 e-6, zp=-1 | out scale=25761 e-6, zp=-10)`.
  `AllocateTensors` pasó con la arena de **1210 KiB**; la SRAM libre real sigue sin medirse.
- Heap 152 KiB (`__HEAP_SIZE = 0x26000`) y pila 40 KiB (`__StackLimit`→`__StackTop`): no son el límite.
- JSON de salida (v2): `"embedding": {"enabled","valid","scale_e6","scale_bits","zp","crop":[x,y,lado],"tick","data_b64"}`;
  `data_b64` = 684 caracteres (los 512 int8 en base64). `Device_embeddings.py` también acepta el formato viejo (`data`).

**Problema encontrado y resuelto: reinicios por watchdog (v1).** Con el vector como lista de 512 enteros, el módulo
se reiniciaba tras 1–2 embeddings seguidos (cos medio 0.855 en 13 vectores).
- Con marcas `TRC:` (`Trace_c3a.py`): `Invoke` terminaba siempre (`invoke ok` en 10/10 casos) y el evento salía completo;
  después el sensor dejaba de entregar frames. Es decir, la NPU no era la causa.
- Con `--no-data` (la NPU corre pero el evento sale sin el vector): 35 embeddings, 76 frames, 0 reinicios.
- Los eventos con vector medían ~15.5 KB (≤ 12.5 KB sin vector). **Hipótesis (no probada):** límite del búfer de envío
  cercano a 16 KB.
- **v2:** vector en base64 (campo `embedding` de ~2.5 KB a 822 B; evento máx. 14.5 KB, media 12.4 KB).
- **Resultado v2 (24 nov, 22:05, una corrida de ~28 s):** 1 arranque, 0 watchdog, 82 eventos, **45 vectores válidos**,
  **162 ms** constantes por embedding (Vela estimaba 177 ms), cos módulo vs Python float32: **media 0.921, mínimo 0.800**
  (C1: 0.962; la diferencia se explica en parte por JPEG vs gris sin comprimir).
- ⚠️ **Estabilidad a largo plazo sin comprobar.** En un log intermedio (firmware de prueba `--no-data`) hubo un reinicio tras
  ~37 embeddings, justo después de que llegaran consultas externas (`NAME?`, `VER?`, `ID?`, `INFO?`, `MODEL?`). La causa raíz del
  cuelgue no está confirmada; v2 solo se probó ~28 s. Conviene una corrida larga (≥ 5 min) con solo PuTTY conectado.

**Procedimiento que funciona** (WSL → Windows → módulo):
1. `python3 ~/Trace_c3a.py --sdk ... --revert` y `python3 ~/apply_c3a.py --sdk ... --revert` (si había versiones previas), luego
   `python3 ~/apply_c3a.py --sdk ~/Seeed_Grove_Vision_AI_Module_V2` y `./build_fd_fm.sh`.
2. Comprobar el binario: `strings <...>_s.elf | grep -c data_b64` (≥ 1) y que **no** queden `TRC:`.
3. **Copiar `output.img` a `C:\himax\...\output_case1_sec_wlcsp\`** (tamaño 389,120 B; revisar la hora). Olvidar este paso
   hizo que dos logs correspondieran al firmware viejo.
4. `python flash_fd_fm.py COM7 --sdk C:\himax\Seeed_Grove_Vision_AI_Module_V2` (con modelos) o `--firmware-only`
   (solo `output.img`, segundos; usar cuando los modelos ya están bien en flash).
5. Si la transferencia del modelo falla (pasó una vez al 64 %: `expected ACK`, 17 NAK): reconectar el módulo (sin hub, otro cable),
   cerrar PuTTY/SenseCraft/`Grove viewer.py` y repetir la grabación completa. Un modelo a medias no sirve.
6. PuTTY 921600 con registro → RESET → revisar `EMB:` y `python Device_embeddings.py watch --log ...`.

#### C3b — precisión real 🟡 (primera medición, 24 nov 2026)

Capturas con `Device_embeddings.py collect COM7 <nombre> --count 30` → `C3_/device_db/<nombre>.npz` y
`C3_/device_db/<nombre>/frame_0001..0030.jpg` (Alan, Diego, Efra; ~4–5 KB por frame). `evaluate` dio:

| Medida | Grove (C3b) | PC, mismo modelo int8 (C1) |
|---|---|---|
| Personas × vectores | 3 × 30 | 2 × 10 |
| Pares misma persona (media) | 1305 (0.413) | 0.450 |
| Pares distintas (media) | 2700 (0.220) | 0.123 |
| Separación entre medias | **0.19** | **0.33** |
| Mejor umbral / exactitud | 0.246 / **0.745** | 0.258 / 0.906 |
| TPR @ FAR = 1 % | **0.196** (umbral 0.562) | 0.811 |

- Referencia: con 2700 de 4005 pares "distintos", decir siempre "distinta" ya da 67 % de exactitud; 0.745 es poco más.
- **Con un umbral seguro (FAR 1 %) solo se reconoce 1 de cada 5 intentos.** El sistema real (varias muestras por persona,
  mejor puntaje, 3 frames seguidos) rendirá algo mejor que por par, pero la brecha con C1 es grande.
- Las personas distintas se parecen demasiado (0.220 vs 0.123): los vectores captan algo común a todas las imágenes.
- **Causas probables (hipótesis, sin verificar):** (1) no hay alineación facial; (2) el recorte llega al máximo (en las muestras
  revisadas `crop` = 240 px, todo el alto de la imagen: entra fondo y hombros); (3) entrada en gris replicado.
- Conjuntos de comparación distintos (2 personas / 3 personas, otras fotos y otra cámara): la diferencia con C1 es indicativa, no exacta.

**Pendiente para cerrar C3b** (los puntos 1 y 3 quedaron resueltos con C3c; el 2 sigue sin ejecutarse; el 4 está pendiente):
1. Recalcular en Python los embeddings de las fotos de `device_db/` (alineación vs recorte ajustado vs color) para ver cuál
   causa recupera más precisión. Falta confirmar la resolución y el contenido de esos JPEG.
2. Ejecutar `C1_/06 gray vs color.py` y **guardar su salida** (hoy no hay resultado registrado).
3. Según (1) y (2): recorte más ajustado, alineación con 5 puntos de la malla facial en C, o cambiar el modo de captura a color.
4. Recalibrar el umbral con embeddings reales del Grove (priorizar no aceptar desconocidos) y ampliar a ≥ 5 personas.

#### C3c — cara alineada con el face mesh ✅ (15 dic 2026)

**Diagnóstico** (ONNX float32 sobre las fotos de `device_db/`, con `Device_embeddings.py realign`):

- La cuantización int8 **no** es la causa: con float32 y el mismo recorte el resultado es casi igual al del Grove.
- Color o gris da lo mismo. La caja de cara que usa el firmware llega casi siempre como toda la imagen (recorte de 240 px).
- Los eventos ya traían 468 puntos del face mesh (`fm_points`), así que se puede alinear sin modelos nuevos.

| Variante (4 personas × 30; Alan, Diego, Efra, Fran) | Misma persona | Distintas | Exactitud | TPR@FAR=1 % |
|---|---|---|---|---|
| Vectores del módulo (recorte, int8) | 0.415 | 0.236 | 0.716 | 0.278 |
| Recorte del firmware (float32) | 0.423 | 0.245 | 0.715 | 0.226 |
| **Alineado con 5 puntos del mesh (float32)** | 0.433 | 0.098 | **0.896** | **0.763** |

Con 3 personas (Diego, Efra, Fran) salió exactitud 0.875 y TPR 0.726; con el ajuste por mínimos cuadrados que usa el firmware, 0.874 y 0.722.
Es float32 y con pocas personas: el valor en el Grove (int8) hay que medirlo.

**Parche `C3_/Apply_c3c.py`** (solo `cvapp_fd_fm.cpp`, sobre C3a v2):

- Hallazgo del SDK: `emb_run()` se llamaba **antes** del face mesh (sin puntos del frame actual). C3c la mueve después del mesh.
- Con 5 puntos (centro de cada ojo, nariz, comisuras de la boca) calcula una similitud (escala + giro + traslación, mínimos cuadrados)
  hacia la plantilla ArcFace 112×112 y muestrea el plano Y con interpolación bilineal desde `pad_img`
  (el recorte cuadrado que el SDK ya prepara para el face mesh): sin memoria extra.
- Si el mesh es dudoso (score < 0.35, distancia entre ojos fuera de 18–150 px o caja cuadrada exacta) el embedding sale con `valid=0`.
- La función de C se comparó con Python sobre 45 frames reales: diferencia máxima de 1 nivel de gris.
- Arranque: `EMB: modelo listo C3c (...)`.

**Resultado en el Grove (log del 15 dic, 00:30):** compiló, cargó y calcula embeddings alineados: 34 válidos de 129 eventos, 164 ms
por embedding (igual que antes). La identificación sobre esos vectores fue coherente (dos bloques seguidos, Efra y luego Fran,
margen medio 0.39 sobre la segunda persona). El coseno vector del módulo vs Python float32 sobre el mismo frame bajó a **0.82**
(mínimo 0.58; con el recorte antiguo era ~0.92): el int8 pierde algo más con la cara alineada; hay que vigilarlo.

**Problema: reinicios por watchdog.** 13 arranques en ~3 min (12 reinicios), cada 3 a 21 eventos. En 10 de los 12 casos el último
evento traía un embedding válido; los eventos sin cara no se colgaban. El log original de noviembre (136 eventos de hasta 13.8 KB)
no tiene reinicios. Los eventos de C3c medían 13–16 KB.

#### C3d — eventos más chicos ✅ (15 dic 2026)

**Parche `C3_/Apply_c3d.py`** (sobre C3c): el evento deja de llevar los 468 puntos del mesh (lo que más pesa) y el firmware ya no
construye el struct de puntos (grande, en la pila, más una copia en el heap). `fm_points` conserva su forma (caja, puntos vacíos,
iris vacío, 10 ángulos en cero). Interruptor `EMB_SEND_MESH` (0 por defecto) para volver a mandarlos. Arranque: `EMB: modelo listo C3d`.

| Prueba | Duración | Arranques | Avisos de watchdog | Eventos / válidos | Tamaño de evento |
|---|---|---|---|---|---|
| C3c | ~3 min | 13 | 12 reinicios | 129 / 34 | 13–16 KB |
| C3d, corta | 27 s | 1 | 0 | 90 / 52 | 5.4–6.2 KB (válidos) |
| **C3d, larga** | **7 min 25 s** | **1** | **0** | **2118 / 557** | 3–7 KB |

- Sin HardFault ni errores. El aviso "if still fail, please modify linker script heap size" es normal del SDK (también está en el log original).
- **Causa raíz sin confirmar:** la pista es el tamaño del evento y el struct de puntos (pila/heap), no la NPU.
- Consecuencia: con C3d `collect` ya no guarda puntos del mesh (no hacen falta para identificar); `realign` solo sirve con datos recolectados antes.
- Identificación en la corrida larga: los 557 vectores se repartieron entre las 4 plantillas (Alan 182, Fran 160, Diego 110, Efra 105);
  no hay verdad etiquetada de quién estuvo frente a la cámara, así que no se puede juzgar. Hay frames flojos (5 % peor: similitud ≤ 0.31).

**Pendiente:** recolectar con C3d a ≥ 5 personas (30 vectores cada una), `evaluate`, y fijar el umbral con vectores reales del Grove.

### C4 — Wio autónomo 🟡 (15 dic 2026)

**Objetivo:** que el Wio lea el embedding del Grove por **I2C** y reconozca solo, sin PC y sin la placa XIAO.
La cámara solo calcula el vector; la base de personas y la comparación viven en el Wio.

**Estado:** el enlace I2C funciona (el Wio recibe el estado y los 512 valores completos, norma correcta) y el sketch completo
(`arduino/wio_autonomo/`, y su versión en inglés `arduino/wio_face_id_en/`) funciona en hardware, incluso alimentado por un power bank.
Falta calibrar el umbral real. La conectividad Wi-Fi está en la sección **C4b**.

#### Diseño
| Pieza | Qué hace |
|---|---|
| `C3_/Apply_c4.py` (v2) | Parche al SDK (sobre C3c/C3d). Crea `emb_i2c.c/.h`: esclavo I2C `0x62` por interrupción con el driver `hx_drv_i2cs` directo (sin el sistema de eventos de Himax). Revertible con `--revert`. |
| Pines | Grove I2C de la cámara = **PA2 (SCL) / PA3 (SDA)** (`SCU_PA2_PINMUX_SB_I2C_S_SCL_0`, `SCU_PA3_PINMUX_SB_I2C_S_SDA_0`). |
| Wio | Puerto Grove **izquierdo** (`Wire`, SDA = PA17, SCL = PA16), maestro a 100 kHz. |
| `arduino/wio_i2c_test/` | Prueba de enlace: estado, vector, escaneo y sondeo de direcciones. |
| `arduino/wio_autonomo/` | Sketch final: lectura, reconocimiento, 4 pantallas, registro por botones, persistencia en SD. |

**Protocolo.** El Wio escribe `[0x80, cmd, 0, 0]` y lee la respuesta `[0x80, rcmd, lenLSB, lenMSB, payload…, sumLSB, sumMSB]`
(suma de 16 bits de cabecera + payload; no es el CRC16 de Himax).
- `cmd 0`: estado de 12 B: `seq` (u32), `frames` (u32), `valid` (u8), `face` (u8), 2 B de relleno.
- `cmd 1..4`: la parte `cmd-1` del vector, 128 B cada una (el búfer de `Wire` del Wio es de 256 B). `rcmd = ((seq & 0x1F) << 3) | cmd`
  si hay vector válido; el Wio comprueba que las 4 partes tengan el mismo `seq`.
- El firmware guarda el vector en doble búfer; `seq` sube solo con embeddings nuevos, `frames` es un latido.
- Cuantización del vector: escala `0.025761`, cero `-10`. El Wio lo dequantiza y normaliza.

#### Cableado probado
Conexión directa de **SDA, SCL y GND** entre el Wio y la cámara, cada placa con su propio USB-C. No unir los 5 V del conector Grove
con la alimentación de la cámara sin comprobarlo (el Wio da 3,3 V por ese puerto). *(Anotar aquí el cableado final exacto: conector usado y pines.)*

#### Bug del SDK (importante)
Los *flags* del make del SDK traen `-DIP_INST_IIIC_SLAVE0` (tres "I"), por lo que `IP_INST_IIC_SLAVE0` nunca queda definido: la plataforma
no inicializa el esclavo I2C y `HX_I2C_HOST_SLV_0_BASE` no existe. `emb_i2c.c` define `IP_INST_IIC_SLAVE0` y llama a `hx_drv_i2cs_init`.
La primera versión (v1, sobre `evt_i2ccomm` con el esclavo sin inicializar) dejaba la cámara en bucle de reinicios por watchdog.

#### Diagnóstico del enlace (lo que se aprendió)
- Con la cámara sana (1 arranque, 0 avisos de watchdog) el Wio no veía nada: `escritura=2` (nadie contesta) y escaneo vacío. Era el cableado
  (contacto/GND), no el firmware. Un `escritura=3` y un `0x8` en el escaneo eran ruido del bus.
- `SDA=1 SCL=1` en reposo usa la resistencia interna del Wio: solo descarta un corto, no prueba que haya conexión.

#### Sketch final (`wio_autonomo`)
- Consulta el estado cada ~100 ms; cuando `seq` cambia y hay cara, lee el vector (4 partes, ~80 ms a 100 kHz).
- Reconocimiento: coseno contra la suma normalizada de cada persona, umbral y margen sobre la segunda, y confirmación en varios
  vectores seguidos (`FcTracker`). "Sin rostro" solo tras ~1,2 s sin cara (la bandera `face` parpadea entre cuadros).
- Hasta 8 personas con nombres fijos "Persona 1–8", ~20 muestras por registro.
- Botones: **A** entrar al registro / confirmar, **B** cambiar de persona, **C** cancelar (mantener 1,5 s = borrar esa persona);
  cruceta **arriba/abajo** sube/baja el umbral en 0,01.
- Base y umbral se guardan en la SD (`/fcdb.bin`, ~17 KB); sin SD el sistema funciona pero no recuerda tras apagar.
- **Pendiente de calibrar:** el umbral real con vectores int8 del Grove (el de referencia, 0,29, es de float alineado).

### C4b — Conectividad "Smart Lock" 🟡 (21 dic 2026)

**Objetivo:** que el Wio envíe **eventos** (solo cambios, nunca logs repetitivos) por Wi-Fi a un servidor HTTPS en la PC, ambos en el hotspot
del teléfono, y que una página web muestre el log, un espejo de la pantalla del Wio y los usuarios (renombrar y borrar). Todo en inglés.
Documentos: `C4_/PLAN_C4_Connectivity.md` (diseño) y `C4_/README_C4.md` (instalación y uso).

| Hito | Estado |
|---|---|
| M1 Servidor (FastAPI + Uvicorn, HTTPS, SQLite, token, beacon UDP) | ✅ probado con un Wio simulado (21 comprobaciones) |
| M2 Wi-Fi del Wio + luz de conexión (verde/roja, arriba a la derecha) + descubrimiento | ✅ escrito; **sin probar en la placa real** |
| M3 Cola de eventos, lotes, todos los eventos del plan | ✅ probado en PC con cámara falsa y TLS |
| M4 Página: log con colores `<evento> descripción`, *Clear log*, push en vivo | ✅ |
| M6 Usuarios: renombrar y borrar desde la web; nombres en la SD (`FCDB0002`) | ✅ (sin probar en la placa) |
| M5 Espejo en vivo de la pantalla del Wio | ⏳ el lienzo es un marcador |
| M7 Menú solo con la cruceta (sin A/B/C), 3 s de inactividad, ventana Network | ⏳ |
| M8 Prueba de 30 min en el hotspot | ⏳ |

**Diseño (resumen).**
- Carpeta `C4_/server/` (PC) y `C4_/wio_smartlock/` (sketch; `smartlock_events.h` = cola y JSON sin hardware, `smartlock_net.h` = Wi-Fi/HTTP).
- **TLS:** el Wio solo confía en una CA propia (`server_ca.h`, pública). El servidor emite en cada arranque un certificado con las IP actuales
  de la PC, porque el hotspot cambia la IP; así no hay que regrabar el Wio. Validez desde 1970 (el Wio no tiene reloj).
- **Descubrimiento:** el servidor emite `SMARTLOCK <ip> <puerto>` por UDP cada 2 s; `SERVER_HOST` es el plan B. Sin baliza (y sin `SERVER_HOST`) no se intenta
  conectar (una conexión a una PC apagada bloquearía la pantalla varios segundos).
- **Eventos:** cola de 32 con `seq`; lotes en `POST /api/events`; `POST /api/sync` cada 3 s mantiene la luz verde y entrega órdenes de la web.
- **Usuarios:** la web solo renombra o borra; el registro es solo en el Wio (la persona debe estar frente a la cámara). Cada orden lleva un `id`
  y el Wio la aplica una vez.
- **Privacidad:** ninguna imagen ni vector sale del Wio; el log se borra en cada arranque del servidor y con el botón; la página no tiene
  contraseña (riesgo aceptado: hotspot con clave). `C4_/.gitignore` excluye `secrets.h` (clave del hotspot y token), `certs/`, `token.txt` y la base.

**Pruebas hechas (sin hardware):** `server/selftest.py` (21 comprobaciones de la API, deduplicación, órdenes, SSE); `wio_smartlock/tests/test_events.cpp`;
el sketch real ejecutado en PC con una cámara I2C falsa contra el servidor real por HTTPS (eventos una sola vez y en orden, renombrar/borrar desde
la web, CA equivocada rechazada, corte y vuelta del servidor sin perder eventos y sin congelar el bucle).

**Pendiente en hardware:** actualizar el firmware del RTL8720DN, subir el sketch, comprobar que el hotspot permite tráfico entre dispositivos y
medir `longest request` (cuánto se pausa la pantalla en cada petición).

### C5 — Pulido ⏳
- Umbral definitivo, rendimiento real (ms por rostro), *liveness* si controla un acceso.

---

## 7. Repositorio

**About:** Face recognition system for Wio Terminal + Grove Vision AI V2. Stage A: edge recognition on
PC with InsightFace. Stage C: fully on-device embeddings on the Himax NPU.

**Topics:** `face-recognition embedded-systems edge-ai wio-terminal grove-vision-ai insightface ethos-u55 tinyml python arduino`

**Estructura:**
```
/
├── face_system.py
├── requirements.txt
├── arduino/wio_terminal/
├── C1_/                     (modelo: export, cuantización, Vela, evaluación, captura)
├── C2_/                     (build/flash del SDK, visor, log)
├── C3_/                     (parche C3a v2, trazas, herramienta de embeddings; device_db/ = datos biométricos)
├── PROYECTO.md
├── README.md
└── .gitignore
```

**Licencia:** código propio bajo MIT. Los modelos de InsightFace (`buffalo_l`, `buffalo_s`) y sus
derivados (incluido el `.tflite` cuantizado) son **solo para investigación no comercial**: no subirlos.
Uso comercial requeriría licencia de InsightFace o un modelo con licencia permisiva.

**.gitignore (estado real del repo, 14 dic 2026):**
```gitignore
faces_db.json
dataset/
dataset_test/
models/
*.onnx
*.tflite
work/
__pycache__/
*.pyc
venv/
.venv/
.env
.pio/
build/
*.elf
*.bin
*.uf2
.DS_Store
Thumbs.db
.vscode/
.idea/
```
⚠️ **Faltan reglas para los datos de C3 y los logs** (ver riesgo de privacidad en la sección 8). Propuesta:
```gitignore
# Capturas del módulo (fotos de caras y vectores) y logs con imágenes
C3_/device_db/
*.npz
*.log
```
(`*.img` está en el repo a propósito: el firmware `output.img` ya se subió; es decisión del equipo si se mantiene.)

---

## 8. Riesgos y pendientes

| Riesgo | Estado | Mitigación |
|---|---|---|
| PReLU no soportado en la NPU | ✅ Resuelto | Descompuesto en 5 ops soportadas |
| Pérdida de precisión por int8 | ✅ Aceptable (0.962 en C1) | Plan B: int16_act |
| SRAM del Grove | ✅ El modelo carga (arena 1210 KiB) | Medir la SRAM libre real; vigilar al añadir alineación |
| Reinicios por watchdog | ✅ Sin reinicios en 7 min 25 s con C3d (con C3c: 12 en 3 min); causa raíz sin confirmar | Repetir con ≥ 10 min y con cara presente casi todo el tiempo; si reaparece, `Trace_c3a.py` |
| **Precisión en el Grove** | 🟡 Sin alinear: TPR@FAR=1 % 0.196. Alineado (float32, 4 personas): 0.763. Falta medir con el firmware C3d (int8) | `collect` con C3d, ≥ 5 personas, `evaluate`; el coseno int8 vs float bajó a 0.82 con la alineación |
| Alineación facial en C | ✅ Hecha (C3c) | Falta compilar con otro toolchain para comparar, y medirla con más personas |
| Entrada en gris (plano Y) | ⏳ | Ejecutar y registrar `06 gray vs color.py` |
| Grabación del modelo por xmodem | ⚠️ Falló una vez (64 %) | Reconectar, cerrar programas, regrabar; usar `--firmware-only` si solo cambia el firmware |
| `vela_config.ini` no oficial | ✅ Reemplazado por el oficial | — |
| Dataset pequeño | ⚠️ 4 personas × 30 vectores (firmware anterior) | ≥ 5 personas con el firmware C3d |
| Ataques con foto | ⏳ | *Liveness* en C5 |
| **Privacidad: datos biométricos en el repo** | ⚠️ `C2_/Grove.log` ya está en GitHub (commit `3d94616`); los logs nuevos (hasta 13 MB, con imágenes) y `C3_/device_db/` no se deben subir. Los compañeros se encargan del `.gitignore` | Reglas de la sección 7; `git rm --cached C2_/Grove.log`; comprobar si el repo es público |
| PDF del equipo desactualizado | ⚠️ Aún dice que C3a no se ha probado | Regenerarlo con este estado |

---

## 9. Próximo paso inmediato

1. **Privacidad:** los compañeros añaden las reglas al `.gitignore` y deciden qué hacer con `C2_/Grove.log` ya publicado.
   Mientras tanto no subir `C3_/device_db/`, `*.npz` ni los `Grove.log` nuevos.
2. **Recolectar con el firmware C3d:** ≥ 5 personas, `collect COM7 <nombre> --count 30` (cada una puede hacerlo en su PC y
   pasar el `.npz` y la carpeta de fotos por fuera de git; ver `requirements_collect` en el chat: `numpy`, `opencv-python`, `pyserial`).
3. **`evaluate`** con esos vectores: exactitud, TPR@FAR=1 % y **umbral real** (meta: TPR ≥ 0.70; C1 daba 0.81).
4. **Estabilidad:** repetir la prueba larga (≥ 10 min) con cara presente casi todo el tiempo.
5. **C4b:** seguir `C4_/README_C4.md` (firmware del RTL8720DN, `make_cert.py`, servidor, subir `wio_smartlock`), comprobar la luz verde y los eventos; después M7 (solo cruceta), M5 (espejo) y M8. Calibrar el umbral real con el Wio.
6. Si la precisión queda corta: filtro de calidad (distancia entre ojos, score del mesh), varias muestras por persona, o int16 en activaciones.
7. Regenerar `Proyecto_Reconocimiento_Facial.pdf` con este estado.
