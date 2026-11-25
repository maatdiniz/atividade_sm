# Parte 1 — Diagnóstico de Desempenho (GStreamer)

Medições executadas localmente (`127.0.0.1` / loopback) com `gst-launch-1.0 -v` (`fpsdisplaysink text-overlay=true silent=false`, GStreamer `1.28.6` no macOS) e `/usr/bin/time -p` para cálculo de CPU média (`(user + sys) / real × 100`).

---

## 1.1. Reprodução local sem compressão

Pipeline base:
```bash
gst-launch-1.0 -v videotestsrc is-live=true pattern=ball num-buffers=125 ! \
  video/x-raw,width=640,height=360,framerate=25/1 ! videoconvert ! \
  fpsdisplaysink text-overlay=true silent=false
```

| Resolução | Framerate configurado | Frames renderizados (5 s) | Descartados (`dropped`) | FPS atual / médio | CPU média |
|---|---|---|---|---|---|
| `320×240` | `25/1` | `117` | `0` | `25.03` / `25.11` | `8.6%` |
| `640×360` | `25/1` | `117` | `0` | `24.96` / `25.10` | `10.7%` |
| `1280×720` | `25/1` | `117` | `0` | `24.88` / `25.10` | `15.5%` |
| `640×360` | `15/1` | `73` | `0` | `15.03` / `15.14` | `7.4%` |
| `640×360` | `30/1` | `141` | `0` | `29.98` / `30.06` | `11.5%` |

**Observação:** sem codificação/decodificação, o sink acompanha exatamente a taxa configurada (`0` quadros descartados) e o uso de CPU cresce de forma moderada com a resolução e o framerate.

---

## 1.2. Impacto da codificação e decodificação H.264

Pipeline base (`640×360`, `25/1`, `bitrate=500`, `speed-preset=ultrafast`):
```bash
gst-launch-1.0 -v videotestsrc is-live=true pattern=ball num-buffers=125 ! \
  video/x-raw,width=640,height=360,framerate=25/1 ! videoconvert ! \
  x264enc tune=zerolatency speed-preset=ultrafast bitrate=500 ! \
  h264parse ! avdec_h264 ! videoconvert ! fpsdisplaysink text-overlay=true silent=false
```

| Variável alterada | Configuração | Renderizados (`dropped`) | FPS atual / médio | CPU média |
|---|---|---|---|---|
| Base | `640×360`, `25/1`, `500 kbps`, `ultrafast` | `118` (`0`) | `24.83` / `25.16` | `19.8%` |
| `bitrate` | `200 kbps` | `118` (`0`) | `24.93` / `25.13` | `20.8%` |
| `bitrate` | `1500 kbps` | `118` (`0`) | `25.04` / `25.13` | `21.2%` |
| `speed-preset` | `fast` | `118` (`0`) | `25.19` / `25.15` | `28.2%` |
| `speed-preset` | `medium` | `118` (`0`) | `25.18` / `25.15` | `28.4%` |
| `framerate` | `15/1` | `73` (`0`) | `15.11` / `15.17` | `14.6%` |
| `framerate` | `30/1` | `139` (`0`) | `30.00` / `30.11` | `22.3%` |
| Resolução | `320×240` | `118` (`0`) | `24.88` / `25.14` | `14.5%` |
| Resolução | `1280×720` | `116` (`0`) | `24.93` / `24.69` | `40.1%` |

**Observação:** adicionar `x264enc` + `avdec_h264` praticamente dobra o uso de CPU em `640×360` (`10.7%` → `19.8%`). Alterar `bitrate` (`200` a `1500 kbps`) teve pouco impacto em CPU, enquanto `speed-preset` (`fast`/`medium`) elevou a CPU para `~28.3%` e subir para `1280×720` levou a CPU a `40.1%` (com leve queda na média inicial de FPS para `24.69`).

---

## 1.3. Investigação da transmissão pela rede (MPEG-TS/UDP via `127.0.0.1:5000`)

Receptor GStreamer compatível utilizado:
```bash
gst-launch-1.0 -v udpsrc port=5000 ! tsdemux ! h264parse ! avdec_h264 ! videoconvert ! fpsdisplaysink text-overlay=true silent=false
```

Transmissor modificado:
```bash
gst-launch-1.0 -v videotestsrc is-live=true pattern=ball num-buffers=150 ! \
  video/x-raw,width=640,height=360,framerate=25/1 ! videoconvert ! \
  x264enc key-int-max=25 tune=zerolatency bitrate=500 speed-preset=ultrafast ! \
  h264parse config-interval=-1 ! mpegtsmux alignment=7 ! \
  udpsink host=127.0.0.1 port=5000 sync=false
```

### Finalidade das propriedades aplicadas

