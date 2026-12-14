# Plan C3c: alinear la cara y cerrar la precisión del Grove

Creado: 14 dic 2026. Contexto: C3a funciona (el Grove calcula el embedding en ~162 ms), pero C3b midió poca precisión con 3 personas: exactitud 0.745 y TPR@FAR=1 % 0.196. La referencia de C1 era exactitud 0.906 y TPR 0.811.

## Lo que ya se sabe (no hace falta repetirlo)

- La cuantización int8 no es la causa. Con float32 y el mismo recorte, el resultado es casi igual (exactitud 0.735).
- Color o gris da lo mismo.
- La caja de cara que usa el firmware llega como toda la imagen, y el recorte sale casi siempre de 240 px. La cara no está centrada ni alineada.
- Un recorte más cerrado sube el TPR de 0.20 a 0.44 en Python. No alcanza.
- Los eventos ya traen 468 puntos de face mesh (`fm_points`). Alinear con ojos, nariz y boca es posible sin modelos nuevos.
- Sobre 45 frames del log, la alineación subió la similitud media entre frames de 0.32 a 0.50. Es un indicio; falta la verificación con varias personas.

## Mientras no hay datos de cámara

Todo esto se puede hacer ya, sin cámara:

1. **Copiar el código del SDK a la carpeta del proyecto** para que se pueda escribir el parche. En WSL:
   ```bash
   cd ~/Seeed_Grove_Vision_AI_Module_V2/EPII_CM55M_APP_S/app/scenario_app/tflm_fd_fm
   mkdir -p "/mnt/c/Users/Efrain/Documents/Casptone/Wio terminal/C3_/sdk_ref"
   cp cvapp_fd_fm.cpp cvapp_fd_fm.h "/mnt/c/Users/Efrain/Documents/Casptone/Wio terminal/C3_/sdk_ref/"
   ```
   Con esos dos archivos se escribe `Apply_c3c.py` (alineación en C) y se prueba sobre copias, sin compilar.
2. Antes de subir nada a git, `C3_/sdk_ref/` es código de Himax: confirmar con el equipo si se puede versionar.
3. Revisar que los compañeros hayan resuelto lo de privacidad (`.gitignore` de `C3_/device_db/`, `*.npz`, `*.log`) antes de recolectar más caras.

## Cuando vuelva la cámara

### Paso 1. Recolectar datos con puntos de mesh

- Firmware: el mismo v2 (base64) ya cargado. No hay que recompilar.
- Personas: 5 o más, 30 vectores cada una. Con 3 personas las diferencias entre variantes no son concluyentes.
- Protocolo: misma luz que en el uso real; cara de frente con pequeños giros; 40 a 80 cm del módulo; sin gafas en una parte de la toma si van a usarse gafas.
- Comando, una vez por persona:
  ```
  python Device_embeddings.py collect COM7 <nombre> --count 30
  ```
- Solo PuTTY o `collect` pueden tener abierto el COM7. Cerrar los demás programas.
- Los `.npz` viejos de Alan, Diego y Efra no tienen puntos. Hay que recolectar de nuevo, también a ellos.

### Paso 2. Comparar recorte contra alineado (en Python, sin tocar el firmware)

```
python Device_embeddings.py realign --onnx ..\C1_\models\embedding_fp32.onnx
```

Guardar la salida en `PROYECTO.md` (tabla de C3c).

### Paso 3. Decidir según TPR@FAR=1 % del modo alineado

| Resultado alineado | Decisión |
|---|---|
| TPR >= 0.70 | Seguir al paso 4 (alineación en el firmware). |
| 0.45 a 0.70 | Probar un filtro de calidad en Python: descartar frames con distancia entre ojos fuera de rango (en el log salió de 38 a 109 px) o con puntos fuera de la imagen. Repetir `realign`. |
| < 0.45 | Revisar la calidad de los puntos del mesh (dibujarlos sobre algunos frames) y el modelo de face mesh. Plan B: recorte cerrado fijo (zoom ~1.5) en el firmware y aceptar menos precisión. |

### Paso 4. Alineación en el firmware (`Apply_c3c.py`)

- Calcular en C la similitud (escala, rotación, traslación) a partir de 5 puntos: ojo izquierdo, ojo derecho, nariz, boca izquierda y boca derecha. Índices de MediaPipe usados en Python: ojos 33,133,160,159,158,157,173,153,144,145,154,155 y 362,263,387,386,385,384,398,373,374,380,381,382; nariz 1; boca 61 y 291.
- Warp bilineal del plano Y a 112x112 (hace falta una rutina propia: `hx_lib` solo trae copia y reducción).
- Usar la caja del mesh solo como filtro (cara presente), no para el recorte.
- Mantener `--revert` y copia de seguridad, como en `Apply_c3a.py` y `Trace_c3a.py`.
- Compilar, flashear con `--firmware-only` y mirar el log de arranque (`EMB: modelo listo`).

### Paso 5. Validar en el Grove

1. `collect` otra vez con las mismas 5 personas y firmware nuevo.
2. `evaluate`, y comparar contra el `realign` del paso 2: deben dar parecido.
3. Meta mínima: TPR@FAR=1 % >= 0.70. Meta deseable: acercarse a 0.81 de C1.
4. Anotar el umbral que dé FAR=1 % (hoy de referencia 0.562 con el recorte actual; cambiará).

### Paso 6. Prueba de estabilidad

Una corrida de 5 minutos o más, solo PuTTY conectado, contando reinicios por watchdog (`WDG`). Aún no se confirmó la causa raíz del bloqueo; v2 solo se probó unos 28 s.

### Paso 7. C4 (Grove a Wio por UART)

- Definir el mensaje corto que envía el Grove (vector 512 int8, o el resultado de la comparación).
- Guardar la base de caras y comparar en el Wio, con el umbral calibrado en el paso 5.
- Mostrar el resultado en pantalla y buzzer.
- La base de datos con datos biométricos no se sube a git.

### Paso 8. Documentación

- Actualizar `PROYECTO.md` (C3c, resultados, riesgos).
- Regenerar el PDF para los compañeros (hoy está desactualizado: dice que C3a no se probó).
- Actualizar `description needtocheck.md` con la aclaración de variantes del modelo.

## Riesgos

| Riesgo | Mitigación |
|---|---|
| Los puntos del mesh son malos con poca luz o de lado | Filtro de calidad (paso 3) y recolectar con varias condiciones. |
| El warp en C es lento | Medirlo con el tick del log; el embedding tarda 162 ms, hay margen. |
| Pocas personas dan métricas inestables | Mínimo 5 personas; repetir el cálculo con distintas selecciones. |
| Datos biométricos subidos a git | Los compañeros están resolviendo el `.gitignore`; no recolectar más hasta confirmarlo. |
