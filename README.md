# Streaming entre dispositivos com GStreamer

**Disciplina:** Sistemas Multimídia (CMP1103) — PUC Goiás  
**Objetivo:** Transmitir e receber mídia em tempo real entre dois computadores na mesma rede local (Wi-Fi ou Ethernet direta).

- **Parte 1 (validação de rede):** vídeo de teste encapsulado em **MPEG-TS sobre UDP** (`x264enc ! h264parse ! mpegtsmux ! udpsink`) reproduzido no VLC.
- **Parte 2 (aplicação C):** evolução de [transmissor.c](transmissor.c) e [receptor.c](receptor.c) mantendo **RTP/UDP** (áudio L16 48 kHz mono, `pt=96`, 10 ms/pacote), sem IP fixo no código e com latência ajustável no `rtpjitterbuffer`.

> Atenção: o fluxo MPEG-TS/UDP da Parte 1 serve apenas para validar a rede com o VLC e **não** é compatível com o receptor RTP/UDP em C da Parte 2.

---

## Dependências e plugins

- **macOS (Homebrew / GStreamer.framework):**
  ```bash
  xcode-select --install
  brew install gstreamer pkgconf
  ```
- **Windows (MSYS2 UCRT64):**
  ```bash
  pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-pkgconf \
      mingw-w64-ucrt-x86_64-gstreamer mingw-w64-ucrt-x86_64-gst-plugins-base \
      mingw-w64-ucrt-x86_64-gst-plugins-good mingw-w64-ucrt-x86_64-gst-plugins-bad \
      mingw-w64-ucrt-x86_64-gst-plugins-ugly
  ```
- **Linux (Debian/Ubuntu):**
  ```bash
  sudo apt install gcc pkg-config libgstreamer1.0-dev gstreamer1.0-plugins-base \
      gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly
  ```

Verifique os plugins necessários (Parte 1 e Parte 2):

```bash
gst-inspect-1.0 x264enc && gst-inspect-1.0 mpegtsmux && gst-inspect-1.0 udpsink
gst-inspect-1.0 udpsrc && gst-inspect-1.0 rtpjitterbuffer && gst-inspect-1.0 rtpL16pay && gst-inspect-1.0 rtpL16depay
```

---

## Compilação

```bash
gcc transmissor.c -o transmissor $(pkg-config --cflags --libs gstreamer-1.0)
gcc receptor.c    -o receptor    $(pkg-config --cflags --libs gstreamer-1.0)
```

---

## Rede local, IP e firewall

1. Descubra o IPv4 do **receptor** na interface ativa:
   - **Windows:** `ipconfig`
   - **macOS:** `ipconfig getifaddr en0`
   - **Linux:** `ip addr`
2. Libere a porta **UDP 5000** (ou a porta configurada) no firewall do receptor.
3. Em rede Wi-Fi com isolamento entre clientes (comum em redes institucionais), use hotspot dedicado ou conexão Ethernet direta com IPs estáticos na mesma sub-rede (ex.: `192.168.10.1` e `192.168.10.2`, máscara `255.255.255.0`).

---

## Parte 1 — Teste de rede com GStreamer e VLC (MPEG-TS/UDP)

1. No **receptor**, abra o VLC → **Mídia → Abrir Fluxo de Rede** e informe:
   ```text
   udp://@:5000
   ```
2. No **transmissor**, substitua `192.168.10.2` pelo IP real do receptor e execute:
   ```bash
   gst-launch-1.0 -v videotestsrc is-live=true pattern=ball ! \
       video/x-raw,width=640,height=360,framerate=15/1 ! videoconvert ! \
       x264enc tune=zerolatency bitrate=500 speed-preset=ultrafast ! \
       h264parse ! mpegtsmux ! udpsink host=192.168.10.2 port=5000
   ```

---

## Parte 2 — Streaming de áudio real entre dispositivos (RTP/UDP)

O IP de destino do transmissor não é fixo no código e pode ser informado por **flags**, **argumentos posicionais**, **arquivo `.ini`** ([config.ini.example](config.ini.example)) ou **variável de ambiente** (`STREAM_HOST`, `STREAM_PORT`, `STREAM_BIND`, `STREAM_LATENCY`). Precedência: `flag > posicional > config.ini > variável de ambiente > padrão`.