| Elemento | Propriedade | Finalidade |
|---|---|---|
| `x264enc` | `key-int-max=25` | Garante no máximo 25 quadros entre keyframes (IDR), ou seja, 1 keyframe por segundo a 25 FPS, permitindo que receptores que entram depois sincronizem rapidamente. |
| `x264enc` | `tune=zerolatency` | Desativa lookahead e B-frames com atraso de buffer, reduzindo a latência de codificação para tempo real. |
| `h264parse` | `config-interval=-1` | Reenvia os metadados SPS/PPS a cada keyframe (IDR), indispensável em fluxos UDP sem handshake inicial. |
| `mpegtsmux` | `alignment=7` | Agrupa exatamente 7 pacotes TS de 188 bytes (`1316 bytes`) por buffer UDP, cabendo no MTU padrão Ethernet (`1500 bytes`) sem fragmentação IP. |
| `udpsink` | `sync=false` | Evita que o `udpsink` retenha/descarte datagramas por sincronia de clock no envio, reduzindo engasgos na saída de rede. |

### Comparação Original vs. Modificada (6 s / 150 frames em `127.0.0.1:5000`)

| Cenário | Renderizados (`dropped`) | FPS atual / médio | CPU TX / RX | Comportamento observado |
|---|---|---|---|---|
| **Original (RX antes do TX)** | `126` (`0`) | `23.53` / `21.03` | `10.6%` / `10.8%` | Reproduz porque o receptor capturou o SPS/PPS e IDR iniciais. |
| **Modificada (RX antes do TX)** | `126` (`0`) | `23.66` / `21.26` | `10.2%` / `10.9%` | Reprodução estável com menor variação e alinhamento de pacotes TS. |
| **Original (RX entra 1,5 s depois)** | **0 frames** (`N/A`) | `N/A` | `10.3%` / `3.5%` | **Ausência de vídeo**: o receptor não recebeu SPS/PPS nem novo IDR durante a janela de teste. |
| **Modificada (RX entra 1,5 s depois)** | `79` (`0`) | `23.44` / `20.16` | `10.0%` / `12.1%` | **Recupera e reproduz**: o receptor recebe SPS/PPS + IDR em ≤ 1 s e renderiza normalmente. |

---

## 1.4. Tabela consolidada e análise

| Experimento | FPS (atual / médio) | CPU | Fluidez / observações |
|---|---|---|---|
| **Local sem compressão** (`640×360 @ 25`) | `24.96` / `25.10` | `10.7%` | Fluidez total, `0` descartes; `autovideosink`/`fpsdisplaysink` acompanha os 25 FPS. |
| **Local com H.264** (`640×360 @ 25`, `500 kbps`, `ultrafast`) | `24.83` / `25.16` | `19.8%` | Fluidez mantida, `0` descartes; custo de CPU quase dobra pela codificação/decodificação (`40.1%` em `1280×720`). |
| **UDP via localhost** (pipeline original, `127.0.0.1:5000`) | `23.53` / `21.03` (ou `N/A` se RX entrar depois) | `10.6%` TX / `10.8%` RX | Só reproduz se o receptor já estiver escutando no início; se entrar `1,5 s` depois, há **ausência total de vídeo**. |
| **UDP entre dispositivos\*** | *Não executado nesta etapa* | *Indisponível (sem segunda máquina conectada)* | Depende de infraestrutura entre duas máquinas na mesma rede sem bloqueio de porta UDP `5000`. |
| **Pipeline modificada** (`127.0.0.1:5000`, `key-int-max=25`, `config-interval=-1`, `alignment=7`, `sync=false`) | `23.66` / `21.26` (`23.44` / `20.16` entrando `1,5 s` depois) | `10.2%` TX / `10.9%` RX | Reproduz tanto iniciando antes quanto entrando após o transmissor; `0` descartes no sink. |

### Análise diagnóstica

- **Onde ocorreu a degradação:**
  - O **custo computacional (CPU)** cresceu principalmente na etapa de **codificação H.264 + mudança de resolução** (`10.7%` sem compressão → `19.8%` com H.264 em `640×360` → `28.4%` com `medium` → `40.1%` em `1280×720`).
  - A **ausência de vídeo** via UDP ocorreu na etapa de **transporte/encapsulamento sem reinserção periódica de configuração** quando o receptor iniciou após o transmissor (`Original (RX entra 1,5 s depois)` → `0` frames).
- **Diferença entre baixa fluidez, atraso e ausência de vídeo:**
  - **Baixa fluidez:** FPS efetivamente renderizado cai abaixo do nominal ou há descartes/engasgos visuais (ex.: CPU saturada por `speed-preset` pesado ou resolução alta).
  - **Atraso (latência):** o vídeo é fluido, mas chega defasado no tempo por buffering do codificador/muxer/jitterbuffer (mitigado por `tune=zerolatency` e `sync=false`).
  - **Ausência de vídeo:** nenhum quadro é decodificado/exibido — ocorre por incompatibilidade de formato/caps, porta bloqueada/errada, ou falta de SPS/PPS e keyframe IDR em receptor que entra no meio do stream UDP.
- **Alterações que melhoraram o desempenho e hipóteses pendentes:**
  - `key-int-max=25` + `config-interval=-1` resolveram a ausência de vídeo para receptores que entram após o início da transmissão; `alignment=7` evita fragmentação IP no `mpegtsmux` e `sync=false` evita retenção no `udpsink`.
  - **Hipótese pendente sem confirmação local:** comportamento sob perda real de pacotes, jitter de Wi-Fi/rede institucional e firewall entre **dois dispositivos físicos distintos** (a ser validado no teste entre máquinas).
