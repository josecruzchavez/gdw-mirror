# GDW Mirror 2.0 (NDI®)

![GDW Mirror](assets/project-cover.png)

**GDW Mirror es multiplataforma:** puedes recibir y compartir pantalla y audio por NDI en la red local entre **Mac, Windows, iPad e iPhone**. **Android próximamente.**

**Comparte la pantalla de una Mac en Windows (o de Windows en una Mac) por la red local, en un solo sentido, a resolución nativa y sin instalar servicios ni drivers.** A partir de la versión 2.0, GDW Mirror usa **NDI®** como transporte en lugar de WebRTC y un shell ligero **Tauri** en lugar de Electron.

> **Espejo, no control remoto:** viaja la imagen (y audio del sistema opcional); ningún equipo controla el ratón o el teclado del otro.

**[English version](README.en.md)**

---

## Índice

- [Novedades de la versión 2](#novedades-de-la-versión-2)
- [Ventajas de NDI frente a la versión 1](#ventajas-de-ndi-frente-a-la-versión-1)
- [Origen del proyecto](#origen-del-proyecto)
- [Qué problema resuelve](#qué-problema-resuelve)
- [Por qué no Sunshine / Moonlight](#por-qué-no-sunshine--moonlight)
- [Características](#características)
- [Requisitos](#requisitos)
- [Instalación](#instalación)
- [Uso](#uso)
- [Calidad, resolución y ancho de banda](#calidad-resolución-y-ancho-de-banda)
- [Audio](#audio)
- [Cómo se conectan](#cómo-se-conectan)
- [Solución de problemas](#solución-de-problemas)
- [Compilar](#compilar)
- [Estructura del proyecto](#estructura-del-proyecto)
- [Limitaciones conocidas](#limitaciones-conocidas)
- [Seguridad](#seguridad)
- [Distribución y firma](#distribución-y-firma)
- [Desarrollo con GitHub Copilot](#desarrollo-con-github-copilot)
- [Términos de búsqueda](#términos-de-búsqueda)
- [Autor](#autor)
- [Licencia y atribución NDI](#licencia-y-atribución-ndi)

---

## Novedades de la versión 2

- **Transporte NDI® en lugar de WebRTC**: la captura, el envío, el descubrimiento y la recepción usan el NDI SDK. La librería runtime de NDI va **incluida dentro de la aplicación**; el usuario final no instala NDI Runtime ni NDI Tools.
- **Helper nativo por plataforma** (sin pasar por Chromium):
  - macOS: Swift + **ScreenCaptureKit** + NDI C API, con captura a resolución nativa HiDPI.
  - Windows: C++ + **DXGI Desktop Duplication** + D3D11 + NDI C API, con escalado y conversión de color acelerados por GPU.
- **Shell ligero Tauri** (Rust + WKWebView/WebView2) en macOS y Windows. En macOS la app instalada pesa ~39 MB (frente a ~300 MB de Electron) y el DMG ~8.4 MB (frente a ~126 MB).
- **Visor nativo sin bordes y redimensionable**, conservando la relación de aspecto del vídeo en la propia ventana (sin franjas negras al abrir, redimensionar, maximizar o cambiar de orientación en macOS y Windows); HUD autoocultable al mover el mouse con resolución, FPS, audio y **tipo/velocidad de enlace** (Wi‑Fi o Ethernet), que se adapta cuando hay poco espacio ocultando los botones secundarios.
- **Controles del visor con iconos**: Minimizar, Maximizar/Restaurar, Siempre visible, Pantalla completa, **Reconectar**, Silenciar/Activar audio y Cerrar; al pasar el cursor sobre cada icono se muestra su título. Atajos `Esc` (salir de pantalla completa / cerrar), `F` (pantalla completa), `T` (siempre visible), `M` (silenciar), `Cmd+M` (minimizar en Mac); en Windows, `R` reconecta manualmente.
- **Icono en el Dock (macOS)**: mientras el visor está abierto aparece como **GDW Mirror** en el Dock y en `Cmd+Tab`; al pulsarlo se trae la ventana al frente, aunque esté minimizada o detrás de otras ventanas. Si el visor ya muestra una fuente, el botón **Viendo** de esa fuente trae al frente la ventana existente sin reiniciar la conexión.
- **Audio del sistema opcional** viajando en la misma fuente NDI (ScreenCaptureKit en macOS, WASAPI loopback en Windows).
- **Reconexión automática y manual**: si el emisor cambia configuración o se reinicia, el visor muestra “Reconectando…” y se reconecta; si la transmisión termina, muestra “La conexión con la transmisión ya no existe” con el logo y vuelve a conectar automáticamente si la fuente reaparece. El botón **Reconectar** del HUD reinicia el receptor NDI al instante sin cerrar el visor.
- **Solo fuentes remotas activas**: el descubrimiento NDI excluye las fuentes locales para evitar confusión.
- **Prioridad Ethernet en macOS**: GDW Mirror fija los adaptadores Ethernet activos en la configuración de NDI (`~/ndi-config.v1.json`) y restaura la configuración previa si no hay Ethernet.
- **Menú renovado**: fuente en cabecera con versión, selector de pantalla/resolución/FPS/audio, lista de fuentes NDI remotas, iconos de Acerca de, Herramientas y Donaciones, crédito NDI, y búsqueda de actualizaciones en GitHub con caché de 72 h.
- **Diagnóstico**: registros JSONL en `~/Library/Application Support/GDW Mirror/diagnostics` (macOS) / `%APPDATA%\GDW Mirror\diagnostics` (Windows), con botón para copiar o abrir la carpeta; los archivos `.jsonl` con más de 20 días se eliminan automáticamente unos 2 minutos después de iniciar la app.

## Ventajas de NDI frente a la versión 1

| | Versión 1 (WebRTC) | Versión 2 (NDI®) |
| --- | --- | --- |
| Transporte | SDP/ICE/HTTP + WebRTC en Chromium | NDI: descubrimiento automático y flujo directo en LAN |
| Calidad de imagen | Buena, dependiente del códec/bitrate adaptativo | **NDI High Bandwidth** (4:2:2, intra-frame), texto fino y nitidez superior |
| Resolución/FPS | Perfiles con topes de bitrate y fps | Resolución nativa HiDPI, 1x, media o 1080p; 30/60/90 fps; sin bitrate artificial |
| Visor | Ventana Electron | **Visor nativo sin bordes**, redimensionable con aspecto, HUD con datos de red y FPS |
| Audio | Opcional en pista WebRTC | Opcional integrado en la misma fuente NDI, con silencio desde el visor |
| Complejidad | Señalización, código de conexión, emparejamiento | Sin señalización ni emparejamiento: se elige la fuente NDI detectada |
| Tamaño (macOS) | ~300 MB instalada / ~126 MB DMG | **~39 MB instalada / ~8.4 MB DMG** |
| Consumo | Electron/Chromium | Shell Tauri ligero + helper nativo |
| Estabilidad y reconexión | Reintentos de conexión WebRTC | Reconexión automática al cambiar opciones y estado explícito de fin de transmisión |
| Red | Adaptativo, funciona en redes lentas | Requiere una LAN decente (ideal ≥1 Gbps o Wi‑Fi 6); en 100 Mbps se limita |

**Cuándo elegir cada uno:** NDI es superior en calidad, simplicidad y consumo para una red local moderna. La versión 1 (WebRTC) era más tolerante a redes de bajo ancho de banda o Wi‑Fi débil; su código se conserva en `_old/` como referencia histórica.

---

## Origen del proyecto

GDW Mirror nació para **compartir la pantalla de una Mac en un PC Windows** durante una conferencia o clase conservando la resolución nativa y sin instalar servicios ni drivers. Con la versión 2 se mantiene el mismo objetivo, pero el transporte pasa a NDI®: más calidad, menos complejidad y una app mucho más ligera.

Alternativas como compartir desde el navegador degradan la imagen y atan la presentación al equipo que tiene la buena pantalla; las suites de streaming para juegos (Sunshine/Moonlight) están pensadas para latencia mínima y añaden servicios, drivers virtuales y configuración de juegos; las herramientas de escritorio remoto (VNC, AnyDesk, TeamViewer) añaden control de teclado/ratón que aquí no se quiere. GDW Mirror se limita a una ruta —**capturar → enviar NDI → recibir y mostrar**— en cualquiera de las dos direcciones, una transmisión a la vez.

## Qué problema resuelve

Estás en una videollamada. Tienes una **Mac** con la buena pantalla, el material y las diapositivas, y un **PC Windows** con la cámara, el micrófono y el cliente de Meet/Zoom. Compartir la pantalla de la Mac en Windows (o al revés) con calidad suficiente para leer texto es el caso de uso principal. La app receptora muestra la señal en una ventana flotante que puedes compartir en la reunión o capturar con OBS.

No hace control remoto: no mueve el ratón ni el teclado del otro equipo, no instala servicios ni drivers.

## Por qué no Sunshine / Moonlight

| | Sunshine / Moonlight | GDW Mirror |
| --- | --- | --- |
| Instalación | Servicio permanente + drivers virtuales | Un `.app` o un instalador/portable |
| Control de juego | Sí, drivers virtuales | No |
| Configuración | Varias pantallas de ajustes | Panel de menú en la barra de estado |
| Descubrimiento | Manual (IP + PIN) | Automático vía NDI |
| Enfoque de calidad | Latencia mínima para juegos | Nitidez y resolución nativa para presentaciones |
| Audio | Configuración extra | Un interruptor: audio del sistema opcional |

Para jugar usa Sunshine/Moonlight. Para presentar y compartir pantalla, GDW Mirror.

## Características

- **Resolución nativa real**: captura los píxeles físicos del display (HiDPI/Retina) y ofrece también escalado 1x, a la mitad o 1080p.
- **FPS seleccionables**: 30, 60 o 90 fps (por defecto 60).
- **Audio del sistema opcional** dentro de la misma fuente NDI (desactivado por defecto; la elección se conserva al reiniciar).
- **Opciones de captura en macOS**: excluir la barra de menús, excluir el cursor, mostrar los clics y mostrar sombras de ventanas, en una cuadrícula compacta de dos columnas dentro de un desplegable; todas empiezan desmarcadas por defecto, solo aparecen en macOS y se guardan en `~/Library/Application Support/GDW Mirror/sender-options.json` para conservarse al reiniciar la app.
- **UYVY opcional en macOS**: conversión BGRA→UYVY 4:2:2 en GPU con Metal y envío asíncrono; desactivado por defecto y **sin canal alfa**, con menos datos y menos saturación de red.
- **Descubrimiento automático NDI** de fuentes remotas; las fuentes locales se ocultan para evitar duplicados.
- **Visor nativo sin bordes**, redimensionable conservando la relación de aspecto, con HUD y controles superpuestos en iconos con título al pasar el cursor.
- **Aviso de donación en el visor (Windows y macOS)**: aparece durante 8 segundos cada cuatro previsualizaciones; el botón abre PayPal.
- **Reconexión automática** y aviso cuando la transmisión termina, con reintentos progresivos (1 s→15 s) y recuperación si la fuente vuelve; además, **reconexión manual** desde el HUD sin cerrar el visor.
- **Solo Apple Silicon en macOS** (arm64); Windows x64.
- **Sin nube, sin cuentas, sin drivers, sin NDI instalado aparte**.
- **Menú en barra de estado/bandeja** con:

  - Compartir/Detener esta pantalla y selector de pantalla.
  - Resolución enviada y FPS.
  - Incluir audio del sistema.
  - En macOS: **Opciones de captura** (barra de menús, cursor, clics, sombras) y **Activar UYVY** (sin canal alfa).
  - Fuentes NDI remotas detectadas con botón **Ver**.
  - Botones de refrescar pantallas y fuentes.
  - Iconos de **Acerca de** (resumen, Tecnología NDI®, enlaces), **Herramientas** (copiar diagnóstico, abrir carpeta de diagnóstico, buscar actualizaciones, abrir permisos de grabación de pantalla) y **Donaciones**.
  - Aviso de nueva versión disponible y botón **Salir de GDW Mirror** en macOS.
  - Crédito y atribución de NDI®.

## Requisitos

| | Mínimo | Probado en |
| --- | --- | --- |
| macOS | 14 (Sonoma), **Apple Silicon (arm64)** | macOS 27, Apple Silicon |
| Windows | 10/11 x64 | Windows 11 x64 |
| Red | LAN local; recomendado **≥1 Gbps Ethernet o Wi‑Fi 6** | Ethernet 2.5G / Wi‑Fi 6 |
| Captura | Permiso de Grabación de pantalla en macOS | — |

- macOS **solo arm64**; se abandonó la compatibilidad con Intel en la versión 2.
- Ambos equipos deben verse en la red local (sin aislamiento de clientes).
- No hace falta instalar NDI Runtime ni NDI Tools: la librería va dentro de la app.

## Instalación

### macOS (Apple Silicon)

1. Descarga `GDW-Mirror-2.0.1-arm64.dmg` (o el `.zip`) desde GitHub Releases.
2. Abre el DMG, arrastra **GDW Mirror.app** al acceso directo **Aplicaciones** y expulsa el volumen.
3. La app es de barra de menú: no abre ventana principal ni aparece en el Dock. Busca su icono (dos ventanitas) en la barra superior.
4. La primera vez que compartas, macOS pedirá permiso de **Grabación de pantalla**; actívalo en *Ajustes del Sistema → Privacidad y seguridad → Grabación de pantalla* y reinicia la app si lo solicita. También puedes abrir esa pantalla desde **Herramientas → Abrir permisos de grabación de pantalla**.
5. La build local está firmada ad-hoc; si Gatekeeper la bloquea, clic derecho → **Abrir** o `xattr -dr com.apple.quarantine "/Applications/GDW Mirror.app"`. Las releases oficiales requieren firma Developer ID y notarización.

Para generar la app desde el código, usa `./build-mac.sh` (ver [Compilar](#compilar)).

### Windows (x64)

**Opción recomendada: Microsoft Store** — instala **[GDW Mirror en Microsoft Store](https://apps.microsoft.com/store/detail/9N4WCWF6CR0B?cid=DevShareMCLPCS)**, la versión firmada y actualizada automáticamente por Microsoft. También puedes descargar el instalador NSIS o el ZIP portable desde GitHub Releases.

1. Instala GDW Mirror desde la Microsoft Store o descarga `GDW-Mirror-2.0.1-x64-setup.exe` (instalador NSIS) / el ZIP portable desde GitHub Releases; también puedes usar `npm run build:win` para generarlos.
2. Ejecuta el instalador, abre la app de la Store o descomprime el portable y ábrelo.
3. La app se inicia en la bandeja del sistema. Haz clic en el icono para abrir el panel; clic derecho muestra opciones de bandeja (incluido salir).
4. Si el firewall pregunta, permite que `gdw-ndi-helper.exe` use redes privadas.

La firma de código de Windows depende del certificado de distribución; el portable sin firmar puede mostrar aviso de SmartScreen.

## Uso

La misma app sirve para compartir o ver, pero **una sola función a la vez** (no se puede compartir y ver al mismo tiempo).

### Compartir

1. Abre el panel desde la barra de menú / bandeja.
2. Elige la **pantalla** en el desplegable.
3. Elige la **resolución enviada**:
   - **Nativa · resolución completa** (p. ej. 3024×1964 en una Mac Retina),
   - **Renderizada 1x · resolución lógica**,
   - **Escalada a la mitad**,
   - **Escalada a 1080p**.
4. Elige **FPS**: 30, 60 o 90.
5. Activa **Incluir audio del sistema** si quieres enviar el audio del equipo; viaja en la misma fuente NDI.
6. En macOS puedes ajustar las **Opciones de captura** (excluir barra de menús, excluir cursor, mostrar clics y sombras de ventanas) y activar **Activar UYVY** si prefieres envío 4:2:2 en GPU; UYVY **no incluye canal alfa**.
7. Pulsa **Compartir pantalla**. La app publica la fuente NDI `EQUIPO (GDW Mirror)` y muestra el estado y conexiones activas.
8. Al cambiar pantalla, resolución, FPS, audio u opciones de captura mientras compartes, el emisor se reinicia con la nueva configuración; los visores remotos reconectan automáticamente.
9. Pulsa **Detener compartición** para terminar.

### Ver una transmisión remota

1. En el equipo receptor abre el panel; en **Fuentes NDI en la red** aparecerán solo las fuentes remotas activas (las de la propia Mac/PC se ocultan).
2. Pulsa **Ver** en la fuente deseada: se abre el **visor nativo sin bordes** con la imagen y el audio (si el emisor lo envía). En macOS el visor aparece en el Dock como **GDW Mirror**; si ya está mostrando una fuente, el botón **Viendo** de esa fuente trae al frente la misma ventana sin reiniciar la conexión. En las previsualizaciones 4.ª, 8.ª, 12.ª… aparece durante 8 segundos un aviso de donación en la parte inferior; el botón **Apoyar** abre PayPal externamente.
3. Al mover el mouse aparece un HUD superior con:
   - nombre de la fuente, resolución, FPS, estado de audio y **tipo/velocidad de enlace** (`Wi‑Fi · 1201 Mbps` o `Ethernet · 2500 Mbps`),
   - botones en icono: **Minimizar**, **Maximizar/Restaurar**, **Siempre visible**, **Pantalla completa**, **Reconectar**, **Silenciar/Activar audio** y **Cerrar**. Al pasar el cursor sobre cada icono se muestra su título (por ejemplo, «Reconectar a la fuente»); en Windows el título aparece debajo del HUD.
   El HUD se oculta solo a los pocos segundos.
4. Arrastra desde cualquier punto del vídeo para mover la ventana; arrastra bordes/esquinas para redimensionar. En macOS y Windows la ventana mantiene la proporción del vídeo —también al abrirse, maximizarse o cambiar la orientación de la fuente—, por lo que no aparecen franjas negras; **Maximizar** ajusta la ventana al mayor tamaño proporcional dentro del área visible. El HUD muestra todos los botones cuando caben y, en ventanas estrechas, oculta los secundarios (**Siempre visible**, **Pantalla completa**) conservando los principales (**Minimizar**, **Maximizar/Restaurar**, **Reconectar**, **Silenciar/Activar audio** y **Cerrar**). En Windows, clic derecho también muestra menú contextual con **Reconectar**.
5. Al entrar en pantalla completa se oculta el HUD y aparece durante unos segundos el aviso **“Para salir de pantalla completa, pulsa Esc”**. La pantalla completa ocupa todo el monitor; si su proporción difiere de la del vídeo, se muestran franjas.
6. Atajos: `Esc` (salir de pantalla completa o cerrar), `F` o doble clic (pantalla completa), `T` (siempre visible), `M` (silenciar audio), `Cmd+M` (minimizar en macOS); en Windows, `R` reconecta manualmente.
7. Si el emisor cambia de configuración o se reinicia, el visor muestra **“Reconectando con la transmisión…”** y se reconecta al volver la fuente. Si la transmisión termina, muestra **“La conexión con la transmisión ya no existe”** con el logo (último frame desenfocado en macOS, fondo oscuro en Windows), sigue reintentando con espera progresiva (1 s→15 s) y vuelve a conectar automáticamente si la fuente reaparece; `Esc` cierra. Si la imagen se congela o quieres forzar la conexión, pulsa **Reconectar** en el HUD: se cierra y reabre el receptor NDI al instante sin cerrar el visor.

### Menú: secciones

- **Panel principal**: Compartir/Detener, pantalla, resolución, FPS, audio, estado/errores, fuentes NDI remotas (con **Ver** o **Viendo** para enfocar el visor existente en macOS) y, en macOS, botón **Salir de GDW Mirror**.
- **Acerca de** (icono `i`): resumen de la versión 2.0 con sus características, recuadro **Tecnología NDI®** y recuadro **Enlaces** (sitio del proyecto, más sobre NDI, autor, otros proyectos en gdw.mx, donaciones).
- **Herramientas** (icono de herramienta): Copiar diagnóstico, Buscar actualizaciones…, Abrir carpeta de diagnóstico, Abrir permisos de grabación de pantalla; muestra el resultado de la búsqueda (“Estás al día”, nueva versión con **Ver release**, o error).
- **Regalo**: abre el panel de **Donaciones** con la opción de donar por PayPal; las donaciones son voluntarias y no desbloquean funciones.
- **Cabecera**: nombre del equipo, `NDI® · v2.0.1 · red local/compartiendo` y botón de cerrar ventana.

### Atajos y utilidades

- Al abrir el panel se refrescan automáticamente pantallas y fuentes NDI; los botones de flecha circular permiten forzarlo.
- La app comprueba actualizaciones en GitHub al arrancar y al abrir el menú (como máximo cada 72 h, con caché local); si hay una versión más nueva muestra un aviso **“Nueva versión X disponible — Ver release ↗”**.
- **OBS**: agrega la fuente NDI en OBS (NDI Source) seleccionando `EQUIPO (GDW Mirror)`. El visor propio sirve para verificación rápida.

## Calidad, resolución y ancho de banda

- **NDI High Bandwidth** usa el códec SpeedHQ (4:2:2 intra-frame), pensado para máxima calidad y baja latencia en LAN. En el SDK gratuito la compresión/descompresión se hace en CPU; el render del visor es GPU (D3D11 en Windows, Core Image/AppKit en macOS).
- **UYVY (macOS, opcional)**: convierte BGRA a UYVY 4:2:2 en la GPU (Metal) y lo envía de forma asíncrona, reduciendo el trabajo de conversión y el ancho de banda a 2 bytes por píxel. **No incluye canal alfa**; usa BT.709 con rango limitado. Desactivado por defecto (se envía BGRA).
- **Referencia práctica de ancho de banda**: 1080p30 ronda ~100 Mbps; 1080p60 ~150–300 Mbps; 1440p/4K a 60 pueden superar 300–500 Mbps. NDI no permite fijar bitrate como WebRTC.
- **Red recomendada**: Ethernet ≥1 Gbps o Wi‑Fi 6 con buen enlace (~1200 Mbps). Un enlace a **100 Mbps limita seriamente** el FPS a 1080p/60 o 4K incluso si la app funciona bien.
- **El visor muestra la velocidad de enlace y el tipo de conexión** en el HUD para diagnosticar rápido; el diagnóstico registra `fps`, `renderMs`, `captureMs`, `sourceFps`, `queue` y `network`.
- **Recomendaciones**: 1080p/60 para fluidez general; resolución nativa/1440p a 30 fps para máxima nitidez; 4K a 60 fps solo en equipos y red muy capaces. En una Mac con pantalla Retina, la opción Nativa captura los píxeles reales (p. ej. 3024×1964), no la resolución lógica.
- **Juegos**: NDI está orientado a calidad/broadcast, no a juego competitivo; para juegos a 1080p/60 usa Ethernet o herramientas con codificación GPU dedicada (Sunshine/Moonlight, Parsec, etc.).
- En Windows con varios adaptadores activos se recomienda Ethernet; en macOS GDW Mirror prioriza Ethernet automáticamente.

## Audio

- El audio del sistema es **opcional** y se activa con la casilla **Incluir audio del sistema** del emisor. Viaja como audio NDI dentro de la misma fuente (PCM 48 kHz estéreo; float en NDI).
- **macOS**: captura con ScreenCaptureKit (`capturesAudio`), usando el permiso de grabación de pantalla.
- **Windows**: captura loopback WASAPI de todos los dispositivos de reproducción activos y los mezcla a 48 kHz estéreo, incluyendo así audio enrutado a dispositivos virtuales; detecta dispositivos nuevos durante la captura. La casilla de audio se guarda en `%APPDATA%\GDW Mirror\sender-options.json` para conservarse al reiniciar la app.
- El visor reproduce el audio recibido (AVAudioEngine en macOS, WinMM `waveOut` en Windows). Pulsa `M` o el botón **Silenciar** para silenciarlo; `Esc` cierra el visor.
- Si emisor y receptor están en la misma máquina, desactiva el audio o silencia el visor para evitar realimentación.
- El audio añade algo de carga de CPU al emisor; si no lo necesitas, déjalo desactivado.

## Cómo se conectan

- **Descubrimiento**: NDI utiliza mDNS en la red local para anunciar fuentes. GDW Mirror anuncia `EQUIPO (GDW Mirror)` al compartir y lista solo fuentes **remotas** activas (las locales se filtran para no duplicar señales como `macOS AV Output`).
- **Transporte**: flujo NDI High Bandwidth (TCP/UDP) directo entre los equipos, sin servidores intermedios ni nube.
- **Sin emparejamiento**: no hay IP/puerto que escribir ni código de conexión; basta seleccionar la fuente detectada y pulsar **Ver**.
- **Reconexión**: si el emisor reinicia (cambio de pantalla/resolución/FPS/audio), el visor reconecta por nombre de fuente; si la fuente desaparece más de 5 s, muestra el estado de transmisión terminada y sigue reintentando con espera progresiva (1 s→15 s); si la fuente vuelve, reconecta automáticamente.
- **Adaptadores**: en macOS la app escribe `ndi.adapters.allowed` en `~/ndi-config.v1.json` con las IPs Ethernet activas y guarda/restaura la configuración previa en `~/Library/Application Support/GDW Mirror/ndi-ethernet-priority.json`. Esto afecta a cualquier uso del runtime NDI de ese usuario.
- **Firewall**: permite `gdw-ndi-helper` / la app en redes privadas; NDI necesita multicast/mDNS y tráfico entre los equipos de la misma subred.

## Solución de problemas

| Síntoma | Causa probable / solución |
| --- | --- |
| Se ve blando, con pocos FPS o reconecta | Comprueba el **enlace**: el HUD debe indicar Ethernet ≥1 Gbps o Wi‑Fi 6 (~1200 Mbps). Un cable Ethernet defectuoso o puerto 100 Mbps ahoga NDI High Bandwidth; cambia cable/puerto o usa Wi‑Fi 6. |
| No aparece ninguna fuente remota | La Mac/PC emisor debe estar compartiendo; ambos equipos en la misma red sin aislamiento de clientes; firewall permitiendo la app/helper; prueba el botón de refrescar fuentes. |
| La Mac no captura / error de permiso | Activa Grabación de pantalla en Ajustes del Sistema → Privacidad y seguridad; usa **Herramientas → Abrir permisos de grabación de pantalla** y reinicia la app. |
| El visor dice “Reconectando…” | El emisor cambió de ajustes o se reinició; espera a que vuelva. Si tarda más de 5 s sin fuente, pasa a “La conexión con la transmisión ya no existe” y reconecta en cuanto la fuente reaparece. |
| El visor se congela o quedó desincronizado | Pulsa el botón **Reconectar** del HUD (flecha circular); en Windows también `R` o clic derecho → **Reconectar**. Reinicia el receptor sin cerrar el visor. |
| FPS bajo en 4K o 3024×1964 a 60 | NDI SpeedHQ en CPU es exigente a alta resolución/FPS; baja a **1080p/60** o **Nativo/30**. Revisa en diagnóstico `captureMs`/`renderMs`/`sourceFps`/`queue`. |
| Aparecen dos señales locales | Una puede ser `macOS AV Output` del sistema; GDW Mirror filtra las fuentes locales al compartir. |
| No hay botón Salir en Windows | Por diseño Windows usa la bandeja (clic derecho) para salir; en macOS el botón **Salir de GDW Mirror** está en el panel principal. |
| Audio sin sonido o con eco | Verifica la casilla de audio del emisor; silencia el visor con `M`; evita emisor y receptor en el mismo equipo. |
| Gatekeeper dice “dañado” en otra Mac | Build local sin notarizar: clic derecho → Abrir o `xattr -dr com.apple.quarantine "/Applications/GDW Mirror.app"`. |
| La app no está en el Dock | Es intencional: es una app de barra de menú. Busca el icono en la barra superior. |

**Diagnóstico**: en **Herramientas → Copiar diagnóstico** o abre la carpeta de registros (`~/Library/Application Support/GDW Mirror/diagnostics` en macOS, `%APPDATA%\GDW Mirror\diagnostics` en Windows). Los logs incluyen eventos de app, descubrimiento, emisor, visor, red (prioridad Ethernet) y búsqueda de actualizaciones. Al iniciar la app, los archivos `.jsonl` con más de 20 días se eliminan automáticamente unos 2 minutos después; no se tocan otros archivos de configuración o contadores.

## Compilar

El proyecto genera dos piezas: **shell Tauri** (UI + lógica de menú/bandeja) y **helper nativo NDI** por plataforma. Electron (`src/`) se conserva como respaldo legado para Windows.

### macOS (Apple Silicon)

Requisitos: Xcode Command Line Tools/Swift, Node.js/npm, Rust (`cargo`, p. ej. `brew install rust`) y el NDI SDK for Apple en `/Library/NDI SDK for Apple`.

```sh
./build-mac.sh        # equivalente a npm run build:mac
```

El script:
1. Compila el helper Swift (`native/macos/build.sh`) y copia `libndi.dylib` junto a él.
2. Compila la app Tauri (`tauri-shell`, Swift nativo para helper + Rust/WKWebView para el shell).
3. Copia el helper y la librería NDI dentro de `GDW Mirror.app/Contents/Resources/resources/native/macos/`.
4. Aplica `LSUIElement` (app de barra de menú), firma ad-hoc y verifica con `codesign`.
5. Genera `dist/dual/mac-arm64/GDW Mirror.app`, el ZIP y el DMG con enlace **Aplicaciones → /Applications** (`dist/dual/GDW-Mirror-2.0.1-arm64.dmg`).

### Windows (x64)

Requisitos: Node.js, Rust (`cargo`, rustup o https://rustup.rs), Visual Studio 2022 con C++ y CMake, y NDI SDK for Windows (Instalado por defecto en `C:\Program Files\NewTek\NDI SDK for Windows`; puedes indicar `NDI_SDK_DIR`).

```powershell
./build-windows.ps1   # equivalente a npm run build:win
```

El script compila `native/windows` con CMake/MSVC, copia `gdw-ndi-helper.exe` y `Processing.NDI.Lib.x64.dll` a los recursos de Tauri, compila el shell Tauri y genera el instalador NSIS y las variantes portables en `dist/dual/`.

### Electron legado (respaldo)

El código Electron (`src/ndi-main.js`, menús y helper de lanzamiento) se conserva como respaldo histórico para Windows. Scripts antiguos: `npm start` (desarrollo Electron), `npm run dist:win`, `npm run dist:win:store`. La versión 1 completa (Electron/WebRTC) está en `_old/`.

## Estructura del proyecto

```text
gdw-mirror/
├── tauri-shell/                # Shell Tauri (macOS y Windows)
│   ├── ui/                     # Menú HTML/CSS/JS y bridge Tauri
│   └── src-tauri/              # Backend Rust: helpers, bandeja, diagnóstico, actualizaciones
├── native/
│   ├── macos/                  # Helper Swift: captura ScreenCaptureKit, NDI, visor, audio
│   │   ├── Package.swift
│   │   ├── Sources/CNDI/       # Shim C de la API NDI
│   │   ├── Sources/gdw-ndi-helper/
│   │   └── build.sh
│   ├── windows/                # Helper C++: DXGI/D3D11, NDI, visor GPU, WASAPI, WinMM
│   │   ├── CMakeLists.txt
│   │   └── src/ndi_helper.cpp
│   └── bin/                    # Salida de compilación de helpers (ignorada por git)
├── build-mac.sh                # Compila y empaqueta macOS (app + ZIP + DMG)
├── build-windows.ps1           # Compila y empaqueta Windows (NSIS + portable)
├── src/                        # Shell Electron legado (respaldo Windows)
├── builder/                    # Configuración electron-builder (legado)
├── _old/                       # Versión 1 completa (Electron + WebRTC)
├── build/                      # Iconos y recursos de empaquetado
├── llms.txt / llms-full.txt    # Descripción para asistentes/LLM
├── package.json                # Versión/scripts de empaquetado
└── README.md / README.en.md
```

## Limitaciones conocidas

- **Solo una transmisión a la vez** por sentido; no hay espectadores múltiples coordinados desde la UI (aunque NDI permite que otros clientes NDI consuman la misma fuente).
- **Sin control remoto** de ratón/teclado.
- **macOS solo Apple Silicon**; Windows x64.
- **NDI High Bandwidth exige LAN de calidad** y no permite fijar bitrate desde la app; el SDK gratuito hace parte del códec en CPU, por lo que 4K/60 puede limitar equipos modestos.
- **Sin autenticación/PIN**: cualquier equipo de la red local que descubra la fuente puede verla; no usar en redes no confiables.
- **Sin selección de dispositivo de audio**: se envía el audio del sistema del equipo emisor; no hay micrófono ni cambio de salida.
- **Firma**: las builds locales de macOS son ad-hoc; para distribución pública sin advertencias se requiere Developer ID + notarización. Windows requiere certificado para evitar SmartScreen.
- **Intel Mac**: no soportado en v2.
- **Linux**: no soportado.
- La comprobación de actualizaciones usa la API pública de GitHub (sin autenticación, sujeta a límite de tasa).
- La reconexión manual reinicia el receptor NDI; si un bloqueo afecta a toda la interfaz del visor, habrá que cerrarlo y volver a abrirlo.

## Seguridad

- Todo el tráfico NDI viaja directamente entre equipos de la **red local**; no hay servidores intermedios, nube ni cuentas.
- No hay cifrado ni autenticación propios del flujo NDI más allá del aislamiento de la red local; trátalo como una fuente de vídeo LAN de confianza.
- El audio es opcional y solo se envía si lo activas.
- Los diagnósticos son locales y pueden contener nombres de equipo/fuente, IPs y estados de red; revísalos antes de compartirlos.
- La libndi incluida es la del SDK de NDI; su redistribución cumple la licencia del SDK (royalty-free) y las atribuciones de marca.

## Distribución y firma

- **macOS**: `build-mac.sh` genera `GDW-Mirror-2.0.1-arm64.dmg` (con acceso directo a Aplicaciones) y `.zip`. Para una release pública hay que firmar con **Developer ID Application** y notarizar/sellar con Apple; la build local es ad-hoc para pruebas.
- **Windows**: `build-windows.ps1` genera instalador NSIS x64 y variantes portables; para evitar SmartScreen hay que firmar con un certificado de código Windows.
- La comprobación de actualizaciones apunta a `https://github.com/josecruzchavez/gdw-mirror/releases/latest`; publica releases con tags de versión (`v2.0.x`) y assets del instalador/DMG.

## Autor

**José Cruz Chávez**
- Web: https://josecruzchavez.com
- Desarrollos: https://gdw.mx
- Proyecto: https://mirror.gdw.mx/
- Donaciones: https://www.paypal.com/paypalme/gestiondigitalweb

## Licencia y atribución NDI

Consulta [LICENSE](LICENSE).

**NDI® es una marca registrada de Vizrt NDI AB.** GDW Mirror utiliza el NDI SDK bajo licencia royalty-free; la aplicación incluye la librería runtime de NDI dentro de su propio bundle y no distribuye las NDI Tools. Más información en [ndi.video](https://ndi.video/).

## Desarrollo con GitHub Copilot

La versión 2.0 (transporte NDI®, helpers nativos de macOS y Windows, shell Tauri, visor, audio, reconexión, búsqueda de actualizaciones y documentación) fue **refactorizada y desarrollada con asistencia de GitHub Copilot**. La versión 1 nació también con asistencia de IA; este proyecto se mantiene y evoluciona apoyándose en herramientas de IA para el código y la documentación.

## Gratuita y donaciones

GDW Mirror se distribuye **gratuitamente** y está pensada para utilizarse así, sin pagos, suscripciones ni funciones bloqueadas. Si te resulta útil y quieres apoyar el desarrollo de más herramientas, puedes hacer una donación opcional a través de [PayPal](https://www.paypal.com/paypalme/gestiondigitalweb). Las donaciones son voluntarias y no desbloquean funciones.

## Términos de búsqueda

Si llegaste aquí buscando alguna de estas cosas, este es el proyecto:

**En español**

`espejo de pantalla` · `espejo de pantalla mac a windows` · `espejo de pantalla windows a mac` ·
`compartir pantalla de mac en windows` · `compartir pantalla de windows en mac` ·
`ver pantalla de mac en pc` · `ver pantalla de windows en mac` · `mandar pantalla de mac a windows` · `mandar pantalla de windows a mac` ·
`duplicar pantalla mac en windows` · `duplicar pantalla windows en mac` · `compartir pantalla mac en meet` · `compartir pantalla mac en zoom` ·
`pantalla de mac en obs` · `espejo mac sin cables` · `transmitir pantalla mac a pc por red local` ·
`alternativa a airplay para windows` · `NDI` · `NDI screen mirror` · `transmitir pantalla por NDI` · `NDI mac a windows` · `NDI windows a mac` ·
`NDI Source OBS` · `compartir pantalla sin WebRTC` · `Tauri screen mirror` · `app ligera para espejo de pantalla` · `NDI SDK sin instalar NDI`

**In English**

`screen mirror` · `screen mirroring` · `mirror screen` · `mirror mac to windows` · `mirror windows to mac` ·
`mac screen to windows` · `windows screen to mac` · `share mac screen on windows` · `share windows screen on mac` · `mac to windows screen sharing` · `windows to mac screen sharing` ·
`mac as second screen windows` · `windows as second screen mac` · `display mirroring` · `screen casting lan` ·
`share mac screen in google meet` · `share mac screen in zoom` · `mac screen capture for obs` ·
`airplay alternative for windows` · `sunshine moonlight alternative for presentations` ·
`low latency screen mirror lan` · `NDI screen mirror` · `NDI mac to windows` · `NDI source for OBS` · `Tauri screen mirror app` ·
`NDI without installing NDI Tools` · `screen mirror without WebRTC`

**Técnico**

`macOS ↔ Windows` · `screen mirroring both ways` · `LAN screen mirror` · `NDI High Bandwidth` · `SpeedHQ` · `NDI SDK` ·
`ScreenCaptureKit mirror` · `DXGI Desktop Duplication` · `WASAPI loopback audio` · `NDI audio` · `Tauri` · `Rust` ·
`H.264 screen mirror` · `no drivers screen mirror` · `zero install screen mirror` · `Electron screen mirror app` ·
`NDI runtime bundled` · `NDI adapter selection`

> Este proyecto **no** es: control remoto, escritorio remoto (RDP/VNC), streaming de juegos
> (Moonlight/Parsec), ni AirPlay. Es un **espejo de pantalla bidireccional** entre macOS y Windows,
> pensado para presentar y colaborar, ahora con transporte NDI® y un shell ligero Tauri.