### Execução com flags (recomendado)

Inicie primeiro o receptor e teste **duas configurações de latência** diferentes (ex.: `40 ms` e `200 ms`):

```bash
# Dispositivo 2 (Receptor) — Teste 1 (latência menor)
./receptor --porta 5000 --latencia 40

# Dispositivo 2 (Receptor) — Teste 2 (latência maior)
./receptor --porta 5000 --latencia 200
```

No transmissor (substitua `192.168.10.2` pelo IPv4 do receptor):

```bash
# Dispositivo 1 (Transmissor) — áudio real do microfone
./transmissor --host 192.168.10.2 --porta 5000 --fonte microfone
```

*(Para testar com tom contínuo de 440 Hz antes de usar o microfone, use `--fonte teste`.)*

### Execução com arquivo `config.ini` ou argumentos posicionais

```bash
cp config.ini.example config.ini   # edite host=<IP_RECEPTOR>
./receptor --config config.ini --latencia 40
./transmissor --config config.ini
```

Ou por argumentos posicionais:

```bash
./receptor 5000 40
./transmissor 192.168.10.2 5000 --fonte microfone
```

---

## Opções disponíveis

| Programa | Flag | Posicional / `.ini` / Env | Padrão | Função |
|---|---|---|---|---|
| `transmissor` | `--host`, `-H` | `argv[1]` / `[transmissor] host` / `STREAM_HOST` | *Obrigatório* | IP ou hostname do receptor |
| `transmissor` | `--porta`, `-p` | `argv[2]` / `[transmissor] porta` / `STREAM_PORT` | `5000` | Porta UDP de destino |
| `transmissor` | `--fonte`, `-f` | `[transmissor] fonte` | `teste` | `microfone` (`autoaudiosrc`) ou `teste` (`audiotestsrc`) |
| `transmissor` | `--config`, `-c` | — | — | Arquivo `.ini` |
| `transmissor` | `--perda` | `[transmissor] perda` | `0` | Perda simulada em % (`netsim`) |
| `transmissor` | `--atraso` | `[transmissor] atraso` | `0` | Atraso aleatório máximo em ms (`netsim`) |
| `transmissor` | `--duracao`, `-d` | `[transmissor] duracao` | `0` | Tempo máximo em segundos (`0` = contínuo) |
| `receptor` | `--porta`, `-p` | `argv[1]` / `[receptor] porta` / `STREAM_PORT` | `5000` | Porta UDP de escuta |
| `receptor` | `--latencia`, `-l` | `argv[2]` / `[receptor] latencia` / `STREAM_LATENCY` | `200` | Latência do `rtpjitterbuffer` em ms |
| `receptor` | `--endereco`, `-b` | `[receptor] endereco` / `STREAM_BIND` | `0.0.0.0` | IP local de escuta (`udpsrc`) |
| `receptor` | `--config`, `-c` | — | — | Arquivo `.ini` |
| `receptor` | `--duracao`, `-d` | `[receptor] duracao` | `0` | Tempo máximo em segundos (`0` = contínuo) |

### Métricas exibidas pelo receptor

A cada 1 s e no bloco `=== Resumo final ===` ao encerrar (`Ctrl+C` ou fim de `--duracao`):

- **entregues** (`num-pushed`): pacotes RTP reproduzidos em ordem.
- **perdidos** (`num-lost`): pacotes que não chegaram dentro da latência do `rtpjitterbuffer` (também reportados em `PERDA: pacote N nao chegou a tempo` via evento `GstRTPPacketLost`).
- **atrasados** (`num-late`): pacotes que chegaram após o prazo e foram descartados.
- **jitter medio** (`avg-jitter`): variação média do atraso entre pacotes em ms.

---

## Arquivos do projeto

- [transmissor.c](transmissor.c) e [receptor.c](receptor.c) — código-fonte da aplicação RTP/UDP.
- [config.ini.example](config.ini.example) — modelo de arquivo de configuração.
- [pipelines.drawio](pipelines.drawio) — diagrama atualizado das pipelines RTP/UDP e dos dois dispositivos.
- [REGISTRO_TESTES.md](REGISTRO_TESTES.md) — roteiro e tabela para registro do teste no VLC e das duas configurações de latência entre máquinas.
