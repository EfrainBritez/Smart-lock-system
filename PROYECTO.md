# Reconocimiento facial embebido — Wio Terminal + Grove Vision AI V2

> Documento de contexto del proyecto. Resume todo lo decidido, construido y medido hasta ahora,
> y define las etapas pendientes. Sirve para retomar el desarrollo en cualquier chat o sesión nueva.

**Última actualización:** 14 dic 2026 (última actividad en hardware: 24 nov 2026)
**Estado actual:** Etapa A ✅ · C1 ✅ · C2 ✅ · **C3a ✅** (el Grove calcula el embedding, 162 ms) · **C3b 🟡** (primera medición de precisión: insuficiente, falta diagnosticar la causa)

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
| **C3** | Integrar MobileFaceNet al firmware; enviar el vector por serial y compararlo con la referencia de C1 | Sí | 🟡 C3a ✅ embedding en el Grove (24 nov) · C3b 🟡 precisión insuficiente (TPR@FAR=1 % = 0.196) |
| **C4** | Grove ↔ Wio por UART; BD y comparación en el Wio; quitar la PC | Sí | ⏳ Pendiente |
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

**Pendiente para cerrar C3b:**
1. Recalcular en Python los embeddings de las fotos de `device_db/` (alineación vs recorte ajustado vs color) para ver cuál
   causa recupera más precisión. Falta confirmar la resolución y el contenido de esos JPEG.
2. Ejecutar `C1_/06 gray vs color.py` y **guardar su salida** (hoy no hay resultado registrado).
3. Según (1) y (2): recorte más ajustado, alineación con 5 puntos de la malla facial en C, o cambiar el modo de captura a color.
4. Recalibrar el umbral con embeddings reales del Grove (priorizar no aceptar desconocidos) y ampliar a ≥ 5 personas.

### C4 — Wio autónomo ⏳

- Conexión directa Grove ↔ Wio por UART (o I2C).
- BD en el Wio: 512 B por muestra int8; 20 personas × 5 = 50 KB (cabe en RAM);
  100+ personas → flash externa o SD. Alternativa: un vector promedio por persona.
- Comparación: producto punto de 512 valores, milisegundos en el M4F.
- Transmisión: 512 B a 115200 baudios ≈ 45 ms.
- Registro de personas desde el Wio (botones) sin PC.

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
| Reinicios por watchdog | ⚠️ Resuelto con v2 en una corrida de ~28 s; causa raíz sin confirmar | Corrida larga con solo PuTTY; si reaparece, repetir con `Trace_c3a.py` |
| **Precisión en el Grove** | ❌ TPR@FAR=1 % = 0.196, exactitud 0.745 | Diagnosticar con las fotos de `device_db/` (alineación, recorte, gris) |
| Alineación facial en C | ⏳ | Línea base sin alinear ya medida; decidir tras el diagnóstico |
| Entrada en gris (plano Y) | ⏳ | Ejecutar y registrar `06 gray vs color.py` |
| Grabación del modelo por xmodem | ⚠️ Falló una vez (64 %) | Reconectar, cerrar programas, regrabar; usar `--firmware-only` si solo cambia el firmware |
| `vela_config.ini` no oficial | ✅ Reemplazado por el oficial | — |
| Dataset pequeño | ⚠️ 3 personas × 30 vectores | ≥ 5 personas con la cámara del Grove |
| Ataques con foto | ⏳ | *Liveness* en C5 |
| **Privacidad: datos biométricos en el repo** | ⚠️ `C2_/Grove.log` ya está en GitHub (commit `3d94616`, 136 eventos con imagen del frame); `C3_/device_db/` aún sin añadir pero sin regla en `.gitignore` | Añadir las reglas de la sección 7; `git rm --cached C2_/Grove.log`; comprobar si el repo es público y, si lo es y las imágenes identifican a alguien, limpiar el historial |
| PDF del equipo desactualizado | ⚠️ Aún dice que C3a no se ha probado | Regenerarlo con este estado |

---

## 9. Próximo paso inmediato

1. **Privacidad (primero):** añadir las reglas de la sección 7 al `.gitignore`, `git rm --cached C2_/Grove.log` y revisar
   si el repo `Smart-lock-system` es público.
2. **Diagnóstico de precisión (C3b):** recalcular en Python con las fotos de `C3_/device_db/` (alineación / recorte ajustado / color) y
   ejecutar `C1_/06 gray vs color.py` guardando la salida en un `.txt`.
3. **Estabilidad:** corrida larga (≥ 5 min) del firmware v2 con solo PuTTY conectado.
4. Aplicar la mejora que resulte del diagnóstico, repetir `collect` + `evaluate` con ≥ 5 personas y recalibrar el umbral.
5. Cuando la precisión sea aceptable: C4 (Grove ↔ Wio por UART, base de datos y comparación en el Wio).
6. Regenerar `Proyecto_Reconocimiento_Facial.pdf` con este estado.
